#include "watch_display.h"
#include "watch_config.h"

#include <avr/io.h>
#include <avr/pgmspace.h>
#include <string.h>
#include <util/delay.h>

// ----------------------------------------------------------------------------
// SSD1306 64x32 display + portrait UI layout
//
// Logical UI is 32 wide x 64 tall (portrait), then software-rotated into the
// physical 64x32 landscape panel RAM (see rotate_framebuffer()).
//
//   +------------------------+  y = 0
//   |     [ H ] [ H ]        |  large hours   (rows 0..21, 22 px)
//   |                        |  gap           (rows 22..25)
//   |     [ M ] [ M ]        |  large minutes (rows 26..47, 22 px)
//   |           SS           |  small seconds (rows 49..53, 5x5 font)
//   |       DD/MM  WWW       |  small date + weekday (rows 57..61, 3x5 font)
//   +------------------------+  y = 63
//
// The big HH/MM block takes 48 of 64 rows = 75%.
//
// Minimal bare-metal TWI master (PB0 = SCL, PB1 = SDA) on TWI0, polling at
// WATCH_DISPLAY_I2C_SPEED_HZ (100 kHz default to keep CR2032 peak current and
// pull-up requirements modest).
// ----------------------------------------------------------------------------

namespace {

// Logical portrait screen
constexpr uint8_t kScreenWidth = 32;
constexpr uint8_t kScreenHeight = 64;
constexpr uint8_t kScreenPages  = kScreenHeight / 8;      // 8

// Physical SSD1306 panel / RAM layout
constexpr uint8_t  kPanelWidth  = 64;
constexpr uint8_t  kPanelHeight = 32;
constexpr uint8_t  kPanelPages  = kPanelHeight / 8;       // 4
constexpr uint16_t kFbSize      = (uint16_t)kPanelWidth * kPanelPages; // 256

// SSD1306 I2C control bytes
constexpr uint8_t kCtrlCmd  = 0x00;
constexpr uint8_t kCtrlData = 0x40;

uint8_t g_fb[kScreenPages][kScreenWidth];      // logical portrait framebuffer
uint8_t g_phys[kPanelPages][kPanelWidth];      // rotated physical panel RAM image

// TWI baud: fSCL = fCPU / (2 * (MBAUD + 5 + ...)); same formula as megaTinyCore
// Wire (assumes ~400 ns rise time with 4.7k-ish pull-ups).
#define TWI_BAUD_VALUE(freq, t_rise) \
    (((F_CPU / (freq)) / 2) - (5 + (((F_CPU / 1000000UL) * (t_rise)) / 2000)))
#define TWI_MBAUD_VALUE ((uint8_t)(TWI_BAUD_VALUE(WATCH_DISPLAY_I2C_SPEED_HZ, 400)))

// ---- TWI master -----------------------------------------------------------

void twi_init(void)
{
    // Errata-safe pin state: outputs low, inputs, pull-ups off (external
    // pull-ups R2/R3 to the switched 3.3V rail are used instead).
    PORTB.OUTCLR   = PIN0_bm | PIN1_bm;
    PORTB.DIRCLR   = PIN0_bm | PIN1_bm;
    PORTB.PIN0CTRL = 0x00;
    PORTB.PIN1CTRL = 0x00;

    TWI0.CTRLA   = 0x00;             // 100 kHz: no Fast Mode Plus
    TWI0.MBAUD   = TWI_MBAUD_VALUE;
    TWI0.MCTRLA  = TWI_ENABLE_bm;    // host enabled, interrupts off
    TWI0.MSTATUS = TWI_BUSSTATE_IDLE_gc;
}

void twi_stop_and_cleanup(bool ok)
{
    TWI0.MCTRLB = TWI_MCMD_STOP_gc;

    // Wait (bounded) for the STOP to finish and the bus to return to IDLE.
    for (uint16_t timeout = 20000;
         timeout && ((TWI0.MSTATUS & TWI_BUSSTATE_gm) != TWI_BUSSTATE_IDLE_gc);
         timeout--) {
    }

    // Clear flags (W1C). On error also force the state machine back to IDLE.
    TWI0.MSTATUS = (uint8_t)(TWI_WIF_bm | TWI_RIF_bm | TWI_BUSERR_bm |
                             TWI_ARBLOST_bm |
                             (ok ? (TWI0.MSTATUS & TWI_BUSSTATE_gm)
                                 : TWI_BUSSTATE_IDLE_gc));
}

bool twi_wait_wif(void)
{
    for (uint16_t timeout = 20000; timeout; timeout--) {
        uint8_t status = TWI0.MSTATUS;
        if (status & TWI_WIF_bm) {
            return true;
        }
        if (status & (TWI_BUSERR_bm | TWI_ARBLOST_bm)) {
            return false;
        }
    }
    return false;
}

// One I2C write transaction: START, address+W, control byte, len payload
// bytes, STOP. read_byte(0) returns the control byte, read_byte(1..len) the
// payload.
template <typename ByteReader>
bool twi_write_transaction(ByteReader read_byte, uint16_t len)
{
    if (!(TWI0.MCTRLA & TWI_ENABLE_bm)) {
        return false;
    }

    TWI0.MADDR = (uint8_t)(WATCH_DISPLAY_I2C_ADDRESS << 1);   // write
    if (!twi_wait_wif() || (TWI0.MSTATUS & TWI_RXACK_bm)) {
        twi_stop_and_cleanup(false);
        return false;
    }

    for (uint16_t i = 0; i <= len; i++) {
        TWI0.MDATA = read_byte(i);
        if (!twi_wait_wif() || (TWI0.MSTATUS & TWI_RXACK_bm)) {
            twi_stop_and_cleanup(false);
            return false;
        }
    }

    twi_stop_and_cleanup(true);
    return true;
}

bool twi_send_commands(const uint8_t *cmds, uint16_t len)
{
    return twi_write_transaction(
        [cmds](uint16_t i) -> uint8_t {
            return (i == 0) ? kCtrlCmd : cmds[i - 1];
        },
        len);
}

bool twi_send_data(const uint8_t *data, uint16_t len)
{
    return twi_write_transaction(
        [data](uint16_t i) -> uint8_t {
            return (i == 0) ? kCtrlData : data[i - 1];
        },
        len);
}

// ---- SSD1306 --------------------------------------------------------------

const uint8_t kInitSequence[] PROGMEM = {
    0xAE,                         // display off
    0xD5, 0x80,                   // display clock divide
    0xA8, kPanelHeight - 1,       // multiplex ratio: 32 rows -> 0x1F
    0xD3, 0x00,                   // display offset 0
    0x40,                         // start line 0
    0x8D, 0x14,                   // charge pump on (internal)
    0x20, 0x00,                   // horizontal addressing mode
    0xA1,                         // segment remap: col 127 -> SEG0
    0xC8,                         // COM scan direction: COM[N] -> COM0
    0xDA, WATCH_DISPLAY_COM_PINS, // COM pins hardware config
    0x81, WATCH_DISPLAY_CONTRAST, // contrast
    0xD9, 0xF1,                   // pre-charge period
    0xDB, 0x40,                   // VCOMH deselect level
    0xA4,                         // display follows RAM
    0xA6,                         // normal (not inverted)
    0xAD, 0x30,                   // internal IREF
    0x2E,                         // deactivate scroll
    0xAF                          // display on
};

void oled_set_window(void)
{
    const uint8_t col_start = WATCH_DISPLAY_COL_OFFSET;
    const uint8_t col_end   = WATCH_DISPLAY_COL_OFFSET + kPanelWidth - 1;
    const uint8_t cmds[] = {
        0x21, col_start, col_end, // column address range
        0x22, 0x00, kPanelPages - 1 // page address range
    };
    twi_send_commands(cmds, sizeof(cmds));
}

// ---- Logical framebuffer primitives --------------------------------------

void fb_clear(void)
{
    memset(g_fb, 0, sizeof(g_fb));
}

void fb_fill(uint8_t x, uint8_t y, uint8_t w, uint8_t h)
{
    uint8_t x_end = x + w;
    uint8_t y_end = y + h;
    if (x_end > kScreenWidth)  x_end = kScreenWidth;
    if (y_end > kScreenHeight) y_end = kScreenHeight;

    for (uint8_t yy = y; yy < y_end; yy++) {
        uint8_t page = yy >> 3;
        uint8_t mask = (uint8_t)(1u << (yy & 7));
        for (uint8_t xx = x; xx < x_end; xx++) {
            g_fb[page][xx] |= mask;
        }
    }
}

void fb_set_pixel(uint8_t x, uint8_t y)
{
    if (x < kScreenWidth && y < kScreenHeight) {
        g_fb[y >> 3][x] |= (uint8_t)(1u << (y & 7));
    }
}

// ---- Small 5x5 font (seconds row) -----------------------------------------

// 5 columns per glyph; bit 0 = top row .. bit 4 = bottom row.
struct glyph5_t {
    char    ch;
    uint8_t col[5];
};

const glyph5_t kFont5[] PROGMEM = {
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00}},
    {'0', {0x0E, 0x11, 0x11, 0x11, 0x0E}},
    {'1', {0x00, 0x12, 0x1F, 0x10, 0x00}},
    {'2', {0x12, 0x11, 0x19, 0x15, 0x12}},
    {'3', {0x0A, 0x11, 0x15, 0x15, 0x0A}},
    {'4', {0x08, 0x0C, 0x0A, 0x1F, 0x08}},
    {'5', {0x17, 0x15, 0x15, 0x15, 0x09}},
    {'6', {0x0E, 0x15, 0x15, 0x15, 0x08}},
    {'7', {0x01, 0x01, 0x19, 0x05, 0x03}},
    {'8', {0x0A, 0x15, 0x15, 0x15, 0x0A}},
    {'9', {0x02, 0x15, 0x15, 0x15, 0x0E}},
};

constexpr uint8_t kFont5Width  = 5;
constexpr uint8_t kFont5Height = 5;
constexpr uint8_t kFont5Space  = 1;

const uint8_t *find_glyph5(char c)
{
    for (uint8_t i = 0; i < (sizeof(kFont5) / sizeof(kFont5[0])); i++) {
        if ((char)pgm_read_byte(&kFont5[i].ch) == c) {
            return kFont5[i].col;
        }
    }
    return kFont5[0].col;   // space fallback
}

void draw_font5_char(uint8_t x, uint8_t y, char c)
{
    const uint8_t *glyph = find_glyph5(c);
    for (uint8_t col = 0; col < kFont5Width; col++) {
        uint8_t bits = pgm_read_byte(&glyph[col]);
        for (uint8_t row = 0; row < kFont5Height; row++) {
            if (bits & (1u << row)) {
                fb_set_pixel((uint8_t)(x + col), (uint8_t)(y + row));
            }
        }
    }
}

void draw_font5_text_centered(uint8_t y, const char *text, uint8_t len)
{
    uint8_t text_width = (uint8_t)(len * (kFont5Width + kFont5Space) -
                                   kFont5Space);
    uint8_t x = (uint8_t)((kScreenWidth - text_width) / 2);
    for (uint8_t i = 0; i < len; i++) {
        draw_font5_char(x, y, text[i]);
        x = (uint8_t)(x + kFont5Width + kFont5Space);
    }
}

// ---- Small 3x5 font (date + weekday row) ----------------------------------

// 3 columns per glyph; bit 0 = top row .. bit 4 = bottom row.
struct glyph3_t {
    char    ch;
    uint8_t col[3];
};

const glyph3_t kFont3[] PROGMEM = {
    {' ', {0x00, 0x00, 0x00}},
    {'0', {0x1F, 0x11, 0x1F}},
    {'1', {0x02, 0x1F, 0x00}},
    {'2', {0x1D, 0x15, 0x17}},
    {'3', {0x15, 0x15, 0x1F}},
    {'4', {0x07, 0x04, 0x1F}},
    {'5', {0x17, 0x15, 0x1D}},
    {'6', {0x1F, 0x15, 0x1D}},
    {'7', {0x01, 0x1D, 0x03}},
    {'8', {0x1F, 0x15, 0x1F}},
    {'9', {0x17, 0x15, 0x1F}},
    {'/', {0x18, 0x04, 0x03}},
    {'A', {0x1E, 0x05, 0x1E}},
    {'D', {0x1F, 0x11, 0x0E}},
    {'E', {0x1F, 0x15, 0x15}},
    {'F', {0x1F, 0x05, 0x05}},
    {'H', {0x1F, 0x04, 0x1F}},
    {'I', {0x11, 0x1F, 0x11}},
    {'M', {0x1F, 0x06, 0x1F}},   // upper middle block
    {'N', {0x1F, 0x01, 0x1E}},   // top-left corner + right column
    {'O', {0x1F, 0x11, 0x1F}},
    {'R', {0x1F, 0x05, 0x1A}},
    {'S', {0x17, 0x15, 0x1D}},
    {'T', {0x01, 0x1F, 0x01}},
    {'U', {0x1F, 0x10, 0x1F}},
    {'W', {0x1F, 0x18, 0x1F}},   // lower middle block
};

constexpr uint8_t kFont3Width  = 3;
constexpr uint8_t kFont3Height = 5;
constexpr uint8_t kFont3Pitch  = 4;   // 3 px glyph + 1 px gap

const uint8_t *find_glyph3(char c)
{
    for (uint8_t i = 0; i < (sizeof(kFont3) / sizeof(kFont3[0])); i++) {
        if ((char)pgm_read_byte(&kFont3[i].ch) == c) {
            return kFont3[i].col;
        }
    }
    return kFont3[0].col;   // space fallback
}

void draw_font3_char(uint8_t x, uint8_t y, char c)
{
    const uint8_t *glyph = find_glyph3(c);
    for (uint8_t col = 0; col < kFont3Width; col++) {
        uint8_t bits = pgm_read_byte(&glyph[col]);
        for (uint8_t row = 0; row < kFont3Height; row++) {
            if (bits & (1u << row)) {
                fb_set_pixel((uint8_t)(x + col), (uint8_t)(y + row));
            }
        }
    }
}

void draw_font3_string(uint8_t x, uint8_t y, const char *text, uint8_t len)
{
    for (uint8_t i = 0; i < len; i++) {
        draw_font3_char(x, y, text[i]);
        x = (uint8_t)(x + kFont3Pitch);
    }
}

// ---- Large 7-segment digits ----------------------------------------------

constexpr uint8_t kBigDigitWidth  = 13;
constexpr uint8_t kBigDigitHeight = 22;
constexpr uint8_t kBigDigitGap    = 2;
constexpr uint8_t kBigStroke      = 2;
constexpr uint8_t kBigStartX      = (kScreenWidth - (2 * kBigDigitWidth +
                                                    kBigDigitGap)) / 2; // 2

constexpr uint8_t SEG_A = 0x01;
constexpr uint8_t SEG_B = 0x02;
constexpr uint8_t SEG_C = 0x04;
constexpr uint8_t SEG_D = 0x08;
constexpr uint8_t SEG_E = 0x10;
constexpr uint8_t SEG_F = 0x20;
constexpr uint8_t SEG_G = 0x40;

const uint8_t kBigSegments[10] = {
    SEG_A | SEG_B | SEG_C | SEG_D | SEG_E | SEG_F,             // 0
    SEG_B | SEG_C,                                             // 1
    SEG_A | SEG_B | SEG_G | SEG_E | SEG_D,                     // 2
    SEG_A | SEG_B | SEG_G | SEG_C | SEG_D,                     // 3
    SEG_F | SEG_G | SEG_B | SEG_C,                             // 4
    SEG_A | SEG_F | SEG_G | SEG_C | SEG_D,                     // 5
    SEG_A | SEG_F | SEG_G | SEG_E | SEG_C | SEG_D,             // 6
    SEG_A | SEG_B | SEG_C,                                     // 7
    SEG_A | SEG_B | SEG_C | SEG_D | SEG_E | SEG_F | SEG_G,     // 8
    SEG_A | SEG_B | SEG_C | SEG_D | SEG_F | SEG_G,             // 9
};

void draw_big_digit(uint8_t x, uint8_t y, uint8_t digit)
{
    if (digit > 9) digit = 0;

    // '1' is centered in its cell (and slightly bolder) so a leading/adjacent
    // 1 doesn't look left-aligned.
    if (digit == 1) {
        fb_fill((uint8_t)(x + 5), y, 4, kBigDigitHeight);
        fb_fill((uint8_t)(x + 1), y, 4, 2);
        return;
    }

    const uint8_t seg = kBigSegments[digit];
    const uint8_t w = kBigDigitWidth;
    const uint8_t h = kBigDigitHeight;
    const uint8_t t = kBigStroke;

    // Horizontal bars: top, middle, bottom
    if (seg & SEG_A) fb_fill((uint8_t)(x + t), y, (uint8_t)(w - 2 * t), t);
    if (seg & SEG_G) fb_fill((uint8_t)(x + t), (uint8_t)(y + 10),
                             (uint8_t)(w - 2 * t), t);
    if (seg & SEG_D) fb_fill((uint8_t)(x + t), (uint8_t)(y + h - t),
                             (uint8_t)(w - 2 * t), t);

    // Vertical bars: upper half rows y+1..y+11, lower half rows y+10..y+20
    if (seg & SEG_F) fb_fill(x, (uint8_t)(y + 1), t, 11);
    if (seg & SEG_B) fb_fill((uint8_t)(x + w - t), (uint8_t)(y + 1), t, 11);
    if (seg & SEG_E) fb_fill(x, (uint8_t)(y + 10), t, 11);
    if (seg & SEG_C) fb_fill((uint8_t)(x + w - t), (uint8_t)(y + 10), t, 11);
}

void draw_big_pair(uint8_t y, uint8_t value)
{
    draw_big_digit(kBigStartX, y, (uint8_t)((value / 10) % 10));
    draw_big_digit((uint8_t)(kBigStartX + kBigDigitWidth + kBigDigitGap),
                   y, (uint8_t)(value % 10));
}

// ---- Render + rotation + flush -------------------------------------------

void render_datetime(const watch_datetime_t *now)
{
    fb_clear();

    // Large HH on top, MM below (48 of 64 rows = 75%).
    draw_big_pair(0, now->hour);
    draw_big_pair(26, now->minute);

    // Row 3: seconds (5x5, centered). y = 49..53.
    char seconds[2];
    seconds[0] = (char)('0' + (now->second / 10) % 10);
    seconds[1] = (char)('0' + now->second % 10);
    draw_font5_text_centered(49, seconds, 2);

    // Row 4: DD/MM + weekday in the 3x5 font. y = 57..61.
    // "DD/MM" = 5 chars at x=0..18, 1 px gap, "WWW" = 3 chars at x=20..30.
    static const char kWeekdayNames[7][3] = {
        {'M', 'O', 'N'}, {'T', 'U', 'E'}, {'W', 'E', 'D'}, {'T', 'H', 'U'},
        {'F', 'R', 'I'}, {'S', 'A', 'T'}, {'S', 'U', 'N'}
    };
    uint8_t wd = now->weekday % 7;
    char date[5];
    date[0] = (char)('0' + (now->day / 10) % 10);
    date[1] = (char)('0' + now->day % 10);
    date[2] = '/';
    date[3] = (char)('0' + (now->month / 10) % 10);
    date[4] = (char)('0' + now->month % 10);
    draw_font3_string(0, 57, date, 5);
    draw_font3_string(20, 57, kWeekdayNames[wd], 3);
}

void rotate_framebuffer(void)
{
    memset(g_phys, 0, sizeof(g_phys));

    for (uint8_t ly = 0; ly < kScreenHeight; ly++) {
        const uint8_t page = ly >> 3;
        const uint8_t mask = (uint8_t)(1u << (ly & 7));
        for (uint8_t lx = 0; lx < kScreenWidth; lx++) {
            if (!(g_fb[page][lx] & mask)) {
                continue;
            }
#if (WATCH_DISPLAY_ROTATION == 90)
            // Logical portrait rotated 90 deg clockwise into the landscape RAM.
            const uint8_t px = (uint8_t)(kPanelWidth - 1 - ly);   // 63 - ly
            const uint8_t py = lx;                                 // 0..31
#elif (WATCH_DISPLAY_ROTATION == 270)
            // Logical portrait rotated 90 deg counter-clockwise.
            const uint8_t px = ly;                                 // 0..63
            const uint8_t py = (uint8_t)(kPanelHeight - 1 - lx);  // 31 - lx
#else
#error "WATCH_DISPLAY_ROTATION must be 90 or 270"
#endif
            g_phys[py >> 3][px] |= (uint8_t)(1u << (py & 7));
        }
    }
}

}  // namespace

void watch_display_begin(void)
{
    twi_init();

    // Panel just got power; give it a moment before initialization.
    _delay_ms(20);

    uint8_t init_buf[sizeof(kInitSequence)];
    memcpy_P(init_buf, kInitSequence, sizeof(kInitSequence));
    twi_send_commands(init_buf, sizeof(init_buf));

    oled_set_window();

    // Clear RAM so no garbage is shown before the first render.
    memset(g_phys, 0, sizeof(g_phys));
    twi_send_data(&g_phys[0][0], kFbSize);
}

void watch_display_show_datetime(const watch_datetime_t *now)
{
    render_datetime(now);
    rotate_framebuffer();
    oled_set_window();
    twi_send_data(&g_phys[0][0], kFbSize);
}

#pragma once

// ============================================================================
// Compile-time configuration for the pocket watch backend.
// ============================================================================

// --- Initial time -----------------------------------------------------------
// v1 sets the time in code: edit these, rebuild and flash. The RTC starts
// counting from this time on every reset / battery insertion.
// 24-hour clock, date format is DD/MM (day-of-week is derived automatically).
#define WATCH_INIT_YEAR    2026
#define WATCH_INIT_MONTH   12
#define WATCH_INIT_DAY     18
#define WATCH_INIT_HOUR    12
#define WATCH_INIT_MINUTE  0
#define WATCH_INIT_SECOND  0

// --- RTC drift calibration --------------------------------------------------
// The 32.768 kHz crystal is not trusted to be exactly 32768 ticks per real
// second. Instead of blindly counting 32768 ticks = 1 s, the RTC period is
// nudged by +/- 1 tick occasionally so that on average:
//
//   real second = 32768 * (1 + ppm / 1,000,000) crystal ticks
//
// WATCH_RTC_CALIBRATION_PPM:
//   0      -> nominal 32768 ticks per second
//   > 0    -> crystal runs FAST (watch would gain time) -> period is lengthened
//   < 0    -> crystal runs SLOW (watch would lose time) -> period is shortened
//
// How to measure: let it run against a reference for 24 h and note the error.
//   ppm = (error_in_seconds / 86400) * 1,000,000
// e.g. watch is 4 s fast after 24 h -> ppm = +4/86400*1e6 ~= +46.
// Must stay within (-1,000,000 .. +1,000,000).
#define WATCH_RTC_CALIBRATION_PPM  0

// --- Button / display timing ------------------------------------------------
#define WATCH_BUTTON_DEBOUNCE_MS   20UL
#define WATCH_DISPLAY_TIMEOUT_MS   3000UL   // sleep 3 s after button release

// --- Display (external I2C SSD1306 64x32 module on J2) ----------------------
// The UI is laid out in PORTRAIT (32 wide x 64 tall) and software-rotated
// into the physical 64x32 landscape panel.
//
// Still to be verified against the physical module:
//   - I2C address: 0x3C (SA0 tied low) or 0x3D
//   - Column offset: 64-wide panels usually use a 128x32 controller with the
//     visible area centered at RAM columns 32..95 (offset 32); try 0 if your
//     module maps columns 0..63 directly.
//   - COM pin config: 0x12 is typical for 64x32 (MicroPython convention),
//     some 0.49" modules need 0x02 - change if the image is garbled/interlaced.
#define WATCH_DISPLAY_I2C_ADDRESS   0x3C
#define WATCH_DISPLAY_I2C_SPEED_HZ  100000UL
#define WATCH_DISPLAY_COL_OFFSET    32
#define WATCH_DISPLAY_COM_PINS      0x12
#define WATCH_DISPLAY_CONTRAST      0x8F    // lower = dimmer = less OLED current

// Portrait image rotation into the landscape panel:
//   90  = portrait image rotated 90 deg clockwise (default)
//   270 = rotated 90 deg counter-clockwise (use if the display is upside down
//         for your mounting orientation)
#define WATCH_DISPLAY_ROTATION      90

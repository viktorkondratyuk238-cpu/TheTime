#include "watch_backend.h"
#include "watch_time.h"
#include "watch_config.h"

#include <Arduino.h>
#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/sleep.h>
#include <util/delay.h>

// ----------------------------------------------------------------------------
// Backend: buttons, display rail power and sleep state machine.
//
// Hardware mapping (TheT1ime):
//   PA1 = U2 (TPS610994 boost) EN  -> display 3.3V rail; R1 pulls it low
//   PA2 = button SW1 to GND        -> active low, needs internal pull-up
//   PB1 = I2C SDA, PB0 = I2C SCL   -> external pull-ups to switched 3.3V rail
//   PB2/PB3 = crystal              -> owned by XOSC32K/RTC, don't touch
//   PA0 = UPDI                     -> leave alone
//
// Behaviour:
//   - Sleep in standby by default, display rail off.
//   - Button press wakes the CPU, display rail turns on after debounce.
//   - Holding the button keeps the display on.
//   - After release, wait WATCH_DISPLAY_TIMEOUT_MS (3 s), then cut the
//     display rail and go back to standby.
//   - RTC overflow wakes the CPU every second so software time keeps moving.
// ----------------------------------------------------------------------------

namespace {

// Display rail enable PA1, active high (boost EN, R1 pull-down keeps it off).
inline void display_rail_on(void)
{
    // Release / enable the I2C pins as inputs before powering the bus.
    PORTB.DIRCLR = PIN0_bm | PIN1_bm;
    PORTB.PIN0CTRL = 0x00;   // input buffer enabled, no internal pull-up
    PORTB.PIN1CTRL = 0x00;
    PORTA.OUTSET = PIN1_bm;
    _delay_ms(2);            // let the boost converter soft-start settle
}

inline void display_rail_off(void)
{
    PORTA.OUTCLR = PIN1_bm;
    TWI0.MCTRLA = 0x00;      // host off while the display bus is unpowered
    // Keep I2C lines Hi-Z; disabling the input buffers avoids leakage when
    // the external pull-ups are unpowered.
    PORTB.DIRCLR   = PIN0_bm | PIN1_bm;
    PORTB.PIN0CTRL = PORT_ISC_INPUT_DISABLE_gc;
    PORTB.PIN1CTRL = PORT_ISC_INPUT_DISABLE_gc;
}

inline bool button_raw_pressed(void)
{
    return (PORTA.IN & PIN2_bm) == 0;   // active low
}

volatile uint8_t g_events = 0;

bool     g_awake             = false;  // display rail on / active session
bool     g_btn_raw           = false;  // last raw button sample
bool     g_btn_stable        = false;  // debounced state (true = pressed)
uint32_t g_btn_raw_change_ms = 0;
uint32_t g_released_ms       = 0;

void pins_init(void)
{
    // --- Display boost enable PA1: output low (rail off) -------------------
    PORTA.OUTCLR = PIN1_bm;
    PORTA.DIRSET = PIN1_bm;

    // --- Button PA2: input + internal pull-up + pin-change interrupt --------
    PORTA.OUTSET = PIN2_bm;               // pull-up source value
    PORTA.DIRCLR = PIN2_bm;
    PORTA.PIN2CTRL = PORT_PULLUPEN_bm | PORT_ISC_BOTHEDGES_gc;

    // --- I2C PB0/PB1: inputs, input buffer off while display rail is off ----
    PORTB.DIRCLR   = PIN0_bm | PIN1_bm;
    PORTB.PIN0CTRL = PORT_ISC_INPUT_DISABLE_gc;
    PORTB.PIN1CTRL = PORT_ISC_INPUT_DISABLE_gc;

    // --- Unused pins: disable digital input buffers (no floating current) ---
    PORTA.PIN3CTRL = PORT_ISC_INPUT_DISABLE_gc;
    PORTA.PIN4CTRL = PORT_ISC_INPUT_DISABLE_gc;
    PORTA.PIN5CTRL = PORT_ISC_INPUT_DISABLE_gc;
    PORTA.PIN6CTRL = PORT_ISC_INPUT_DISABLE_gc;
    PORTA.PIN7CTRL = PORT_ISC_INPUT_DISABLE_gc;

    PORTB.PIN4CTRL = PORT_ISC_INPUT_DISABLE_gc;
    PORTB.PIN5CTRL = PORT_ISC_INPUT_DISABLE_gc;
    // PB2/PB3 are the crystal pins: leave untouched for XOSC32K.
    // PA0 is UPDI: leave untouched.

    PORTC.DIR    = 0x00;
    PORTC.PIN0CTRL = PORT_ISC_INPUT_DISABLE_gc;
    PORTC.PIN1CTRL = PORT_ISC_INPUT_DISABLE_gc;
    PORTC.PIN2CTRL = PORT_ISC_INPUT_DISABLE_gc;
    PORTC.PIN3CTRL = PORT_ISC_INPUT_DISABLE_gc;

    // --- Turn off peripherals enabled by the Arduino core at startup --------
    ADC0.CTRLA = 0;            // ADC enabled by core init -> waste in active
    TCA0.SPLIT.CTRLA = 0;      // TCA0 PWM timer enabled by core init -> off
}

void button_update(uint32_t now_ms)
{
    bool raw = button_raw_pressed();

    if (raw != g_btn_raw) {
        g_btn_raw = raw;
        g_btn_raw_change_ms = now_ms;
    }

    if ((uint32_t)(now_ms - g_btn_raw_change_ms) < WATCH_BUTTON_DEBOUNCE_MS) {
        return;
    }

    if (raw == g_btn_stable) {
        return;
    }

    g_btn_stable = raw;

    if (g_btn_stable) {
        // Stable press: wake the display if it wasn't already on.
        if (!g_awake) {
            g_awake = true;
            display_rail_on();
            g_events |= WATCH_EVT_DISPLAY_ON;
        }
        // A press while awake cancels any pending sleep countdown.
    } else {
        // Stable release: start the 3-second timeout.
        g_released_ms = now_ms;
    }
}

void enter_standby_sleep(void)
{
    // Standby stops the CPU and unused peripherals but keeps XOSC32K + RTC
    // alive (both have RUNSTDBY set). Wake sources: RTC overflow (1 Hz) and
    // the PA2 pin-change interrupt.
    set_sleep_mode(SLEEP_MODE_STANDBY);
    sleep_enable();
    sei();          // the instruction after SEI executes before pending IRQs
    sleep_cpu();
    sleep_disable();
}

}  // namespace

ISR(PORTA_PORT_vect)
{
    // Acknowledge PA2 pin-change; just waking the CPU is enough, the debounce
    // state machine samples the pin once the main loop resumes.
    PORTA.INTFLAGS = PIN2_bm;
}

void watch_backend_begin(void)
{
    pins_init();
    timekeeping_begin();
    display_rail_off();

    g_awake     = false;
    g_btn_raw   = false;
    g_btn_stable = false;
    g_events    = 0;
    g_btn_raw_change_ms = millis();
    g_released_ms       = g_btn_raw_change_ms;
}

void watch_backend_task(void)
{
    uint32_t now_ms = millis();
    button_update(now_ms);

    if (g_awake) {
        // Sleep only after release is debounced and the timeout elapsed.
        if (!g_btn_stable && !g_btn_raw) {
            if ((uint32_t)(now_ms - g_released_ms) >= WATCH_DISPLAY_TIMEOUT_MS) {
                g_awake = false;
                display_rail_off();
                g_events |= WATCH_EVT_DISPLAY_OFF;
            }
        }
    }

    // Record second ticks for the UI while the display is on; while asleep
    // the flag is simply cleared so it doesn't pile up.
    if (timekeeping_take_second_tick() && g_awake) {
        g_events |= WATCH_EVT_SECOND_TICK;
    }

    if (!g_awake) {
        // Only sleep when the button is released (raw and debounced).
        if (!g_btn_stable && !g_btn_raw) {
            enter_standby_sleep();
        }
    }
}

bool watch_backend_display_on(void)
{
    return g_awake;
}

watch_datetime_t watch_backend_now(void)
{
    return timekeeping_now();
}

uint8_t watch_backend_take_events(void)
{
    uint8_t sreg = SREG;
    cli();
    uint8_t ev = g_events;
    g_events = 0;
    SREG = sreg;
    return ev;
}

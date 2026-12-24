#include "watch_time.h"
#include "watch_config.h"

#include <avr/io.h>
#include <avr/interrupt.h>
#include <util/delay.h>

// ----------------------------------------------------------------------------
// RTC-based timekeeping on ATtiny1616
//
// Hardware path:
//   32.768 kHz crystal on PB2/TOSC1 + PB3/TOSC2  ->  XOSC32K
//   -> RTC.CLKSEL = TOSC32K
//   -> RTC counter, prescaler /1, overflow interrupt (RTC_CNT_vect)
//   -> RTC.CTRLA.RUNSTDBY + XOSC32K RUNSTDBY keep both alive in standby sleep
//
// Normally an overflow happens every 32768 ticks (= 1 s). With calibration
// enabled (WATCH_RTC_CALIBRATION_PPM != 0), RTC.PER is occasionally adjusted
// by +/- 1 tick (see rtc_schedule_next_period) so the counter tracks real
// seconds rather than blindly trusting "32768 ticks == 1 Hz".
//
// Note: we drive the RTC via CTRLA/PER/INTCTRL (not the PIT) so that we can
// use arbitrary periods. Per the tinyAVR 1-series errata, RTC.CTRLA is
// written exactly once, at init, and RTC/PIT are never disabled again.
// ----------------------------------------------------------------------------

namespace {

constexpr uint16_t RTC_NOMINAL_TICKS_PER_SECOND = 32768;
constexpr uint16_t RTC_NOMINAL_PERIOD_REG      = RTC_NOMINAL_TICKS_PER_SECOND - 1;
constexpr int32_t  PPM_SCALE                   = 1000000L;

static_assert(WATCH_RTC_CALIBRATION_PPM > -PPM_SCALE &&
              WATCH_RTC_CALIBRATION_PPM <  PPM_SCALE,
              "WATCH_RTC_CALIBRATION_PPM must be between -1,000,000 and +1,000,000");

volatile watch_datetime_t g_now;
volatile bool             g_second_tick = false;

int32_t  g_cal_accum   = 0;   // fractional tick accumulator, in ppm units
uint16_t g_current_per = RTC_NOMINAL_PERIOD_REG;

bool is_leap_year(uint16_t year)
{
    return (year % 4 == 0) && ((year % 100 != 0) || (year % 400 == 0));
}

uint8_t days_in_month(uint16_t year, uint8_t month)
{
    static const uint8_t kDays[12] = {31, 28, 31, 30, 31, 30,
                                      31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 31;
    if (month == 2 && is_leap_year(year)) return 29;
    return kDays[month - 1];
}

// Sakamoto's algorithm; returns 0 = Monday .. 6 = Sunday.
uint8_t weekday_from_date(uint16_t year, uint8_t month, uint8_t day)
{
    static const uint8_t kTable[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    uint16_t y = year;
    if (month < 3) y--;
    uint8_t w = (uint8_t)((y + y / 4 - y / 100 + y / 400 +
                           kTable[month - 1] + day) % 7);   // 0 = Sunday
    return (uint8_t)((w + 6) % 7);                          // 0 = Monday
}

// Compute the RTC period for the NEXT one-second cycle. Each overflow adds
// WATCH_RTC_CALIBRATION_PPM to the accumulator; when a full 1,000,000 ppm
// accumulates we add (fast crystal) or remove (slow crystal) one tick from
// the period. Over time the average second is corrected by the exact ppm
// amount, with at most one crystal tick of jitter.
void rtc_schedule_next_period(void)
{
    int32_t acc = g_cal_accum + (int32_t)WATCH_RTC_CALIBRATION_PPM;
    int16_t extra_ticks = 0;

    if (acc >= PPM_SCALE) {
        acc -= PPM_SCALE;
        extra_ticks = 1;
    } else if (acc <= -PPM_SCALE) {
        acc += PPM_SCALE;
        extra_ticks = -1;
    }
    g_cal_accum = acc;

    uint16_t per = (uint16_t)(RTC_NOMINAL_PERIOD_REG + extra_ticks);
    if (per != g_current_per) {
        // Synchronize the new period into the 32 kHz clock domain.
        while (RTC.STATUS & RTC_PERBUSY_bm) {
        }
        RTC.PER = per;
        g_current_per = per;
    }
}

void increment_clock(void)
{
    watch_datetime_t t;
    // ISR context: copy out, increment, write back.
    t.year    = g_now.year;
    t.month   = g_now.month;
    t.day     = g_now.day;
    t.weekday = g_now.weekday;
    t.hour    = g_now.hour;
    t.minute  = g_now.minute;
    t.second  = g_now.second;

    if (++t.second >= 60) {
        t.second = 0;
        if (++t.minute >= 60) {
            t.minute = 0;
            if (++t.hour >= 24) {
                t.hour = 0;
                t.weekday = (uint8_t)((t.weekday + 1) % 7);
                if (++t.day > days_in_month(t.year, t.month)) {
                    t.day = 1;
                    if (++t.month > 12) {
                        t.month = 1;
                        t.year++;
                    }
                }
            }
        }
    }

    g_now.year    = t.year;
    g_now.month   = t.month;
    g_now.day     = t.day;
    g_now.weekday = t.weekday;
    g_now.hour    = t.hour;
    g_now.minute  = t.minute;
    g_now.second  = t.second;
}

}  // namespace

ISR(RTC_CNT_vect)
{
    RTC.INTFLAGS = RTC_OVF_bm;   // write 1 to clear
    rtc_schedule_next_period();  // prepare the next ~1 s period
    increment_clock();
    g_second_tick = true;
}

void timekeeping_begin(void)
{
    // Compile-time initial time.
    g_now.year    = WATCH_INIT_YEAR;
    g_now.month   = WATCH_INIT_MONTH;
    g_now.day     = WATCH_INIT_DAY;
    g_now.weekday = weekday_from_date(WATCH_INIT_YEAR, WATCH_INIT_MONTH,
                                      WATCH_INIT_DAY);
    g_now.hour    = WATCH_INIT_HOUR;
    g_now.minute  = WATCH_INIT_MINUTE;
    g_now.second  = WATCH_INIT_SECOND;

    g_second_tick = false;
    g_cal_accum   = 0;

    // Enable the external 32.768 kHz crystal oscillator and keep it running
    // in standby sleep (protected register requires the CCP signature).
    _PROTECTED_WRITE(CLKCTRL.XOSC32KCTRLA,
                     CLKCTRL_ENABLE_bm | CLKCTRL_RUNSTDBY_bm |
                     CLKCTRL_CSUT_32K_gc);

    // Wait (bounded) for the crystal oscillator to come up so the RTC starts
    // from a clean clock. ~32K startup cycles is ~1 s; allow up to 2 s.
    for (uint16_t timeout = 2000;
         timeout && !(CLKCTRL.MCLKSTATUS & CLKCTRL_XOSC32KS_bm);
         timeout--) {
        _delay_ms(1);
    }

    // Select the crystal as the RTC clock source.
    RTC.CLKSEL = RTC_CLKSEL_TOSC32K_gc;

    // Program the nominal 1-second period (32768 ticks, counter counts 0..PER).
    while (RTC.STATUS & RTC_PERBUSY_bm) {
    }
    RTC.PER     = RTC_NOMINAL_PERIOD_REG;
    g_current_per = RTC_NOMINAL_PERIOD_REG;

    RTC.INTFLAGS = RTC_OVF_bm;   // clear any stale overflow flag
    RTC.INTCTRL  = RTC_OVF_bm;   // enable overflow interrupt

    // Enable RTC, prescaler /1, and keep it running in standby sleep.
    // CTRLA is written only once (writing it again resets the prescaler).
    RTC.CTRLA = RTC_PRESCALER_DIV1_gc | RTC_RTCEN_bm | RTC_RUNSTDBY_bm;

    // First calibration step (sets the fractional accumulator rolling).
    rtc_schedule_next_period();
}

watch_datetime_t timekeeping_now(void)
{
    watch_datetime_t out;
    uint8_t sreg = SREG;
    cli();
    out.year    = g_now.year;
    out.month   = g_now.month;
    out.day     = g_now.day;
    out.weekday = g_now.weekday;
    out.hour    = g_now.hour;
    out.minute  = g_now.minute;
    out.second  = g_now.second;
    SREG = sreg;
    return out;
}

bool timekeeping_take_second_tick(void)
{
    uint8_t sreg = SREG;
    cli();
    bool tick = g_second_tick;
    g_second_tick = false;
    SREG = sreg;
    return tick;
}

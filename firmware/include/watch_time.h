#pragma once

#include <stdint.h>

// Calendar/clock snapshot. All fields are already split into display-friendly
// values (24 h, DD/MM, weekday 0 = Monday .. 6 = Sunday).
typedef struct {
    uint16_t year;      // full year, e.g. 2026
    uint8_t  month;     // 1..12
    uint8_t  day;       // 1..31
    uint8_t  weekday;   // 0 = Monday .. 6 = Sunday
    uint8_t  hour;      // 0..23
    uint8_t  minute;    // 0..59
    uint8_t  second;    // 0..59
} watch_datetime_t;

// Start the 32.768 kHz crystal + RTC and load the compile-time initial time.
void timekeeping_begin(void);

// Atomically read the current time/date.
watch_datetime_t timekeeping_now(void);

// Returns true once for every RTC second tick since the last call.
bool timekeeping_take_second_tick(void);

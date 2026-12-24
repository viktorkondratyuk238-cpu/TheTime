#pragma once

#include <stdint.h>
#include "watch_time.h"

// Event bits returned by watch_backend_take_events().
#define WATCH_EVT_DISPLAY_ON   0x01   // button press woke the display
#define WATCH_EVT_SECOND_TICK  0x02   // RTC ticked while display is on
#define WATCH_EVT_DISPLAY_OFF  0x04   // timeout elapsed, display rail cut

// Configure pins, start timekeeping, leave the display off and sleeping.
void watch_backend_begin(void);

// Call continuously from loop(). Handles button debounce, the 3-second
// after-release timeout, display rail power and entering standby sleep.
// While asleep this function blocks in standby until an interrupt
// (1 Hz RTC wake or button pin-change) returns it.
void watch_backend_task(void);

// True while the display rail is powered.
bool watch_backend_display_on(void);

// Atomic copy of the current time.
watch_datetime_t watch_backend_now(void);

// Test-and-clear pending backend events (bitmask of WATCH_EVT_*).
uint8_t watch_backend_take_events(void);

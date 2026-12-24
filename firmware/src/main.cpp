#include <Arduino.h>

#include "watch_backend.h"
#include "watch_display.h"

// ----------------------------------------------------------------------------
// Pocket watch firmware - entry point.
//
// Backend (watch_backend): RTC/timekeeping, button, display rail power, sleep.
// UI (watch_display):      SSD1306 64x32 driver + HH over MM / seconds / date.
//
// Events from the backend:
//   WATCH_EVT_DISPLAY_ON  -> rail just came up; re-initialize the panel + draw
//   WATCH_EVT_SECOND_TICK -> RTC ticked while display is on; redraw
//   WATCH_EVT_DISPLAY_OFF -> timeout elapsed; rail already cut
// ----------------------------------------------------------------------------

void setup(void)
{
    watch_backend_begin();
}

void loop(void)
{
    // Blocks in standby while asleep; returns after button press or RTC tick.
    watch_backend_task();

    uint8_t events = watch_backend_take_events();

    if (events & WATCH_EVT_DISPLAY_ON) {
        // The display is powered down between sessions, so init each wake.
        watch_display_begin();
        watch_datetime_t now = watch_backend_now();
        watch_display_show_datetime(&now);
    } else if (events & WATCH_EVT_SECOND_TICK) {
        watch_datetime_t now = watch_backend_now();
        watch_display_show_datetime(&now);
    }
}

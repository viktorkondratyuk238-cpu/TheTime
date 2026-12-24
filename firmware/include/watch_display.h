#pragma once

#include "watch_time.h"

// Minimal bare-metal I2C + SSD1306 64x32 driver and UI renderer.
//
// Call watch_display_begin() whenever WATCH_EVT_DISPLAY_ON arrives (the panel
// is powered down between sessions, so it needs a full re-init each wake).
// Then call watch_display_show_datetime() for each draw.
void watch_display_begin(void);

void watch_display_show_datetime(const watch_datetime_t *now);

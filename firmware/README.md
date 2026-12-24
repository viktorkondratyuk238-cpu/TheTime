# Pocket watch firmware — backend

PlatformIO project for the ATtiny1616 watch (`TheT1ime` hardware). UI/display
code is not written yet; this is the timekeeping, button, power and sleep
backend.

## Build / flash

```bash
pio run                                    # build
pio run -t upload -p /dev/ttyUSB0          # flash over UPDI (SerialUPDI)
```

Toolchain: PlatformIO `atmelmegaavr` + megaTinyCore Arduino framework,
16 MHz internal oscillator, BOD disabled. UPDI is on PA0 via J1.

## How it behaves

- Sleeps in **standby** by default, CPU stopped, 32.768 kHz crystal + RTC
  running, display 3.3 V rail (boost EN on PA1) off.
- Button press on PA2 wakes via pin-change interrupt, debounced 20 ms, then
  turns on the display rail.
- Holding the button keeps the display on.
- After release, waits 3 s (`WATCH_DISPLAY_TIMEOUT_MS`), cuts the rail and
  goes back to standby.
- RTC overflow interrupts wake the CPU once per second so time advances in
  software; sleep current is dominated by the RTC + crystal oscillators.

## Files

| File | Purpose |
|------|---------|
| `include/watch_config.h` | Initial time in code, RTC calibration ppm, timing constants, display config |
| `include/watch_time.h` / `src/watch_time.cpp` | Crystal + RTC driver, calendar, drift calibration |
| `include/watch_backend.h` / `src/watch_backend.cpp` | Pin setup, button debounce, display rail power, sleep |
| `include/watch_display.h` / `src/watch_display.cpp` | Bare-metal TWI + SSD1306 64x32 driver, fonts, UI layout |
| `src/main.cpp` | `setup()` / `loop()`, wires backend events to the display |

## UI layout (portrait 32x64)

The UI is rendered in a portrait 32x64 logical framebuffer and software-rotated
into the physical 64x32 landscape panel RAM (`WATCH_DISPLAY_ROTATION`, 90 or
270 deg).

```
+------------------------+  y=0
|     [ H ] [ H ]        |  large hours   (rows 0..21)
|                        |  gap           (rows 22..25)
|     [ M ] [ M ]        |  large minutes (rows 26..47)
|           SS           |  small seconds (rows 49..53)
|       DD/MM  WWW       |  small date + weekday (rows 57..61)
+------------------------+  y=63
```

- 24-hour HH/MM, DD/MM, weekday `MON..SUN` (0 = Monday).
- Big HH/MM block is 48 of 64 rows = 75%.
- Display is re-initialized on every `WATCH_EVT_DISPLAY_ON` because its 3.3V
  rail is cut during sleep.
- Tune `WATCH_DISPLAY_I2C_ADDRESS` (0x3C/0x3D), `WATCH_DISPLAY_COL_OFFSET`
  (32 typical for 64-wide panels, try 0), `WATCH_DISPLAY_COM_PINS`
  (0x12 typical, try 0x02), and `WATCH_DISPLAY_ROTATION` (90/270 if the
  display is upside down for your mounting) in `watch_config.h`.

## Initial time

Set `WATCH_INIT_YEAR/MONTH/DAY/HOUR/MINUTE/SECOND` in `watch_config.h`, rebuild
and flash. Day-of-week is computed from the date automatically.

## RTC calibration

`WATCH_RTC_CALIBRATION_PPM` in `watch_config.h` (default 0):

- positive = crystal is fast, negative = crystal is slow
- measured as `ppm = (error_seconds / 86400) * 1e6` after 24 h
- implementation accumulates ppm fractionally and occasionally adjusts
  `RTC.PER` by ±1 tick (32768 ticks / 32767 ticks), so the average second is
  corrected without skipping whole seconds.

## UI hook

`watch_backend_take_events()` returns:

- `WATCH_EVT_DISPLAY_ON` — rail just turned on; init/draw display here
- `WATCH_EVT_SECOND_TICK` — RTC ticked while display on; redraw
- `WATCH_EVT_DISPLAY_OFF` — timeout elapsed, rail already off

`watch_backend_now()` returns the current `watch_datetime_t` (24 h, DD/MM,
weekday 0 = Monday .. 6 = Sunday). Note: display I2C pins are PB1 (SDA) /
PB0 (SCL) and the display module's address/reset/geometry still need to be
confirmed against the physical module.

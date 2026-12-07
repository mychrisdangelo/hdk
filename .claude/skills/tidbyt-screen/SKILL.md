---
name: tidbyt-screen
description: See exactly what is on the Tidbyt's 64x32 LED screen right now (pixel-exact framebuffer grab as PNG), and read live device health. Use when asked to look at / check / screenshot the screen, or whenever you need to verify UI changes on the real device.
---
# See the screen

1. `python3 tools/tb.py screen` — tries HTTP (`/api/v1/screen.ppm` via mDNS or `--host <ip>`), falls back to the USB serial console command `screen`. Force USB with `--serial`.
2. It prints the PNG path (`logs/screen-*.png`, 10× scale). **Read that PNG** to actually look at it.
3. Live state: `python3 tools/tb.py health [--serial]` (heap, WiFi, pad, report rate, latency, frames).

Notes:
- This is the framebuffer the firmware sent to the LEDs — exact RGB values, not a photo. Real LEDs look brighter/more saturated; dim colours (≈10%) read as "hazy" on the panel.
- Serial attach never reboots the device (tb.py asserts DTR+RTS before open). Don't use `pio device monitor` or raw pyserial defaults — they reset the board.
- Compare before/after by grabbing twice; the log line reports how many pixels are lit.

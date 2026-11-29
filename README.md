# EyeShow

Animated glowing cosplay eyes on Waveshare ESP32-C6 AMOLED boards.

Currently implemented: **Twin synced Arcane Evolved Viktor eyes** for a 3D-printed Viktor mask on two **Waveshare ESP32-C6-Touch-AMOLED-1.64** (SKU 34055) boards, wirelessly synchronized over **ESP-NOW**.

Planned next:
- **Vel'Koz eye** on **Waveshare ESP32-C6-Touch-AMOLED-1.43-B** (SKU 31905, round 466×466 CO5300 QSPI) — add as a second board profile in `board_config.h` and a new eye module (`eye_velkoz.{h,cpp}`).
- Optional **Android BLE gyro remote** (NimBLE on the elected Leader, running simultaneously with ESP-NOW via ESP32-C6 Wi-Fi/BLE coexistence, feeding `eye_viktor_set_external_gaze(...)`).

---

## Hardware Notes — Waveshare ESP32-C6-Touch-AMOLED-1.64 (SKU 34055)

Verified directly against `waveshareteam/ESP32-C6-Touch-AMOLED-1.64`:
- **MCU**: ESP32-C6 (160 MHz RV32IMAC — **no hardware FPU**, 512 KB HP SRAM, 16 MB Flash, **no PSRAM**). Keep per-pixel inner loops pure integer + LUTs!
- **AMOLED**: 1.64" 280×456 physical portrait (`CO5300` driven via `esp_lcd_sh8601` over 40 MHz QSPI DMA).
  - Pins: `CS=10, PCLK=11, D0=4, D1=5, D2=7, D3=19, RST=21` (note: third-party sites often misquote `RST=20`; official pin is **21**).
  - **`x_gap = 0x14`** (20-pixel column offset), **even 2-pixel alignment** required for draw windows, and **big-endian (byte-swapped) RGB565**.
  - Rendered logically in **landscape 456×280** (`lx = py`, `ly = 279 - px`) using double-buffered 38-row DMA strips (`PANEL_STRIP_H = 38`, 12 strips/frame, ~42.5 KB DMA RAM).
- **Touch**: FocalTech `FT3168`/`FT6146` on I2C (`SDA=18, SCL=8, addr=0x38`). NACKs while asleep/untouched — never permanently disable polling on an initial init NACK.
- **Extras onboard**: `BOOT` button on `GPIO 9` (active LOW), `QMI8658` 6-axis IMU on the same I2C bus (`SDA=18, SCL=8`).

---

## Project Layout

| File | Purpose |
| --- | --- |
| `eyeshow.ino` | Main loop: ESP-NOW role/event handling, touch & BOOT polling, brightness updates, DMA frame streaming, serial FPS telemetry |
| `board_config.h` | Board pinout & panel geometry selector (`BOARD_WAVESHARE_C6_AMOLED_1_64`; ready for `1_43B`) |
| `esp_lcd_sh8601.{h,c}` | Waveshare/Espressif QSPI `CO5300`/`SH8601` `esp_lcd` panel driver |
| `display_amoled.{h,cpp}` | Double-buffered QSPI DMA strip driver + hardware brightness (`0x51`) + `rgb565_be()` |
| `touch_ft3168.{h,cpp}` | Non-blocking I2C capacitive touch reader mapped to landscape `(lx, ly)` |
| `sync_espnow.{h,cpp}` | Zero-config ESP-NOW broadcast sync (channel 1). Higher MAC auto-elects `LEADER`; auto-failover after 1.5 s; Follower forwards touch & BOOT presses to Leader |
| `eye_viktor.{h,cpp}` | Evolved Viktor orb: 3D spherical refraction, vortex-warped true-gold swirl, blue-dominant opalescence, metaball Arcane Anomaly corruption, seamless amber halo, calm (~50%) → periodic smooth 2× blaze (50/50 normal vs blinding solar-yellow overdrive) |
| `Makefile` | Build, single-board flash, multi-board `flash-all`, serial monitor |

---

## Build & Flash

Toolchain installed on this Mac: `arduino-cli` (Homebrew) + `esp32:esp32@4.0.0` core (`esp32:esp32:esp32c6`).

```sh
make build                      # compile to /tmp/eyeshow-build
make flash PORT=/dev/cu.usbmodem1101
make flash-all                  # build + flash every connected /dev/cu.usbmodem*
make monitor PORT=/dev/cu.usbmodem1101
```

Notes:
- FQBN: `esp32:esp32:esp32c6:CDCOnBoot=cdc,FlashSize=16M,CPUFreq=160` (`CDCOnBoot=cdc` is required for USB Serial/JTAG output).
- Current sketch uses ~1.13 MB (86%) of the default 1.3 MB app slot; when adding BLE (NimBLE) later, add `PartitionScheme=app3M_fat9M_16MB` (or `huge_app`) to `FQBN`.
- Controls on Viktor firmware: **BOOT button** cycles gaze mode (`subtle-gaze` → `centered` → `active-gaze`) across both synced eyes; **Touch / Drag** steers gaze and triggers a synced 2× blaze.

## Git Milestones

- `v1-gold-opal` — Seamless opalescent gold Viktor orb with calm → 2× periodic swell
- `v2-arcane-anomaly` — Warmer true-gold + richer ice-blue opal + organic metaball Arcane Anomaly corruption
- `v3-espnow-sync` — Zero-config ESP-NOW Leader/Follower auto-sync & bidirectional touch/BOOT forwarding
- `v4-solar-overdrive` — Occasional blinding solar-yellow overdrive blaze synced over ESP-NOW (tuned to 50/50 on `HEAD`)

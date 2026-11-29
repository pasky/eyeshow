# EyeShow

Animated glowing cosplay eyes on Waveshare ESP32-C6 AMOLED boards.

Currently implemented:
- **Twin synced Arcane Evolved Viktor eyes** for a 3D-printed Viktor mask on two **Waveshare ESP32-C6-Touch-AMOLED-1.64** (SKU 34055) boards, wirelessly synchronized over **ESP-NOW**.
- **Vel'Koz, the Eye of the Void** on **Waveshare ESP32-C6-Touch-AMOLED-1.43-B** (SKU 31905, round 466×466 CO5300 QSPI + FT6146 touch + TCA9554 battery power latch).

Planned next:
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

## Hardware Notes — Waveshare ESP32-C6-Touch-AMOLED-1.43-B (SKU 31905)

Verified directly against `waveshareteam/ESP32-C6-Touch-AMOLED-1.43`:
- **AMOLED**: 1.43" round 466×466 (`CO5300` driven via `esp_lcd_sh8601` over 40 MHz QSPI DMA).
  - Pins: `CS=10, PCLK=11, D0=4, D1=5, D2=6, D3=7, RST=3` (note `D2/D3/RST` differ from 1.64!).
  - **`x_gap = 0x06`** (6-pixel column offset), **even 2-pixel alignment** required for draw windows, and **big-endian RGB565**.
  - Direct 1:1 coordinates (`466×466`) using double-buffered 26-row DMA strips (`PANEL_STRIP_H = 26`, 17×26 + 24, ~48.5 KB DMA RAM).
- **Touch**: FocalTech `FT6146` on I2C (`SDA=18, SCL=8, addr=0x38`).
- **Battery & Speaker Power**: `TCA9554` I/O expander (`addr=0x20`): `P6=HIGH` latches Li-Ion battery power ON; `P7=HIGH` enables the onboard speaker PA amplifier (auto-disabled when idle to eliminate hiss & save battery).
- **Audio**: `ES8311` DAC (`I2C 0x18`) over I2S (`MCLK=19, BCLK=21, WS=22, DOUT=23, DIN=20`) driving the `-B` case's **1217 8Ω 2W cavity speaker** with 4-bit block-framed **IMA-ADPCM (`.adp`)** streamed from a dedicated **13.5 MB LittleFS partition** (`0x310000` in `partitions.csv` — persists across firmware reflashes!).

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
| `eye_velkoz.{h,cpp}` | Vel'Koz Void eye (466×466 round): exact 3D geodesic spherical projection, smoky dark-core almond slit with soft feathered 360° radial corona plumes, backlit hot-magenta Fresnel glass dome, curved 3D procedural surface lightning tendrils, and razor-thin camera-space optical anamorphic flare erupting into a Life Form Disintegration Ray starburst |
| `audio_velkoz.{h,cpp}` | Non-blocking ES8311 I2S DMA + 4-bit IMA-ADPCM (`.adp`) audio player streaming from the dedicated 13.5 MB LittleFS flash partition (`0x310000`) |
| `partitions.csv` | Custom 16 MB flash partition table (`3 MB app0` + `13.5 MB LittleFS` audio bank) |
| `tools/encode_adpcm.py` | Converts `.wav`/`.mp3`/`.m4a`/`.ogg`/`.flac` clips into normalized 24 kHz mono IMA-ADPCM `.adp` files (plus built-in Void SFX demo synthesizer) |
| `Makefile` | Multi-target build (`viktor` / `velkoz`), independent audio partition flashing (`flash-velkoz-audio`), multi-board `flash-all`, serial monitor |

---

## Build & Flash

Toolchain installed on this Mac: `arduino-cli` (Homebrew) + `esp32:esp32@4.0.0` core (`esp32:esp32:esp32c6`).

```sh
make build-velkoz                                   # compile Vel'Koz (1.43-B) to /tmp/eyeshow-build-velkoz
make flash-velkoz PORT=/dev/cu.usbmodem101          # flash firmware ONLY (preserves 13.5 MB audio partition!)
make flash-velkoz-audio PORT=/dev/cu.usbmodem101    # encode audio_src/velkoz/* -> IMA-ADPCM & flash ONLY 0x310000
make build-viktor                                   # compile Viktor (1.64) to /tmp/eyeshow-build-viktor
make flash-viktor PORT=/dev/cu.usbmodem3            # build + flash single Viktor 1.64
make flash-all TARGET=viktor                        # flash every connected Viktor board
make monitor PORT=/dev/cu.usbmodem101
```

Notes:
- FQBN: `esp32:esp32:esp32c6:CDCOnBoot=cdc,FlashSize=16M,PartitionScheme=custom,CPUFreq=160` (`CDCOnBoot=cdc` is required for USB Serial/JTAG output; `PartitionScheme=custom` loads `partitions.csv`).
- Drop Vel'Koz voice lines into `audio_src/velkoz/` (`boot.*` for startup, `voice_*.*` or any other name for random tap/periodic voice lines; eye flares stay silent) and run `make flash-velkoz-audio PORT=...`. At 24 kHz IMA-ADPCM (`12 KB/s`), the 13.5 MB partition holds **~19 minutes** (~250+ clips).
- Controls on Viktor firmware: **BOOT button** cycles gaze mode (`subtle-gaze` → `centered` → `active-gaze`) across both synced eyes; **Touch / Drag** steers gaze and triggers a synced 2× blaze.
- Controls on Vel'Koz firmware: **BOOT button** cycles gaze mode (`scanning` → `centered` → `frenzy`); **Touch / Drag** locks Vel'Koz's 3D gaze onto your finger, triggers a **Life Form Disintegration Ray** starburst surge, and plays a random voice line (idle quotes play every ~8–12 min). While speaking, a real-time **3-band voice equalizer** pulses the almond slit, 360° radial corona plumes, horizontal optical streak, AMOLED brightness, and electric surface tendrils in sync with the speaker.

## Git Milestones

- `v1-gold-opal` — Seamless opalescent gold Viktor orb with calm → 2× periodic swell
- `v2-arcane-anomaly` — Warmer true-gold + richer ice-blue opal + organic metaball Arcane Anomaly corruption
- `v3-espnow-sync` — Zero-config ESP-NOW Leader/Follower auto-sync & bidirectional touch/BOOT forwarding
- `v4-solar-overdrive` — Occasional blinding solar-yellow overdrive blaze synced over ESP-NOW (tuned to 50/50)
- `v5-velkoz-void-eye` — Vel'Koz 3D geodesic Void eye on Waveshare ESP32-C6-Touch-AMOLED-1.43-B (466×466 round, TCA9554 battery latch, soft radial corona, procedural curved 3D lightning, optical anamorphic Disintegration burst)
- `v6-velkoz-audio` — Full 16 MB Flash layout (`3 MB app0` + independent `13.5 MB` LittleFS audio partition), ES8311 I2S IMA-ADPCM (`.adp`) voice player with automatic TCA9554 PA gating, and real-time 3-band voice-reactive equalizer eye pulsing

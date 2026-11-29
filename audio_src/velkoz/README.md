# Vel'Koz Audio Clips

Drop any `.wav`, `.mp3`, `.m4a`, `.aiff`, `.flac`, or `.ogg` files here and run:

```sh
make flash-velkoz-audio PORT=/dev/cu.usbmodem1101
```

Files are automatically converted to **24 kHz mono 4-bit IMA-ADPCM (`.adp`)**, normalized, packed into a **13.5 MB LittleFS partition** (`0x310000`), and flashed independently of firmware (`make flash-velkoz` never overwrites your audio bank!).

### Filename Conventions
- `boot.*` — played once on power-on (optional)
- `voice_*.*` (or any other filename except `surge_*`) — played randomly as Vel'Koz voice lines on tap or periodically (e.g. `voice_disintegration.mp3`, `knowledge.wav`)
- `surge_*.*` — reserved optional SFX pool (`audio_velkoz_play_surge()`; eye flares stay silent by default)

If this folder has no audio clips yet, `make flash-velkoz-audio` synthesizes built-in Void demo SFX (`boot.adp`, `surge_beam.adp`, `voice_scan.adp`) so you can verify the onboard ES8311 speaker right away.

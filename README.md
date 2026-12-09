# Blackbox (Scatola Nera)

A "black box of the day" for the **Waveshare ESP32-S3-Touch-AMOLED-1.75** (466×466 round AMOLED):
it passively records what happens around it — sound levels, how many Wi-Fi networks are around,
battery — and shows it only when the screen is on. **What happens, not what is said:** raw audio
is never stored, only levels and labels.

## Install

- **First time, from the browser:** https://raxp122.github.io/Blackbox/ (desktop Chrome or Edge, USB cable).
- **By hand:** `blackbox.bin` from the [latest release](https://github.com/raxp122/Blackbox/releases/latest) at `0x0`:
  ```bash
  esptool.py --chip esp32s3 write_flash 0x0 blackbox.bin
  ```
- After flashing the screen stays black: hold **PWR** ~8 s, then press it again.

## Use

| Button | Short press | Long press (2 s) |
|---|---|---|
| PWR | screen off ↔ clock | power off |
| BOOT | unlock / lock (back in menus) | network mode (Wi-Fi, time, updates) |

States: **clock** (locked, low brightness, updated once a minute), **unlocked** (details, tap for
the menu; locks again after 30 s), **screen off** (still recording), **off** (only the RTC runs;
also automatic below 10% battery).

**Network mode:** everything on the touch screen. Pick the home Wi-Fi from the list and type the
password on the on-screen keyboard; once connected the board checks GitHub for a new version, and
"Installa" (or BOOT) updates it. PWR or "Esci" exits; after 10 minutes without touches it exits by
itself. Outside this mode the board never connects to any network.

Screen: three rings of 120 one-minute segments (last 2 hours): outer = sound level (dB, not
calibrated), middle = Wi-Fi networks around, inner = battery. With a microSD the board logs one row
per minute to `/scatola_nera.csv`.

## Build

Arduino-ESP32 core 3.3.10 and the libraries in `examples/arduino/libraries` of
[waveshareteam/ESP32-S3-Touch-AMOLED-1.75](https://github.com/waveshareteam/ESP32-S3-Touch-AMOLED-1.75):

```bash
arduino-cli compile --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,CDCOnBoot=cdc" --libraries <waveshare-repo>/examples/arduino/libraries ScatolaNera --output-dir build
```

Every push is built by GitHub Actions; a push to `main` publishes a release (the boards update
from it) and the web installer. See `CLAUDE.md` for the details and `CHANGELOG.md` for the history.

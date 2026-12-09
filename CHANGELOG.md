# Changelog

## Next

- Version 0.10: the sounds screen with a dial.
  - Unlocked, "Suoni di oggi" is position 0 of a dial: run a finger along the edge (start more
    than 150 px from the centre, ~24° per step, clockwise = next) or swipe up/down. After the
    summary there is one card per sound heard today, most frequent first: name, how many times,
    last time, an example AudioSet label, best confidence. Dots inside the rings show the
    position. A rotation never counts as a tap; a tap still switches to the details.
  - Today's data per group (count, last time, best confidence and its label) is rebuilt from
    `/suoni/YYYY-MM-DD.csv` at boot.
  - Minutes with a recognised sound are violet ticks on the dB ring.
- Diagnostics to share, as in AmuletOS:
  - settings > "Diagnostica (QR)": a short record (version, reset reason, battery, SD, sound
    model state and TFLite Micro message, inference time, errors, heap/PSRAM, core dump summary
    if any, the tail of the log) as up to 6 QR codes, tap for the next one. They open
    `diag.html` on GitHub Pages, which joins the parts and shows the text to copy (the text
    stays in the link fragment, never sent to a server).
  - in network mode, once connected, the board serves a read-only page at `http://<ip>/`:
    record, recent log, and the CSV files of the microSD (`/`, `/suoni`, `/giorni`). The status
    screen shows the address; a tap on it shows it as a QR.
  - every firmware message (`dlog()`) also goes to an 8 KB log in PSRAM, with the time.
  - the release also carries `blackbox.elf`, to decode the core dump addresses.
- Sound model: "errore TFLite Micro" now says why. TFLite Micro messages (normally on the IDF
  console, invisible over the USB CDC) are captured while the interpreter is prepared and while
  it runs, and shown on the boot checklist (for 6 s), on the "Suoni di oggi" screen and on the
  serial port, with the failing step (schema, interpreter, AllocateTensors, tensors, Invoke).
- Tensor arena raised from 384 KB to 1 MB (PSRAM): ~250 KB are enough on a PC, the rest leaves
  room for the ESP-NN scratch buffers.
- CI: a step prints how the core's precompiled TFLite Micro was built (defines, ESP-NN).
- Version 0.9: sound recognition on the board.
  - Model: YAMNet (Apache 2.0) without its audio front-end, int8 for TFLite Micro (the one
    bundled with Arduino-ESP32 3.3.10, with ESP-NN). The last layer (1024 -> 521) runs in C with
    per-class int8 weights. Built by the CI (`tools/yamnet/build_model.py`, int8 calibration on
    ESC-50, agreement report in the build log and in `model.json`) and published with every
    release as `blackbox-model.bin` + `model.json`.
  - Channel equalisation before quantisation (`tools/yamnet/cle.py`, exact in float): in the
    last layers a few channels reach 20-40 while the median stays below 0.5, so plain int8 lost
    almost everything (same group as the float model on ESC-50 in 15% of the windows; 87% with
    the equalisation). Int16 activations (16x8) would reach ~97% but without ESP-NN: kept as an
    option once the inference time on the board is known.
  - The model lives in the `ffat` partition (0x610000, unused until now; the partition scheme is
    unchanged), with a 4096-byte header (`BBSM`, version, offsets, quantisation, MD5). Read in
    place with `esp_partition_mmap`, checked by MD5 at boot ("suoni: ..." boot step); the
    tensor arena (384 KB) is in PSRAM.
  - Download on the board: settings > "Rete e aggiornamenti" downloads it automatically once the
    firmware is up to date (or "Scarica i suoni"), with a progress bar; the web installer writes
    it too.
  - Front-end on the board as YAMNet: 16 kHz, 25 ms Hann window, 10 ms hop, 512-point FFT, 64
    mel bands 125-7500 Hz, log(x + 0.001), 96 frames (0.96 s). Checked against TensorFlow.
  - Two stages: the level detector stays on (adaptive floor; an event starts 8 dB above it and
    at least 42 dB); the last 2 s of audio sit in a ring buffer in PSRAM (never written
    anywhere). During an event the classifier analyses the first window after 0.5 s, then one
    every 2 s; the CPU goes to 240 MHz only while it computes.
  - The 521 AudioSet classes are grouped into 35 Italian labels plus "ignored" (silence, noise,
    ambient), `tools/yamnet/groups.py` -> `ScatolaNera/sound_tables.h`.
  - Log: `/suoni/YYYY-MM-DD.csv` (`ora,gruppo,etichetta,confidenza,durata_s,db_picco`, one row per
    group heard in an event, score >= 0.30); `/suoni/senza-data.csv` without a valid time. The
    day's counts are rebuilt from the file at boot and reset at midnight.
  - Unlocked screen: "Suoni di oggi" (top 6 groups with counts, last sound with time and
    confidence, inference time); a tap switches to the details and back.
- Version 0.8: new direction (sound recognition next, see ROADMAP), Wi-Fi only in the settings.
- BOOT held 2 s opens the settings (network and updates, time and date, auto-lock, clock
  brightness); leaving network mode goes back to them. A tap on the unlocked screen no longer
  opens a menu (it is kept for the sounds screen).
- Up to 5 saved networks (NVS `n0..n4` / `p0..p4`, the single v0.7 network is migrated): a short
  scan picks the strongest visible saved network, then the others in order (hidden networks);
  no password asked again. "Salvate" lists them: tap to connect, "X" to forget. A network that
  connects moves to the top; past 5 the least recent is dropped.
- Wi-Fi off (`WIFI_OFF`) outside network mode and the daily NTP sync: no more scans and no Wi-Fi
  ring. The automatic NTP uses the saved networks and turns the radio off afterwards (at most
  90 s). Technical log column `reti_wifi` is now 0 = radio off, -1 = radio on.
- Locked clock without rings: only time (no seconds), date and battery, redrawn once a minute.
- Rings only while unlocked: outer = dB, inner = battery.
- Daily file columns: `ora,db_medio,db_picco,batt_pct,in_carica,min_schermo,min_radio,minuti`;
  a file written by v0.7 gets the new header line before the new rows.

## 0.7 — Days and power saving

- Power saving (every gain still to be measured overnight):
  - the LC76G GPS (-G board, unused) is held in reset through TCA9554 P7, as in AmuletOS;
  - ES7210 channels 3-4 are powered down (only 2 microphones); at boot the level is compared
    before and after, and if it collapses the channels are switched back on;
  - Wi-Fi scan every 10 minutes (at the start of each daily-file row) instead of every minute;
    the per-minute log repeats the last count.
- Version 0.7 (first part, "days").
- One file per day on the microSD: `/giorni/YYYY-MM-DD.csv`, one row every 10 minutes of real
  local time (`ora,db_medio,db_picco,reti_wifi,batt_pct,in_carica,min_schermo,minuti`). The
  per-minute technical log `/scatola_nera.csv` stays.
- Automatic NTP once a day on the saved network: short background connection (at most 40 s),
  retried after 3 hours on failure, skipped below 20% battery without USB; the last sync is saved
  in NVS (`ntp_last`).
- Manual time and date from the touch screen (menu > "Ora e data"), also written to the RTC.
- The CST9217 touch controller sleeps outside the unlocked state and network mode (woken by its
  reset line). The saving is still to be measured.
- Responsive screen: the rings were drawn with 360 `fillArc` calls, each scanning a whole quadrant
  with floating point (seconds at 80 MHz, with buttons and touch stuck meanwhile). The ring
  geometry is now computed once at boot (pixel -> ring/segment table in PSRAM) and a redraw only
  writes ~60k pixels into the framebuffer.
- CPU at 240 MHz while unlocked (as in network mode), 80 MHz in the clock and screen-off states.

## 0.6 — Power states, buttons and real time

- Screen states: screen off (records only), clock (locked: time, date and battery at low
  brightness, redrawn once a minute with a small pixel shift, touch ignored), unlocked (details,
  tap for the menu, back to the clock after 30 s without touches), off.
- Buttons: PWR short = screen off <-> clock, PWR long = power off, BOOT short = unlock / lock
  (back in the menu and in network mode), BOOT held 2 s = network mode.
- Menu (unlocked): network and updates, auto-lock (15 / 30 / 60 s / never, default 30 s), clock
  brightness; saved in NVS.
- Real time: RTC PCF85063 (UTC, ported from AmuletOS) read at boot, Europe/Rome time zone with
  DST; NTP in network mode writes the RTC. SNTP stops when leaving network mode.
- Automatic power-off below 10% battery without USB (two readings in a row).
- Battery colours: blue while charging, green gradient 100-40%, yellow 40-20%, red below 20%.
- CSV column `schermo`: 0 off, 1 clock, 2 unlocked / network mode.

## 0.5 — Wi-Fi setup on the device

- Network mode is now entirely on the touch screen: status screen, list of visible networks
  (5 per page, hidden network via "Altra rete...") and an on-screen keyboard for the password.
  The phone hotspot, the captive page and the manual `.bin` upload are gone.
- On-screen keyboard and CST9217 touch reading ported from AmuletOS.
- Touch checked in the boot checklist.
- `ROADMAP.md`: plan towards the "pocket watch + black box" idea.

## 0.4 — network mode and OTA

- Network mode (hold BOOT for 2 s): hotspot `ScatolaNera-XXXX` with a random password shown on the
  screen, captive page to choose the home Wi-Fi (saved in NVS), check and install updates, or upload a
  `.bin` by hand. Exits with PWR, with BOOT held again, or after 10 minutes with nobody connected.
- OTA updates from the GitHub releases of this repository (HTTPS with pinned root CAs, size and MD5
  check, rollback-ready: the new firmware is confirmed only at the end of the boot checklist).
- CI: firmware built on every push; on `main` a release (`blackbox.bin`, `blackbox-app.bin`,
  `version.json`) and the web installer on GitHub Pages.
- Version `0.4.<build>` on the splash screen, the main screen, the network page and the CSV
  (`# avvio v...`).
- BOOT short press now acts on release (a long press is network mode).
- Minutes spent in network mode are logged with `reti_wifi = -1`.

## 0.3

- First version: sound level, Wi-Fi count and battery rings, microSD log (see CLAUDE.md).

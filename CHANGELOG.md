# Changelog

## Next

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

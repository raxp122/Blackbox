# Changelog

## Next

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

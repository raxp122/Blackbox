// rtc.h - RTC PCF85063 (I2C 0x51): tiene l'ora in UTC anche a scheda spenta.
// Portato da AmuletOS (main/board.c: board_rtc_get / board_rtc_write).
#pragma once
#include <time.h>

#define TZ_ROME "CET-1CEST,M3.5.0,M10.5.0/3"   // ora locale: Europe/Rome con ora legale

enum RtcStatus { RTC_OK, RTC_NO_CHIP, RTC_STOPPED, RTC_UNSET };

RtcStatus rtcGet(struct tm *utc);
bool rtcWrite(const struct tm *utc);
bool clockValid();                    // l'ora di sistema e' vera (da RTC o NTP)
RtcStatus rtcToSystem();              // all'avvio: RTC -> ora di sistema
bool rtcFromSystem();                 // dopo l'NTP: ora di sistema -> RTC

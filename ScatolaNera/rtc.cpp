// rtc.cpp - vedi rtc.h
#include "rtc.h"
#include <Arduino.h>
#include <Wire.h>
#include <sys/time.h>

#define RTC_ADDR 0x51

static uint8_t bcd2bin(uint8_t v) { return (v >> 4) * 10 + (v & 0x0F); }
static uint8_t bin2bcd(uint8_t v) { return ((v / 10) << 4) | (v % 10); }

RtcStatus rtcGet(struct tm *t) {
  uint8_t r[7];
  Wire.beginTransmission(RTC_ADDR);
  Wire.write(0x04);
  if (Wire.endTransmission(false) != 0) return RTC_NO_CHIP;
  if (Wire.requestFrom(RTC_ADDR, 7) != 7) return RTC_NO_CHIP;
  for (int i = 0; i < 7; i++) r[i] = Wire.read();
  if (r[0] & 0x80) return RTC_STOPPED;   // oscillatore fermato: ora non affidabile
  memset(t, 0, sizeof(*t));
  t->tm_sec = bcd2bin(r[0] & 0x7F);
  t->tm_min = bcd2bin(r[1] & 0x7F);
  t->tm_hour = bcd2bin(r[2] & 0x3F);
  t->tm_mday = bcd2bin(r[3] & 0x3F);
  t->tm_mon = bcd2bin(r[5] & 0x1F) - 1;
  t->tm_year = bcd2bin(r[6]) + 100;
  return t->tm_year >= 125 ? RTC_OK : RTC_UNSET;
}

bool rtcWrite(const struct tm *t) {
  for (int tries = 0; tries < 3; tries++) {
    Wire.beginTransmission(RTC_ADDR);
    Wire.write(0x04);
    Wire.write(bin2bcd(t->tm_sec));          // scrivere i secondi azzera anche il bit OS
    Wire.write(bin2bcd(t->tm_min));
    Wire.write(bin2bcd(t->tm_hour));
    Wire.write(bin2bcd(t->tm_mday));
    Wire.write((uint8_t)t->tm_wday);
    Wire.write(bin2bcd(t->tm_mon + 1));
    Wire.write(bin2bcd((t->tm_year - 100) % 100));
    if (Wire.endTransmission() != 0) continue;
    struct tm r;
    if (rtcGet(&r) == RTC_OK && r.tm_mday == t->tm_mday && r.tm_year == t->tm_year) return true;
  }
  return false;
}

bool clockValid() { return time(nullptr) > 1735689600; }   // dopo l'1/1/2025

RtcStatus rtcToSystem() {
  setenv("TZ", TZ_ROME, 1);
  tzset();
  struct tm t;
  RtcStatus st = rtcGet(&t);
  if (st != RTC_OK) return st;
  // la struct tm e' in UTC: mktime la leggerebbe come ora locale, quindi si passa per UTC0
  setenv("TZ", "UTC0", 1);
  tzset();
  time_t secs = mktime(&t);
  setenv("TZ", TZ_ROME, 1);
  tzset();
  struct timeval tv = {secs, 0};
  settimeofday(&tv, nullptr);
  return RTC_OK;
}

bool rtcFromSystem() {
  if (!clockValid()) return false;
  time_t now = time(nullptr);
  struct tm t;
  gmtime_r(&now, &t);
  return rtcWrite(&t);
}

// touch.cpp - vedi touch.h
#include "touch.h"
#include <Wire.h>
#include "pin_config.h"

#define TOUCH_ADDR   0x5A
#define TAP_MAX_MOVE 24     // px: oltre e' un gesto
#define SWIPE_MIN    60     // px
#define RELEASE_POLLS 2     // letture senza dito prima di considerarlo sollevato

static bool down = false;
static int sx, sy, lx, ly, releaseCnt;

// lettura grezza (protocollo come in AmuletOS): 15 byte da 0xD000, poi conferma 0xD000AB
static bool readRaw(int *x, int *y) {
  uint8_t b[15] = {0};
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(0xD0);
  Wire.write(0x00);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(TOUCH_ADDR, 15) != 15) return false;
  for (int i = 0; i < 15; i++) b[i] = Wire.read();
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(0xD0);
  Wire.write(0x00);
  Wire.write(0xAB);
  Wire.endTransmission();
  if (b[6] != 0xAB) return false;
  int n = b[5] & 0x7F;
  if (n == 0 || n > 2 || (b[0] & 0x0F) != 0x06) return false;
  int rx = (b[1] << 4) | (b[3] >> 4);
  int ry = (b[2] << 4) | (b[3] & 0x0F);
  if (rx > LCD_WIDTH - 1) rx = LCD_WIDTH - 1;
  if (ry > LCD_HEIGHT - 1) ry = LCD_HEIGHT - 1;
  // il pannello e' montato ruotato: assi specchiati (come nel BSP Waveshare e in AmuletOS)
  *x = LCD_WIDTH - 1 - rx;
  *y = LCD_HEIGHT - 1 - ry;
  return true;
}

bool touchBegin() {
  down = false;
  releaseCnt = 0;
  pinMode(TP_RESET, OUTPUT);
  digitalWrite(TP_RESET, LOW);
  delay(10);
  digitalWrite(TP_RESET, HIGH);
  delay(50);
  Wire.beginTransmission(TOUCH_ADDR);
  return Wire.endTransmission() == 0;
}

static bool cmd(uint8_t a, uint8_t b) {
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(a);
  Wire.write(b);
  return Wire.endTransmission() == 0;
}

static uint8_t readMode(int n) {
  uint8_t r[4] = {0};
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(0x00);
  Wire.write(0x02);
  if (Wire.endTransmission(false) != 0) return 0;
  if (Wire.requestFrom(TOUCH_ADDR, n) != n) return 0;
  for (int i = 0; i < n; i++) r[i] = Wire.read();
  return r[1];
}

// Sequenza di TouchDrvCST92xx::sleep() (SensorLib): modalita' comandi (0xD11E), modalita'
// "debug info" (0xD101), poi sleep (0xD105). Si risveglia solo con il reset (touchBegin()).
bool touchSleep() {
  bool ok = false;
  for (int i = 0; i < 3 && !ok; i++) {
    cmd(0xD1, 0x1E);
    cmd(0xD1, 0x1E);
    ok = readMode(4) == 0x1E;
    if (!ok) delay(20);
  }
  if (!ok) return false;
  if (!cmd(0xD1, 0x01)) return false;
  readMode(2);
  delay(10);
  down = false;
  return cmd(0xD1, 0x05);
}

bool touchDown() { return down; }
bool touchPos(int *x, int *y, int *px, int *py) {
  if (!down) return false;
  *x = lx; *y = ly; *px = sx; *py = sy;
  return true;
}

TouchEvent touchPoll() {
  TouchEvent e = {TE_NONE, 0, 0};
  int x, y;
  if (readRaw(&x, &y)) {
    releaseCnt = 0;
    if (!down) { down = true; sx = x; sy = y; }
    lx = x;
    ly = y;
    return e;
  }
  if (!down || ++releaseCnt < RELEASE_POLLS) return e;
  down = false;
  int dx = lx - sx, dy = ly - sy;
  e.x = sx;
  e.y = sy;
  if (abs(dx) <= TAP_MAX_MOVE && abs(dy) <= TAP_MAX_MOVE) e.type = TE_TAP;
  else if (abs(dx) >= abs(dy) && abs(dx) >= SWIPE_MIN) e.type = dx < 0 ? TE_SWIPE_LEFT : TE_SWIPE_RIGHT;
  else if (abs(dy) >= SWIPE_MIN) e.type = dy < 0 ? TE_SWIPE_UP : TE_SWIPE_DOWN;
  return e;
}

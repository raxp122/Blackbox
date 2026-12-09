// settime.cpp - vedi settime.h
#include "settime.h"
#include <sys/time.h>
#include <time.h>
#include "ui.h"
#include "rtc.h"

enum { F_HOUR, F_MIN, F_DAY, F_MON, F_YEAR, F_N };
struct Box { int cx, cy, w, h; };

// campi: HH : MM sopra (testo 6x), GG / MM / AAAA sotto (testo 4x)
static const Box FB[F_N] = {{175, 165, 80, 62}, {291, 165, 80, 62},
                            {150, 245, 56, 46}, {222, 245, 56, 46}, {320, 245, 104, 46}};
static const Box B_MINUS = {163, 322, 96, 60}, B_PLUS = {303, 322, 96, 60};
static const Box B_CANCEL = {163, 394, 120, 48}, B_SAVE = {303, 394, 120, 48};

static int val[F_N];
static int sel = F_HOUR;

static bool hit(const Box &b, int x, int y) { return abs(x - b.cx) <= b.w / 2 + 4 && abs(y - b.cy) <= b.h / 2 + 4; }

static int daysIn(int mon, int year) {
  static const int D[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  return mon == 2 && leap ? 29 : D[mon - 1];
}

static int wrap(int v, int lo, int hi) {
  int n = hi - lo + 1;
  return lo + (((v - lo) % n) + n) % n;
}

static void change(int d) {
  switch (sel) {
    case F_HOUR: val[F_HOUR] = wrap(val[F_HOUR] + d, 0, 23); break;
    case F_MIN:  val[F_MIN] = wrap(val[F_MIN] + d, 0, 59); break;
    case F_DAY:  val[F_DAY] = wrap(val[F_DAY] + d, 1, daysIn(val[F_MON], val[F_YEAR])); break;
    case F_MON:  val[F_MON] = wrap(val[F_MON] + d, 1, 12); break;
    case F_YEAR: val[F_YEAR] = constrain(val[F_YEAR] + d, 2025, 2099); break;
  }
  int dim = daysIn(val[F_MON], val[F_YEAR]);
  if (val[F_DAY] > dim) val[F_DAY] = dim;
}

void stOpen() {
  sel = F_HOUR;
  if (clockValid()) {
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    val[F_HOUR] = t.tm_hour; val[F_MIN] = t.tm_min;
    val[F_DAY] = t.tm_mday; val[F_MON] = t.tm_mon + 1; val[F_YEAR] = t.tm_year + 1900;
  } else {
    val[F_HOUR] = 0; val[F_MIN] = 0; val[F_DAY] = 1; val[F_MON] = 1; val[F_YEAR] = 2026;
  }
}

static void field(int f, uint8_t size) {
  char t[8];
  snprintf(t, sizeof(t), f == F_YEAR ? "%04d" : "%02d", val[f]);
  const Box &b = FB[f];
  if (f == sel) gfx->fillRoundRect(b.cx - b.w / 2, b.cy - b.h / 2, b.w, b.h, 10, C_CARD_HI);
  textAt(b.cx, b.cy, t, size, f == sel ? C_AMBER : C_TEXT);
}

static void bigButton(const Box &b, const char *label) {
  gfx->fillRoundRect(b.cx - b.w / 2, b.cy - b.h / 2, b.w, b.h, b.h / 3, C_CARD);
  textAt(b.cx, b.cy, label, 4, C_TEXT);
}

void stDraw() {
  gfx->fillScreen(RGB565_BLACK);
  centerText("ORA E DATA", 70, 2, C_TEXT);
  centerText("tocca un campo, poi - / +", 100, 1, C_DIM);
  centerText("scorri su/giu': +/- 10", 114, 1, C_DIM);
  for (int f = 0; f < F_N; f++) field(f, f <= F_MIN ? 6 : 4);
  textAt(233, FB[F_HOUR].cy, ":", 6, C_TEXT);
  textAt(186, FB[F_DAY].cy, "/", 4, C_DIM);
  textAt(258, FB[F_DAY].cy, "/", 4, C_DIM);
  bigButton(B_MINUS, "-");
  bigButton(B_PLUS, "+");
  button(B_CANCEL.cx, B_CANCEL.cy, B_CANCEL.w, B_CANCEL.h, "Annulla", C_CARD, C_TEXT);
  button(B_SAVE.cx, B_SAVE.cy, B_SAVE.w, B_SAVE.h, "Salva", C_CARD_HI, C_AMBER);
  present();
}

static bool save() {
  struct tm t = {};
  t.tm_year = val[F_YEAR] - 1900;
  t.tm_mon = val[F_MON] - 1;
  t.tm_mday = val[F_DAY];
  t.tm_hour = val[F_HOUR];
  t.tm_min = val[F_MIN];
  t.tm_isdst = -1;                       // ora legale decisa dal fuso (TZ di Roma)
  time_t secs = mktime(&t);
  if (secs <= 0) return false;
  struct timeval tv = {secs, 0};
  settimeofday(&tv, nullptr);
  rtcFromSystem();
  return true;
}

SetTimeResult stTouch(const TouchEvent &e) {
  if (e.type == TE_SWIPE_UP) { change(10); return TS_BUSY; }
  if (e.type == TE_SWIPE_DOWN) { change(-10); return TS_BUSY; }
  if (e.type == TE_SWIPE_RIGHT) return TS_CANCEL;
  if (e.type != TE_TAP) return TS_BUSY;
  for (int f = 0; f < F_N; f++)
    if (hit(FB[f], e.x, e.y)) { sel = f; return TS_BUSY; }
  if (hit(B_MINUS, e.x, e.y)) change(-1);
  else if (hit(B_PLUS, e.x, e.y)) change(1);
  else if (hit(B_CANCEL, e.x, e.y)) return TS_CANCEL;
  else if (hit(B_SAVE, e.x, e.y)) return save() ? TS_SAVED : TS_BUSY;
  return TS_BUSY;
}

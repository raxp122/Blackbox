// keyboard.cpp - vedi keyboard.h
#include "keyboard.h"
#include "ui.h"
#include <ctype.h>

#define KW 40
#define KH 46
#define GAP 3
#define MAXKEYS 40
#define FLASH_MS 140

#define PAGES 3
static const char *pages[PAGES][3] = {
  {"qwertyuiop", "asdfghjkl", "zxcvbnm"},
  {"1234567890", "-_.@#&*!?/", "()$%+=,"},
  {"[]{}<>^~|\\", "\";:'`", ""},
};
static const char *pageNames[PAGES] = {"abc", "123", "#+="};

enum { K_CHAR, K_SHIFT, K_DEL, K_PAGE, K_SPACE, K_OK };
struct Key { int16_t x, y, w; char c; uint8_t kind; char label[4]; };
static Key keys[MAXKEYS];
static int nkeys, page, maxLen;
static bool shift, dirty;
static int flashKey = -1;
static uint32_t flashUntil;
static char title[40], text[72];

static void addKey(int x, int y, int w, const char *label, char c, uint8_t kind) {
  if (nkeys >= MAXKEYS) return;
  Key &k = keys[nkeys++];
  k.x = x; k.y = y; k.w = w; k.c = c; k.kind = kind;
  strlcpy(k.label, label, sizeof(k.label));
}

static void row(const char *chars, int y, bool withShift) {
  int n = strlen(chars), wide = 52;
  int total = n * (KW + GAP) - GAP + (withShift ? 2 * (wide + GAP) : 0);
  int x = SCR_C - total / 2;
  if (withShift) {
    if (page == 0) addKey(x, y, wide, shift ? "ABC" : "abc", 0, K_SHIFT);
    x += wide + GAP;
  }
  for (int i = 0; i < n; i++) {
    char s[2] = {chars[i], 0};
    if (shift && !page) s[0] = (char)toupper((unsigned char)s[0]);
    addKey(x, y, KW, s, chars[i], K_CHAR);
    x += KW + GAP;
  }
  if (withShift) addKey(x, y, wide, "<-", 0, K_DEL);
}

static void layout() {
  nkeys = 0;
  int y0 = 160;
  row(pages[page][0], y0, false);
  row(pages[page][1], y0 + KH + GAP, false);
  row(pages[page][2], y0 + 2 * (KH + GAP), true);
  int y = y0 + 3 * (KH + GAP);
  addKey(SCR_C - 168, y, 80, pageNames[(page + 1) % PAGES], 0, K_PAGE);
  addKey(SCR_C - 84, y, 168, "", ' ', K_SPACE);
  addKey(SCR_C + 88, y, 80, "OK", 0, K_OK);
  dirty = true;
}

void kbOpen(const char *t, const char *initial, int maxlen) {
  strlcpy(title, t, sizeof(title));
  strlcpy(text, initial ? initial : "", sizeof(text));
  maxLen = maxlen < (int)sizeof(text) - 1 ? maxlen : (int)sizeof(text) - 1;
  page = 0;
  shift = false;
  flashKey = -1;
  layout();
}

const char *kbText() { return text; }

bool kbNeedsRedraw() {
  if (flashKey >= 0 && (int32_t)(millis() - flashUntil) > 0) { flashKey = -1; dirty = true; }
  return dirty;
}

void kbDraw() {
  dirty = false;
  gfx->fillScreen(RGB565_BLACK);
  centerText(title, 56, 2, C_AMBER);
  // campo: resta visibile la fine di quello che si scrive
  char b[24];
  int len = strlen(text);
  if (len > 15) snprintf(b, sizeof(b), "..%s|", text + len - 13);
  else snprintf(b, sizeof(b), "%s|", text);
  centerText(b, 98, 3, C_TEXT);
  gfx->fillRect(SCR_C - 150, 140, 300, 2, RGB565(120, 86, 34));
  for (int i = 0; i < nkeys; i++) {
    const Key &k = keys[i];
    uint16_t bg = k.kind == K_OK ? C_AMBER : (i == flashKey ? C_CARD_HI : C_CARD);
    gfx->fillRoundRect(k.x, k.y, k.w, KH, 12, bg);
    uint8_t sz = k.kind == K_CHAR ? 3 : 2;
    textAt(k.x + k.w / 2, k.y + KH / 2, k.label, sz, k.kind == K_OK ? RGB565_BLACK : C_TEXT);
  }
}

static void del() {
  int len = strlen(text);
  if (len) text[len - 1] = 0;
  dirty = true;
}

static KbResult press(int i) {
  Key &k = keys[i];
  int len = strlen(text);
  switch (k.kind) {
    case K_CHAR:
    case K_SPACE:
      if (len < maxLen) {
        text[len] = shift && !page && k.kind == K_CHAR ? (char)toupper((unsigned char)k.c) : k.c;
        text[len + 1] = 0;
      }
      if (shift) { shift = false; layout(); return KB_BUSY; }
      break;
    case K_SHIFT: shift = !shift; layout(); return KB_BUSY;
    case K_DEL: del(); break;
    case K_PAGE: page = (page + 1) % PAGES; shift = false; layout(); return KB_BUSY;
    case K_OK: return KB_DONE;
  }
  flashKey = i;
  flashUntil = millis() + FLASH_MS;
  dirty = true;
  return KB_BUSY;
}

KbResult kbTouch(const TouchEvent &e) {
  if (e.type == TE_TAP) {
    for (int i = 0; i < nkeys; i++) {
      const Key &k = keys[i];
      if (e.x >= k.x - GAP && e.x <= k.x + k.w + GAP && e.y >= k.y - GAP && e.y <= k.y + KH + GAP) return press(i);
    }
  } else if (e.type == TE_SWIPE_LEFT) {
    del();
  } else if (e.type == TE_SWIPE_RIGHT) {
    return KB_CANCEL;
  }
  return KB_BUSY;
}

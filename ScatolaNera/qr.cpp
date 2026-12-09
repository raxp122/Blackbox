// qr.cpp - vedi qr.h
#include "qr.h"
#include "ui.h"
#include "qrcode.h"

static int qcx, qcy, qmax;
static bool qok;

static void qrPaint(esp_qrcode_handle_t q) {
  int n = esp_qrcode_get_size(q);
  int scale = qmax / (n + 4);                       // 2 moduli bianchi di margine per lato
  if (scale < 1) { qok = false; return; }
  int side = (n + 4) * scale, x0 = qcx - side / 2, y0 = qcy - side / 2;
  gfx->fillRoundRect(x0 - 8, y0 - 8, side + 16, side + 16, 16, RGB565_WHITE);
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++)
      if (esp_qrcode_get_module(q, x, y)) gfx->fillRect(x0 + (x + 2) * scale, y0 + (y + 2) * scale, scale, scale, RGB565_BLACK);
  qok = true;
}

bool qrDraw(const char *text, int cx, int cy, int maxPx) {
  qcx = cx; qcy = cy; qmax = maxPx; qok = false;
  esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
  cfg.display_func = qrPaint;
  cfg.max_qrcode_version = 15;
  cfg.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
  return esp_qrcode_generate(&cfg, text) == ESP_OK && qok;
}

// ---------------- testo lungo in piu' codici ----------------
#define QR_PART 250                  // caratteri codificati per codice: oltre non si legge bene
#define QR_MAXP 6
static String qText, qTitle, qUrl;
static int qStart[QR_MAXP + 1], qParts, qCur;
static unsigned qId;

static bool plainCh(unsigned char c) { return isalnum(c) || strchr("-._~:/,;=()*@", c); }
static int encLen(unsigned char c) { return c == ' ' || c == '\n' || plainCh(c) ? 1 : 3; }

void qrPagesOpen(const char *title, const String &text, const char *url) {
  qTitle = title;
  qText = text;
  qUrl = url;
  qId = 2166136261u;
  for (size_t i = 0; i < qText.length(); i++) qId = (qId ^ (unsigned char)qText[i]) * 16777619u;
  int len = qText.length(), i = 0;
  qParts = 0;
  qStart[0] = 0;
  while (i < len && qParts < QR_MAXP) {
    int e = 0, j = i, lastNl = -1;
    for (; j < len; j++) {
      unsigned char c = qText[j];
      if ((c & 0xC0) != 0x80 && e + 4 > QR_PART) break;
      e += encLen(c);
      if (c == '\n') lastNl = j + 1;
    }
    if (j < len && lastNl > i + QR_PART / 3) j = lastNl;
    if (qParts == QR_MAXP - 1) j = len;            // l'ultimo prende il resto
    qStart[++qParts] = j;
    i = j;
  }
  if (!qParts) { qParts = 1; qStart[1] = 0; }
  qCur = 0;
}

void qrPagesDraw() {
  String t = qUrl + "#";
  char h[20];
  if (qParts > 1) { snprintf(h, sizeof(h), "%d~%d~%04x~", qCur + 1, qParts, qId & 0xFFFF); t += h; }
  for (int i = qStart[qCur]; i < qStart[qCur + 1]; i++) {
    unsigned char c = qText[i];
    if (c == ' ') t += '+';
    else if (c == '\n') t += '!';
    else if (plainCh(c)) t += (char)c;
    else { snprintf(h, sizeof(h), "%%%02X", c); t += h; }
  }
  gfx->fillScreen(RGB565_BLACK);
  centerText(qTitle.c_str(), 44, 2, C_TEXT);
  if (!qrDraw(t.c_str(), SCR_C, SCR_C + 4, 300)) centerText("testo troppo lungo", 220, 2, C_RED);
  char l[40];
  if (qParts > 1) snprintf(l, sizeof(l), "%d / %d - tocca: %s", qCur + 1, qParts, qCur + 1 < qParts ? "il prossimo" : "chiudi");
  else snprintf(l, sizeof(l), "tocca per chiudere");
  centerText(l, 412, 1, C_DIM);
  present();
}

bool qrPagesTap() {
  if (qCur + 1 >= qParts) return false;
  qCur++;
  return true;
}

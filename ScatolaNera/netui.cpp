// netui.cpp - vedi netui.h
#include "netui.h"
#include "keyboard.h"
#include "net.h"
#include "ui.h"

#define MAX_AP 24
#define ROWS 5                       // reti per pagina
#define ROW_Y0 92
#define ROW_H 46
#define ROW_STEP 52
#define ROW_W 340
#define BTN_Y 378                    // centro della fila di pulsanti in basso nella lista

enum Screen { S_HOME, S_LIST, S_KB_PASS, S_KB_SSID };
static Screen scr = S_HOME;
static bool dirty = true;
static uint32_t lastDraw;
static NetAp aps[MAX_AP];
static int nAps = -1;                // -1 = scansione in corso
static int listPage = 0;
static char chosen[33];

extern const char *fwVersionStr();   // dallo sketch

// ---------------- pulsanti (rettangoli toccabili) ----------------
struct Btn { int cx, cy, w, h; };
static bool hit(const Btn &b, const TouchEvent &e) {
  return e.x >= b.cx - b.w / 2 && e.x <= b.cx + b.w / 2 && e.y >= b.cy - b.h / 2 && e.y <= b.cy + b.h / 2;
}
static const Btn B_CHOOSE = {SCR_C, 244, 300, 54};
static const Btn B_OTA    = {SCR_C, 308, 300, 54};
static const Btn B_EXIT   = {SCR_C, 372, 180, 50};
static const Btn B_BACK   = {SCR_C - 110, BTN_Y, 104, 46};
static const Btn B_RESCAN = {SCR_C, BTN_Y, 104, 46};
static const Btn B_MORE   = {SCR_C + 110, BTN_Y, 104, 46};

static int listCount() { return nAps < 0 ? 0 : nAps + 1; }   // + "Altra rete..."
static int listPages() { return (listCount() + ROWS - 1) / ROWS; }

static void openList() {
  scr = S_LIST;
  listPage = 0;
  nAps = -1;
  netScanStart();
  dirty = true;
}

static void openPassword(const char *ssid) {
  strlcpy(chosen, ssid, sizeof(chosen));
  char t[48];
  snprintf(t, sizeof(t), "password %s", chosen);
  kbOpen(t, netSavedPass(chosen), 63);
  scr = S_KB_PASS;
  dirty = true;
}

void netUiEnter() {
  scr = S_HOME;
  dirty = true;
  if (!netHasSaved()) openList();    // prima volta: subito la lista delle reti
}

bool netUiNeedsRedraw() {
  if (scr == S_KB_PASS || scr == S_KB_SSID) return kbNeedsRedraw();
  if (scr == S_LIST && nAps < 0) {
    int n = netScanResults(aps, MAX_AP);
    if (n >= 0) { nAps = n; dirty = true; }
  }
  return dirty || millis() - lastDraw > 1000;
}

// ---------------- disegno ----------------
static void drawHome() {
  char line[48];
  gfx->drawCircle(SCR_C, SCR_C, 226, C_VIOLET);
  centerText("RETE E AGGIORNAMENTI", 64, 2, C_TEXT);

  NetSta ns = netSta();
  if (!netHasSaved()) {
    centerText("nessuna rete salvata", 112, 2, C_DIM);
  } else {
    char ssid[22];
    strlcpy(ssid, netStaSsid(), sizeof(ssid));
    centerText(ssid, 104, 3, C_VIOLET);
    switch (ns) {
      case LINK_CONNECTED:  snprintf(line, sizeof(line), "collegata  %s", netStaIp().c_str()); break;
      case LINK_CONNECTING: snprintf(line, sizeof(line), "mi collego..."); break;
      case LINK_FAILED:     snprintf(line, sizeof(line), "collegamento non riuscito"); break;
      default:              line[0] = 0; break;
    }
    centerText(line, 140, 2, ns == LINK_CONNECTED ? C_GREEN : ns == LINK_FAILED ? C_RED : C_DIM);
  }

  OtaState os = otaState();
  uint16_t c = C_DIM;
  uint8_t sz = 2;
  switch (os) {
    case OTA_CHECKING:    snprintf(line, sizeof(line), "controllo su GitHub..."); break;
    case OTA_UP_TO_DATE:  snprintf(line, sizeof(line), "firmware aggiornato"); c = C_GREEN; break;
    case OTA_AVAILABLE:   snprintf(line, sizeof(line), "nuova versione %s", otaLatest()); c = C_AMBER; break;
    case OTA_DOWNLOADING: snprintf(line, sizeof(line), "installo... %d%%", otaProgress()); c = C_AMBER; break;
    case OTA_DONE:        snprintf(line, sizeof(line), "installato: riavvio"); c = C_GREEN; break;
    case OTA_ERROR:       snprintf(line, sizeof(line), "%s", otaError()); c = C_RED; sz = 1; break;
    default:              line[0] = 0; break;
  }
  if (line[0]) centerText(line, sz == 2 ? 184 : 190, sz, c);

  if (os == OTA_DOWNLOADING || os == OTA_DONE) {
    int w = 300 * otaProgress() / 100;
    gfx->drawRoundRect(SCR_C - 150, 236, 300, 16, 8, C_AMBER);
    if (w > 8) gfx->fillRoundRect(SCR_C - 150, 236, w, 16, 8, C_AMBER);
    centerText("non spegnere", 280, 2, C_DIM);
  } else {
    button(B_CHOOSE.cx, B_CHOOSE.cy, B_CHOOSE.w, B_CHOOSE.h, "Scegli la rete", C_CARD, C_TEXT);
    if (os == OTA_AVAILABLE) {
      button(B_OTA.cx, B_OTA.cy, B_OTA.w, B_OTA.h, "Installa", C_AMBER, RGB565_BLACK);
    } else {
      bool can = ns == LINK_CONNECTED && os != OTA_CHECKING;
      button(B_OTA.cx, B_OTA.cy, B_OTA.w, B_OTA.h, "Controlla", C_CARD, can ? C_TEXT : C_FAINT);
    }
    button(B_EXIT.cx, B_EXIT.cy, B_EXIT.w, B_EXIT.h, "Esci", C_CARD, C_TEXT);
  }
  snprintf(line, sizeof(line), "in uso v%s", fwVersionStr());
  centerText(line, 420, 1, C_FAINT);
}

static void drawList() {
  centerText("SCEGLI LA RETE", 52, 2, C_TEXT);
  if (nAps < 0) {
    centerText("cerco le reti...", 220, 2, C_DIM);
  } else {
    int first = listPage * ROWS;
    for (int r = 0; r < ROWS && first + r < listCount(); r++) {
      int i = first + r, y = ROW_Y0 + r * ROW_STEP, x = SCR_C - ROW_W / 2;
      gfx->fillRoundRect(x, y, ROW_W, ROW_H, 12, C_CARD);
      gfx->setTextSize(2);
      if (i == nAps) {
        gfx->setTextColor(C_AMBER);
        gfx->setCursor(x + 16, y + ROW_H / 2 - 7);
        gfx->print("Altra rete...");
        continue;
      }
      char name[19];
      strlcpy(name, aps[i].ssid, sizeof(name));
      gfx->setTextColor(!strcmp(aps[i].ssid, netStaSsid()) ? C_VIOLET : C_TEXT);
      gfx->setCursor(x + 16, y + ROW_H / 2 - 7);
      gfx->print(name);
      // segnale: 4 barre; lucchetto = "*"
      int bars = aps[i].rssi > -55 ? 4 : aps[i].rssi > -65 ? 3 : aps[i].rssi > -75 ? 2 : 1;
      for (int b = 0; b < 4; b++) {
        int h = 6 + b * 5;
        gfx->fillRect(x + ROW_W - 52 + b * 9, y + ROW_H / 2 + 11 - h, 6, h, b < bars ? C_GREEN : C_FAINT);
      }
      if (!aps[i].open) textAt(x + ROW_W - 68, y + ROW_H / 2, "*", 2, C_DIM);
    }
    if (nAps == 0) centerText("nessuna rete trovata", 160, 2, C_DIM);
  }
  button(B_BACK.cx, B_BACK.cy, B_BACK.w, B_BACK.h, "Indietro", C_CARD, C_TEXT);
  button(B_RESCAN.cx, B_RESCAN.cy, B_RESCAN.w, B_RESCAN.h, "Cerca", C_CARD, nAps < 0 ? C_FAINT : C_TEXT);
  if (listPages() > 1) {
    char t[12];
    snprintf(t, sizeof(t), "%d/%d >", listPage + 1, listPages());
    button(B_MORE.cx, B_MORE.cy, B_MORE.w, B_MORE.h, t, C_CARD, C_TEXT);
  }
}

void netUiDraw() {
  dirty = false;
  lastDraw = millis();
  if (scr == S_KB_PASS || scr == S_KB_SSID) { kbDraw(); present(); return; }
  gfx->fillScreen(RGB565_BLACK);
  if (scr == S_HOME) drawHome(); else drawList();
  present();
}

// ---------------- input ----------------
void netUiTouch(const TouchEvent &e) {
  if (e.type == TE_NONE) return;
  netActivity();
  dirty = true;
  if (scr == S_KB_PASS || scr == S_KB_SSID) {
    KbResult r = kbTouch(e);
    if (r == KB_CANCEL) { scr = nAps >= 0 ? S_LIST : S_HOME; return; }
    if (r != KB_DONE) return;
    if (scr == S_KB_SSID) {
      if (kbText()[0]) openPassword(kbText());
      else scr = S_LIST;
    } else {
      netSetWifi(chosen, kbText());
      scr = S_HOME;
    }
    return;
  }
  if (scr == S_HOME) {
    OtaState os = otaState();
    if (e.type != TE_TAP || os == OTA_DOWNLOADING || os == OTA_DONE) return;
    if (hit(B_CHOOSE, e)) openList();
    else if (hit(B_OTA, e)) {
      if (os == OTA_AVAILABLE) otaInstall();
      else if (netSta() == LINK_CONNECTED && os != OTA_CHECKING) otaCheck();
    } else if (hit(B_EXIT, e)) netStop();
    return;
  }
  // lista
  if (e.type == TE_SWIPE_UP && listPage + 1 < listPages()) { listPage++; return; }
  if (e.type == TE_SWIPE_DOWN && listPage > 0) { listPage--; return; }
  if (e.type == TE_SWIPE_RIGHT) { scr = S_HOME; return; }
  if (e.type != TE_TAP) return;
  if (hit(B_BACK, e)) { scr = S_HOME; return; }
  if (hit(B_RESCAN, e)) { if (nAps >= 0) openList(); return; }
  if (listPages() > 1 && hit(B_MORE, e)) { listPage = (listPage + 1) % listPages(); return; }
  if (nAps < 0) return;
  for (int r = 0; r < ROWS; r++) {
    int i = listPage * ROWS + r, y = ROW_Y0 + r * ROW_STEP;
    if (i >= listCount()) break;
    if (e.y < y || e.y > y + ROW_H || abs(e.x - SCR_C) > ROW_W / 2) continue;
    if (i == nAps) {                 // rete nascosta: prima il nome, poi la password
      kbOpen("nome della rete", "", 32);
      scr = S_KB_SSID;
    } else if (aps[i].open) {
      netSetWifi(aps[i].ssid, "");
      scr = S_HOME;
    } else {
      openPassword(aps[i].ssid);
    }
    return;
  }
}

void netUiBoot() {
  netActivity();
  dirty = true;
  switch (scr) {
    case S_HOME: if (otaState() == OTA_AVAILABLE) otaInstall(); break;
    case S_LIST: scr = S_HOME; break;
    default:     scr = nAps >= 0 ? S_LIST : S_HOME; break;   // annulla la tastiera
  }
}

// netui.cpp - vedi netui.h
#include "netui.h"
#include "keyboard.h"
#include "net.h"
#include "ui.h"
#include "sound.h"
#include "qr.h"
#include "web.h"

#define MAX_AP 24
#define ROWS 5                       // reti per pagina
#define ROW_Y0 92
#define ROW_H 46
#define ROW_STEP 52
#define ROW_W 340
#define BTN_Y 378                    // centro della fila di pulsanti in basso nella lista

enum Screen { S_HOME, S_LIST, S_SAVED, S_KB_PASS, S_KB_SSID, S_QR };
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
static const Btn B_CHOOSE = {SCR_C - 78, 244, 150, 54};
static const Btn B_SAVEDB = {SCR_C + 78, 244, 150, 54};
#define FORGET_W 56                  // "X" a destra delle righe delle reti salvate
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
  if (scr == S_QR) return dirty;     // il QR non cambia: niente ridisegni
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
    if (netStaSsid()[0]) strlcpy(ssid, netStaSsid(), sizeof(ssid));
    else snprintf(ssid, sizeof(ssid), "%d reti salvate", netSavedCount());
    centerText(ssid, 104, netStaSsid()[0] ? 3 : 2, C_VIOLET);
    switch (ns) {
      case LINK_CONNECTED:  snprintf(line, sizeof(line), "collegata  %s", netStaIp().c_str()); break;
      case LINK_CONNECTING: snprintf(line, sizeof(line), netStaSsid()[0] ? "mi collego..." : "cerco le reti salvate..."); break;
      case LINK_FAILED:     snprintf(line, sizeof(line), "collegamento non riuscito"); break;
      default:              line[0] = 0; break;
    }
    centerText(line, 136, 2, ns == LINK_CONNECTED ? C_GREEN : ns == LINK_FAILED ? C_RED : C_DIM);
    if (ns == LINK_CONNECTED && webRunning()) {
      snprintf(line, sizeof(line), "log: http://%s  (tocca: QR)", netStaIp().c_str());
      centerText(line, 158, 1, C_VIOLET);
    }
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
  if (line[0]) centerText(line, sz == 2 ? 176 : 182, sz, c);

  // modello dei suoni
  ModelDl md = modelDlState();
  uint16_t mc = C_DIM;
  if (md == MDL_DOWNLOADING) { snprintf(line, sizeof(line), "suoni: scarico il modello %d%%", modelDlProgress()); mc = C_AMBER; }
  else if (md == MDL_ERROR) { snprintf(line, sizeof(line), "suoni: %s", modelDlError()); mc = C_RED; }
  else { snprintf(line, sizeof(line), "suoni: %s", soundModelText()); mc = soundModelState() == MODEL_OK ? C_GREEN : C_AMBER; }
  centerText(line, 204, 1, mc);

  bool otaDl = os == OTA_DOWNLOADING || os == OTA_DONE;
  if (otaDl || md == MDL_DOWNLOADING) {
    int w = 300 * (otaDl ? otaProgress() : modelDlProgress()) / 100;
    gfx->drawRoundRect(SCR_C - 150, 236, 300, 16, 8, C_AMBER);
    if (w > 8) gfx->fillRoundRect(SCR_C - 150, 236, w, 16, 8, C_AMBER);
    centerText("non spegnere", 280, 2, C_DIM);
  } else {
    button(B_CHOOSE.cx, B_CHOOSE.cy, B_CHOOSE.w, B_CHOOSE.h, "Cerca reti", C_CARD, C_TEXT);
    snprintf(line, sizeof(line), "Salvate %d", netSavedCount());
    button(B_SAVEDB.cx, B_SAVEDB.cy, B_SAVEDB.w, B_SAVEDB.h, line, C_CARD, netSavedCount() ? C_TEXT : C_FAINT);
    if (os == OTA_AVAILABLE) {
      button(B_OTA.cx, B_OTA.cy, B_OTA.w, B_OTA.h, "Installa", C_AMBER, RGB565_BLACK);
    } else if (os == OTA_UP_TO_DATE && soundModelState() != MODEL_OK && ns == LINK_CONNECTED) {
      button(B_OTA.cx, B_OTA.cy, B_OTA.w, B_OTA.h, "Scarica i suoni", C_AMBER, RGB565_BLACK);
    } else {
      bool can = ns == LINK_CONNECTED && os != OTA_CHECKING;
      button(B_OTA.cx, B_OTA.cy, B_OTA.w, B_OTA.h, "Controlla", C_CARD, can ? C_TEXT : C_FAINT);
    }
    button(B_EXIT.cx, B_EXIT.cy, B_EXIT.w, B_EXIT.h, "Esci", C_CARD, C_TEXT);
  }
  snprintf(line, sizeof(line), "in uso v%s", fwVersionStr());
  centerText(line, 420, 1, C_FAINT);
}

// indirizzo della pagina della scheda come QR (stessa rete Wi-Fi del telefono)
static void drawQr() {
  char url[40];
  snprintf(url, sizeof(url), "http://%s/", netStaIp().c_str());
  centerText("PAGINA DELLA SCHEDA", 44, 2, C_TEXT);
  qrDraw(url, SCR_C, SCR_C, 250);
  centerText(url, 384, 2, C_VIOLET);
  centerText("telefono sulla stessa rete - tocca: indietro", 412, 1, C_DIM);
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
      gfx->setTextColor(netIsSaved(aps[i].ssid) ? C_VIOLET : C_TEXT);   // salvata: niente password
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

// reti salvate: tocca per collegarti, "X" per dimenticarla
static void drawSaved() {
  centerText("RETI SALVATE", 52, 2, C_TEXT);
  int n = netSavedCount();
  if (!n) centerText("nessuna rete salvata", 200, 2, C_DIM);
  for (int i = 0; i < n && i < ROWS; i++) {
    int y = ROW_Y0 + i * ROW_STEP, x = SCR_C - ROW_W / 2;
    gfx->fillRoundRect(x, y, ROW_W, ROW_H, 12, C_CARD);
    char name[19];
    strlcpy(name, netSavedSsid(i), sizeof(name));
    gfx->setTextSize(2);
    gfx->setTextColor(!strcmp(netSavedSsid(i), netStaSsid()) && netSta() == LINK_CONNECTED ? C_GREEN : C_TEXT);
    gfx->setCursor(x + 16, y + ROW_H / 2 - 7);
    gfx->print(name);
    gfx->fillRoundRect(x + ROW_W - FORGET_W, y, FORGET_W, ROW_H, 12, C_CARD_HI);
    textAt(x + ROW_W - FORGET_W / 2, y + ROW_H / 2, "X", 2, C_RED);
  }
  centerText("tocca per collegarti, X per dimenticare", 352, 1, C_DIM);
  button(B_RESCAN.cx, B_RESCAN.cy, B_RESCAN.w, B_RESCAN.h, "Indietro", C_CARD, C_TEXT);
}

void netUiDraw() {
  dirty = false;
  lastDraw = millis();
  if (scr == S_KB_PASS || scr == S_KB_SSID) { kbDraw(); present(); return; }
  gfx->fillScreen(RGB565_BLACK);
  if (scr == S_HOME) drawHome(); else if (scr == S_SAVED) drawSaved(); else if (scr == S_QR) drawQr(); else drawList();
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
  if (scr == S_QR) { if (e.type == TE_TAP || e.type == TE_SWIPE_RIGHT) scr = S_HOME; return; }
  if (scr == S_HOME) {
    OtaState os = otaState();
    if (e.type != TE_TAP || os == OTA_DOWNLOADING || os == OTA_DONE || modelDlState() == MDL_DOWNLOADING) return;
    if (netSta() == LINK_CONNECTED && webRunning() && e.y >= 122 && e.y <= 172) scr = S_QR;
    else if (hit(B_CHOOSE, e)) openList();
    else if (hit(B_SAVEDB, e)) { if (netSavedCount()) scr = S_SAVED; }
    else if (hit(B_OTA, e)) {
      if (os == OTA_AVAILABLE) otaInstall();
      else if (os == OTA_UP_TO_DATE && soundModelState() != MODEL_OK && netSta() == LINK_CONNECTED) modelInstall();
      else if (netSta() == LINK_CONNECTED && os != OTA_CHECKING) otaCheck();
    } else if (hit(B_EXIT, e)) netStop();
    return;
  }
  if (scr == S_SAVED) {
    if (e.type == TE_SWIPE_RIGHT) { scr = S_HOME; return; }
    if (e.type != TE_TAP) return;
    if (hit(B_RESCAN, e)) { scr = S_HOME; return; }
    for (int i = 0; i < netSavedCount() && i < ROWS; i++) {
      int y = ROW_Y0 + i * ROW_STEP, x = SCR_C - ROW_W / 2;
      if (e.y < y || e.y > y + ROW_H || e.x < x || e.x > x + ROW_W) continue;
      if (e.x >= x + ROW_W - FORGET_W) { netForget(i); if (!netSavedCount()) scr = S_HOME; }
      else { netConnectSaved(i); scr = S_HOME; }
      return;
    }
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
    } else if (netIsSaved(aps[i].ssid)) {   // gia' salvata: niente password
      netSetWifi(aps[i].ssid, netSavedPass(aps[i].ssid));
      scr = S_HOME;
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
    case S_LIST:
    case S_SAVED:
    case S_QR:    scr = S_HOME; break;
    default:     scr = nAps >= 0 ? S_LIST : S_HOME; break;   // annulla la tastiera
  }
}

// net.cpp - vedi net.h
// La rete di casa si sceglie sullo schermo (lista + tastiera, netui.cpp). Ogni push su main pubblica una release (.github/workflows/build.yml) con:
//   version.json        {"version":"0.4.N","size":...,"md5":"..."}
//   blackbox-app.bin    l'applicazione, scritta nello slot OTA libero
// Il download e' verificato con l'MD5 di version.json; la rete salvata (NVS) e il log
// sulla microSD non vengono toccati.
#include "net.h"
#include <WiFi.h>
#include <Preferences.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Update.h>
#include <time.h>
#include "esp_sntp.h"
#include "rtc.h"
#include "ca_roots.h"
#include "sound.h"
#include <MD5Builder.h>
#include "diag.h"
#include "web.h"

#define URL_VERSION "https://github.com/" OTA_REPO "/releases/latest/download/version.json"
#define URL_APP     "https://github.com/" OTA_REPO "/releases/latest/download/blackbox-app.bin"
#define URL_MJSON   "https://github.com/" OTA_REPO "/releases/latest/download/model.json"
#define URL_MODEL   "https://github.com/" OTA_REPO "/releases/latest/download/blackbox-model.bin"
#define STA_TRY_MS     15000           // tempo per ogni rete salvata
#define LINK_SCAN_MS   8000            // scansione per scegliere tra le reti salvate
#define MAX_SAVED      5

static const char *fwVer = "";
static void (*onRestart)() = nullptr;

static bool active = false;
static Preferences prefs;
static String sSsid[MAX_SAVED], sPass[MAX_SAVED];   // 0 = usata per ultima
static int nSaved = 0;
static int curIdx = -1;                  // rete che si sta provando o in uso
static volatile NetSta sta = LINK_NONE;
static uint32_t staStart = 0, lastActivity = 0;
static bool checkedThisLink = false;

static volatile OtaState ota = OTA_IDLE;
static volatile ModelDl mdl = MDL_IDLE;
static volatile int mdlPct = 0;
static char mdlErr[48];
static bool modelTried = false;
static volatile int otaPct = 0;
static volatile bool busy = false;
static char latest[24], errMsg[64], latestMd5[33];
static int latestSize = 0;
static bool scanning = false;
static volatile bool ntpSynced = false;
static volatile bool syncGot = false;      // NTP arrivato durante la sincronizzazione automatica
static bool syncing = false, syncSntp = false;
static uint32_t syncStart = 0;
#define SYNC_TIMEOUT_MS 90000          // tutto compreso: scansione, reti salvate, NTP
#define SYNC_NTP_MS     20000          // attesa dell'ora a collegamento fatto
static uint32_t syncLinked = 0;

// ---------------- utilita' ----------------
int versionCompare(const char *a, const char *b) {
  // confronta "0.4.12" con "0.4.0-dev" parte per parte; il suffisso e' ignorato
  for (int i = 0; i < 4; i++) {
    long x = 0, y = 0;
    while (*a >= '0' && *a <= '9') x = x * 10 + (*a++ - '0');
    while (*b >= '0' && *b <= '9') y = y * 10 + (*b++ - '0');
    if (x != y) return x > y ? 1 : -1;
    if (*a == '.') a++; else a = "";
    if (*b == '.') b++; else b = "";
  }
  return 0;
}

// legge "chiave":"valore" o "chiave":numero da un JSON piccolo e fidato
static bool jsonField(const String &body, const char *key, char *out, size_t outLen) {
  String k = String("\"") + key + "\"";
  int p = body.indexOf(k);
  if (p < 0) return false;
  p = body.indexOf(':', p + k.length());
  if (p < 0) return false;
  p++;
  while (p < (int)body.length() && (body[p] == ' ' || body[p] == '"')) p++;
  size_t n = 0;
  while (p < (int)body.length() && body[p] != '"' && body[p] != ',' && body[p] != '}' && n + 1 < outLen)
    out[n++] = body[p++];
  out[n] = 0;
  return n > 0;
}

static void fail(const char *msg) {
  strlcpy(errMsg, msg, sizeof(errMsg));
  ota = OTA_ERROR;
  dlog("[ota] %s\n", msg);
}

NetSta netSta() { return sta; }
const char *netStaSsid() { return curIdx >= 0 ? sSsid[curIdx].c_str() : ""; }
String netStaIp() { return WiFi.localIP().toString(); }
bool netActive() { return active; }
bool netHasSaved() { return nSaved > 0; }
int netSavedCount() { return nSaved; }
const char *netSavedSsid(int i) { return i >= 0 && i < nSaved ? sSsid[i].c_str() : ""; }
OtaState otaState() { return ota; }
int otaProgress() { return otaPct; }
const char *otaLatest() { return latest; }
const char *otaError() { return errMsg; }
bool otaBusy() { return busy; }

// ---------------- OTA ----------------
// TLS controlla le date dei certificati: serve l'ora giusta (NTP)
static bool waitClock() {
  for (int i = 0; i < 100; i++) {
    if (time(nullptr) > 1700000000) return true;
    delay(100);
  }
  return false;
}

static bool fetchLatest() {
  NetworkClientSecure client;
  client.setCACert(CA_ROOTS);
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setTimeout(15000);
  if (!http.begin(client, URL_VERSION)) { fail("URL non valido"); return false; }
  int code = http.GET();
  if (code != 200) {
    if (code == 404) fail("nessuna release su GitHub");
    else if (code < 0) fail("GitHub non raggiungibile");
    else { snprintf(errMsg, sizeof(errMsg), "GitHub: HTTP %d", code); ota = OTA_ERROR; }
    http.end();
    return false;
  }
  String body = http.getString();
  http.end();
  char size[16] = "";
  latestMd5[0] = 0;
  if (!jsonField(body, "version", latest, sizeof(latest))) { fail("version.json non valido"); return false; }
  jsonField(body, "md5", latestMd5, sizeof(latestMd5));
  jsonField(body, "size", size, sizeof(size));
  latestSize = atoi(size);
  return true;
}

static void doCheck() {
  ota = OTA_CHECKING;
  if (sta != LINK_CONNECTED) { fail("non collegato a internet"); return; }
  if (!waitClock()) { fail("ora non sincronizzata (NTP)"); return; }
  if (!fetchLatest()) {          // il primo tentativo subito dopo il collegamento puo' fallire
    delay(3000);
    ota = OTA_CHECKING;
    if (!fetchLatest()) return;
  }
  ota = versionCompare(latest, fwVer) > 0 ? OTA_AVAILABLE : OTA_UP_TO_DATE;
  dlog("[ota] in uso %s, ultima %s\n", fwVer, latest);
}

static void restartSoon() {
  if (onRestart) onRestart();
  delay(1500);
  ESP.restart();
}

static void doInstall() {
  if (sta != LINK_CONNECTED) { fail("non collegato a internet"); return; }
  ota = OTA_DOWNLOADING;
  otaPct = 0;
  NetworkClientSecure client;
  client.setCACert(CA_ROOTS);
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setTimeout(20000);
  int code = -1;
  for (int attempt = 0; attempt < 3 && code != 200; attempt++) {
    if (attempt) { http.end(); delay(2000); }
    if (http.begin(client, URL_APP)) code = http.GET();
  }
  if (code != 200) { http.end(); snprintf(errMsg, sizeof(errMsg), "download: HTTP %d", code); ota = OTA_ERROR; return; }
  int len = http.getSize();
  if (len <= 0 || (latestSize > 0 && len != latestSize)) { http.end(); fail("dimensione inattesa"); return; }
  if (!Update.begin(len)) { http.end(); fail(Update.errorString()); return; }
  if (strlen(latestMd5) == 32) Update.setMD5(latestMd5);
  Update.onProgress([](size_t done, size_t total) { if (total) otaPct = done * 100 / total; });
  size_t written = Update.writeStream(*http.getStreamPtr());
  http.end();
  if (written != (size_t)len) { Update.abort(); fail("download interrotto"); return; }
  if (!Update.end()) { fail(Update.errorString()); return; }   // controlla anche l'MD5
  otaPct = 100;
  ota = OTA_DONE;
  dlog("[ota] installata %s: riavvio\n", latest);
  delay(1000);
  restartSoon();
}

// ---------------- modello dei suoni ----------------
// model.json {"version":N,"size":...,"md5":"..."} e blackbox-model.bin dalla stessa release.
// Si scrive nella partizione "ffat": prima si cancella l'intestazione (modello non valido),
// poi i dati a blocchi da 64 KB, e l'intestazione per ultima, solo se l'MD5 torna.
static void mfail(const char *msg) {
  strlcpy(mdlErr, msg, sizeof(mdlErr));
  mdl = MDL_ERROR;
  dlog("[modello] %s\n", msg);
}

static void doModel() {
  mdl = MDL_DOWNLOADING;
  mdlPct = 0;
  mdlErr[0] = 0;
  if (sta != LINK_CONNECTED) { mfail("non collegato a internet"); return; }
  if (!waitClock()) { mfail("ora non sincronizzata (NTP)"); return; }
  NetworkClientSecure client;
  client.setCACert(CA_ROOTS);
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setTimeout(20000);
  if (!http.begin(client, URL_MJSON) || http.GET() != 200) { http.end(); mfail("model.json non trovato"); return; }
  String body = http.getString();
  http.end();
  char v[12] = "", sz[16] = "", md5hex[33] = "";
  jsonField(body, "version", v, sizeof(v));
  jsonField(body, "size", sz, sizeof(sz));
  jsonField(body, "md5", md5hex, sizeof(md5hex));
  size_t len = atoi(sz);
  if (atoi(v) != MODEL_VER) { snprintf(mdlErr, sizeof(mdlErr), "la release ha il modello v%s", v); mdl = MDL_ERROR; return; }
  const esp_partition_t *p = soundPartition();
  if (!p || len < 8192 || len > p->size || strlen(md5hex) != 32) { mfail("modello o partizione non validi"); return; }

  int code = -1;
  for (int attempt = 0; attempt < 3 && code != 200; attempt++) {
    if (attempt) { http.end(); delay(2000); }
    if (http.begin(client, URL_MODEL)) code = http.GET();
  }
  if (code != 200 || http.getSize() != (int)len) { http.end(); mfail("download del modello non riuscito"); return; }

  soundSuspend();                            // il classificatore non legge piu' la flash
  static uint8_t buf[4096], head[4096];
  esp_partition_erase_range(p, 0, 4096);     // da qui il modello vecchio non vale piu'
  uint32_t erased = 4096;
  MD5Builder md5;
  md5.begin();
  NetworkClient *st = http.getStreamPtr();
  size_t done = 0;
  bool ok = true;
  while (done < len && ok) {
    size_t want = len - done < sizeof(buf) ? len - done : sizeof(buf), got = 0;
    uint32_t t = millis();
    while (got < want && millis() - t < 20000) {
      int a = st->available();
      if (a > 0) {
        int r = st->read(buf + got, (size_t)a < want - got ? a : want - got);
        if (r > 0) { got += r; t = millis(); }
      } else if (!http.connected()) break;
      else delay(2);
    }
    if (got != want) { ok = false; break; }
    md5.add(buf, got);
    if (done == 0) memcpy(head, buf, sizeof(head));   // l'intestazione si scrive alla fine
    else {
      while (erased < done + got) {
        uint32_t chunk = 65536 - (erased % 65536);
        if (erased + chunk > p->size) chunk = p->size - erased;
        if (esp_partition_erase_range(p, erased, chunk) != ESP_OK) { ok = false; break; }
        erased += chunk;
      }
      if (ok && esp_partition_write(p, done, buf, got) != ESP_OK) ok = false;
    }
    done += got;
    mdlPct = done * 100 / len;
  }
  http.end();
  md5.calculate();
  if (!ok) { soundResume(); mfail("download interrotto"); return; }
  if (strcasecmp(md5.toString().c_str(), md5hex) != 0) { soundResume(); mfail("MD5 del modello sbagliato"); return; }
  esp_partition_write(p, 0, head, sizeof(head));
  if (!soundResume()) { mfail(soundModelText()); return; }
  mdl = MDL_DONE;
  dlog("[modello] installato\n");
}

enum Job { JOB_CHECK, JOB_INSTALL, JOB_MODEL };
static void otaTask(void *arg) {
  Job j = (Job)(intptr_t)arg;
  if (j == JOB_CHECK) doCheck();
  else if (j == JOB_MODEL) doModel();
  else doInstall();
  busy = false;
  vTaskDelete(nullptr);
}

static void runJob(Job j) {
  if (busy) return;
  busy = true;
  // core 1 come il loop: il core 0 resta all'audio
  if (xTaskCreatePinnedToCore(otaTask, "ota", 10240, (void *)(intptr_t)j, 2, nullptr, 1) != pdPASS) {
    busy = false;
    fail("memoria insufficiente");
  }
}

void otaCheck() { runJob(JOB_CHECK); }
void otaInstall() { if (ota == OTA_AVAILABLE) runJob(JOB_INSTALL); }
void modelInstall() { if (!busy && sta == LINK_CONNECTED) runJob(JOB_MODEL); }
ModelDl modelDlState() { return mdl; }
int modelDlProgress() { return mdlPct; }
const char *modelDlError() { return mdlErr; }

// ---------------- Wi-Fi ----------------
// Collegamento: una scansione breve, poi le reti salvate visibili dalla piu' forte, poi le
// altre salvate (potrebbero essere nascoste); STA_TRY_MS per ciascuna.
static int order[MAX_SAVED], nOrder = 0, tryPos = 0;
static int savedPut(const char *ssid, const char *pass);
static bool linkScan = false, scanWanted = false;

static void tryCandidate() {
  curIdx = order[tryPos];
  WiFi.disconnect(false);
  WiFi.begin(sSsid[curIdx].c_str(), sPass[curIdx].c_str());
  staStart = millis();
  dlog("[rete] provo %s\n", sSsid[curIdx].c_str());
}

static void linkStart(int only) {          // only >= 0: solo quella rete, subito
  checkedThisLink = false;
  curIdx = -1;
  if (!nSaved) { sta = LINK_NONE; return; }
  sta = LINK_CONNECTING;
  staStart = millis();
  if (only >= 0) {
    order[0] = only;
    nOrder = 1;
    tryPos = 0;
    linkScan = false;
    tryCandidate();
    return;
  }
  WiFi.scanDelete();
  scanning = false;
  linkScan = WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING;
  if (!linkScan) {                         // senza scansione: tutte in ordine
    for (nOrder = 0; nOrder < nSaved; nOrder++) order[nOrder] = nOrder;
    tryPos = 0;
    tryCandidate();
  }
}

static void linkLoop() {
  if (sta == LINK_CONNECTED) {
    // il driver riprova da solo; se la rete non torna entro STA_TRY_MS: collegamento non riuscito
    if (WiFi.status() != WL_CONNECTED) { sta = LINK_CONNECTING; staStart = millis(); order[0] = curIdx; nOrder = 1; tryPos = 0; }
    return;
  }
  if (sta != LINK_CONNECTING) return;
  if (linkScan) {
    int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING && millis() - staStart < LINK_SCAN_MS) return;
    int best[MAX_SAVED];
    for (int i = 0; i < nSaved; i++) best[i] = -1000;
    for (int k = 0; k < n; k++) {
      String s = WiFi.SSID(k);
      for (int i = 0; i < nSaved; i++)
        if (s == sSsid[i] && WiFi.RSSI(k) > best[i]) best[i] = WiFi.RSSI(k);
    }
    WiFi.scanDelete();
    linkScan = false;
    nOrder = 0;
    for (int i = 0; i < nSaved; i++) order[nOrder++] = i;
    for (int i = 1; i < nOrder; i++)       // visibili prima, dalla piu' forte
      for (int j = i; j > 0 && best[order[j]] > best[order[j - 1]]; j--) { int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t; }
    tryPos = 0;
    tryCandidate();
    if (scanWanted) { scanWanted = false; scanning = WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING; }
    return;
  }
  if (WiFi.status() == WL_CONNECTED) {
    sta = LINK_CONNECTED;
    // la rete che funziona diventa la prima dell'elenco
    if (curIdx > 0) { String a = sSsid[curIdx], b = sPass[curIdx]; curIdx = savedPut(a.c_str(), b.c_str()); }
    dlog("[rete] collegata a %s, IP %s\n", sSsid[curIdx].c_str(), netStaIp().c_str());
    return;
  }
  if (millis() - staStart > STA_TRY_MS) {
    if (++tryPos < nOrder) tryCandidate();
    else { sta = LINK_FAILED; WiFi.disconnect(false); }
  }
}

// ---------------- Reti salvate (NVS: n0..n4 / p0..p4) ----------------
static void savedStore() {
  char k[4];
  for (int i = 0; i < MAX_SAVED; i++) {
    snprintf(k, sizeof(k), "n%d", i);
    if (i < nSaved) prefs.putString(k, sSsid[i]); else prefs.remove(k);
    snprintf(k, sizeof(k), "p%d", i);
    if (i < nSaved) prefs.putString(k, sPass[i]); else prefs.remove(k);
  }
}

static void savedLoad() {
  char k[4];
  nSaved = 0;
  for (int i = 0; i < MAX_SAVED; i++) {
    snprintf(k, sizeof(k), "n%d", i);
    String s = prefs.getString(k, "");
    if (!s.length()) break;
    sSsid[nSaved] = s;
    snprintf(k, sizeof(k), "p%d", i);
    sPass[nSaved] = prefs.getString(k, "");
    nSaved++;
  }
  // dalla v0.7: una sola rete in "ssid" / "pass"
  String old = prefs.getString("ssid", "");
  if (!nSaved && old.length()) {
    sSsid[0] = old;
    sPass[0] = prefs.getString("pass", "");
    nSaved = 1;
    savedStore();
    prefs.remove("ssid");
    prefs.remove("pass");
  }
}

static int savedFind(const char *ssid) {
  for (int i = 0; i < nSaved; i++) if (sSsid[i] == ssid) return i;
  return -1;
}

// porta (o aggiunge) la rete in cima all'elenco; oltre MAX_SAVED si perde la meno recente
static int savedPut(const char *ssid, const char *pass) {
  int i = savedFind(ssid);
  if (i < 0) i = nSaved < MAX_SAVED ? nSaved++ : MAX_SAVED - 1;
  for (; i > 0; i--) { sSsid[i] = sSsid[i - 1]; sPass[i] = sPass[i - 1]; }
  sSsid[0] = ssid;
  sPass[0] = pass;
  savedStore();
  return 0;
}

bool netIsSaved(const char *ssid) { return savedFind(ssid) >= 0; }
const char *netSavedPass(const char *ssid) { int i = savedFind(ssid); return i >= 0 ? sPass[i].c_str() : ""; }

void netForget(int i) {
  if (i < 0 || i >= nSaved) return;
  bool inUse = i == curIdx;
  for (; i + 1 < nSaved; i++) { sSsid[i] = sSsid[i + 1]; sPass[i] = sPass[i + 1]; }
  nSaved--;
  savedStore();
  if (inUse && active) { WiFi.disconnect(false); curIdx = -1; sta = LINK_NONE; }
}

static void connectNew(int idx) {
  if (ota != OTA_AVAILABLE) ota = OTA_IDLE;
  errMsg[0] = 0;
  linkStart(idx);
  lastActivity = millis();
}

void netSetWifi(const char *ssid, const char *pass) { connectNew(savedPut(ssid, pass)); }

void netConnectSaved(int i) {
  if (i < 0 || i >= nSaved) return;
  String s = sSsid[i], p = sPass[i];
  connectNew(savedPut(s.c_str(), p.c_str()));
}

// ---------------- Reti visibili (per la lista sullo schermo) ----------------
void netScanStart() {
  if (scanning) return;
  if (linkScan) { scanWanted = true; scanning = true; return; }   // dopo quella del collegamento
  WiFi.scanDelete();
  scanning = WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING;
}

bool netScanBusy() { return scanning; }

int netScanResults(NetAp *out, int max) {
  if (linkScan || scanWanted) return -1;
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return -1;
  scanning = false;
  if (n < 0) return 0;
  int k = 0;
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (!s.length() || s.length() > 32) continue;
    bool dup = false;
    for (int j = 0; j < k && !dup; j++) dup = s == out[j].ssid;
    if (dup) continue;               // stessa rete su piu' access point: la prima e' la piu' forte
    if (k >= max) break;
    strlcpy(out[k].ssid, s.c_str(), sizeof(out[k].ssid));
    out[k].rssi = WiFi.RSSI(i);
    out[k].open = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
    k++;
  }
  WiFi.scanDelete();
  // ordinate per segnale
  for (int i = 1; i < k; i++)
    for (int j = i; j > 0 && out[j].rssi > out[j - 1].rssi; j--) { NetAp t = out[j]; out[j] = out[j - 1]; out[j - 1] = t; }
  return k;
}

void netActivity() { lastActivity = millis(); }

bool netTakeNtpSync() {
  if (!ntpSynced) return false;
  ntpSynced = false;
  return true;
}

static void onNtp(struct timeval *) { ntpSynced = true; syncGot = true; }

// radio spenta del tutto: fuori dalle impostazioni il Wi-Fi non serve
static void radioOff() {
  webStop();
  WiFi.scanDelete();
  scanning = linkScan = scanWanted = false;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  sta = LINK_NONE;
  curIdx = -1;
}

// ---------------- NTP automatico ----------------
// Collegamento breve in background alle reti salvate, ora via NTP, poi radio spenta
// (al massimo SYNC_TIMEOUT_MS). Niente aggiornamenti, niente schermate.
bool netSyncStart() {
  if (active || syncing || !nSaved) return false;
  WiFi.mode(WIFI_STA);
  syncing = true;
  syncSntp = false;
  syncGot = false;
  syncLinked = 0;
  syncStart = millis();
  linkStart(-1);
  dlog("[ntp] sincronizzazione automatica\n");
  return true;
}

bool netSyncBusy() { return syncing; }

int netSyncLoop() {
  if (!syncing) return 0;
  linkLoop();
  if (sta == LINK_CONNECTED && !syncSntp) {
    // l'SNTP parte a collegamento fatto: la prima richiesta non va persa
    sntp_set_time_sync_notification_cb(onNtp);
    configTzTime(TZ_ROME, "pool.ntp.org", "time.google.com");
    syncSntp = true;
    syncLinked = millis();
  }
  bool got = syncGot;
  bool over = sta == LINK_FAILED || sta == LINK_NONE || millis() - syncStart > SYNC_TIMEOUT_MS ||
              (syncLinked && millis() - syncLinked > SYNC_NTP_MS);
  if (!got && !over) return 0;
  if (syncSntp) esp_sntp_stop();
  radioOff();
  syncing = false;
  dlog("[ntp] %s\n", got ? "ok" : "non riuscita");
  return got ? 1 : -1;
}

// ---------------- Ciclo di vita ----------------
void netBegin(const char *fwVersion, void (*beforeRestart)()) {
  fwVer = fwVersion;
  onRestart = beforeRestart;
  prefs.begin("scatola", false);
  savedLoad();
}

void netStart() {
  if (active) return;
  if (syncing) { if (syncSntp) esp_sntp_stop(); syncing = false; }   // le impostazioni fanno anche l'NTP
  WiFi.mode(WIFI_STA);
  sntp_set_time_sync_notification_cb(onNtp);
  configTzTime(TZ_ROME, "pool.ntp.org", "time.google.com");
  active = true;
  modelTried = false;
  if (mdl != MDL_DOWNLOADING) mdl = MDL_IDLE;
  lastActivity = millis();
  if (ota != OTA_AVAILABLE) ota = OTA_IDLE;
  errMsg[0] = 0;
  linkStart(-1);
  dlog("[rete] modalita' rete attiva\n");
}

void netStop() {
  if (!active || busy) return;
  esp_sntp_stop();               // niente richieste NTP fuori dalla modalita' rete
  radioOff();
  active = false;
  dlog("[rete] spenta\n");
}

void netLoop() {
  if (!active) return;
  linkLoop();
  // pagina della scheda (diagnostica, log, CSV) finche' e' collegata
  if (sta == LINK_CONNECTED && !webRunning()) webStart();
  else if (sta != LINK_CONNECTED && webRunning()) webStop();
  webLoop();
  // appena collegata, una verifica automatica degli aggiornamenti
  if (sta == LINK_CONNECTED && !checkedThisLink && !busy) {
    checkedThisLink = true;
    if (ota == OTA_IDLE || ota == OTA_ERROR) otaCheck();
  }
  // firmware aggiornato ma senza il modello dei suoni (o con uno vecchio): lo scarica, una volta
  if (sta == LINK_CONNECTED && !busy && !modelTried && ota == OTA_UP_TO_DATE && soundModelState() != MODEL_OK) {
    modelTried = true;
    runJob(JOB_MODEL);
  }
  if (busy) lastActivity = millis();
  if (millis() - lastActivity > NET_IDLE_MS) netStop();
}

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

#define URL_VERSION "https://github.com/" OTA_REPO "/releases/latest/download/version.json"
#define URL_APP     "https://github.com/" OTA_REPO "/releases/latest/download/blackbox-app.bin"
#define STA_TIMEOUT_MS 20000

static const char *fwVer = "";
static void (*onRestart)() = nullptr;

static bool active = false;
static Preferences prefs;
static String savedSsid, savedPass;
static volatile NetSta sta = LINK_NONE;
static uint32_t staStart = 0, lastActivity = 0;
static bool checkedThisLink = false;

static volatile OtaState ota = OTA_IDLE;
static volatile int otaPct = 0;
static volatile bool busy = false;
static char latest[24], errMsg[64], latestMd5[33];
static int latestSize = 0;
static bool scanning = false;
static volatile bool ntpSynced = false;
static volatile bool syncGot = false;      // NTP arrivato durante la sincronizzazione automatica
static bool syncing = false, syncSntp = false;
static uint32_t syncStart = 0;
#define SYNC_TIMEOUT_MS 40000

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
  Serial.printf("[ota] %s\n", msg);
}

NetSta netSta() { return sta; }
const char *netStaSsid() { return savedSsid.c_str(); }
String netStaIp() { return WiFi.localIP().toString(); }
bool netActive() { return active; }
bool netHasSaved() { return savedSsid.length() > 0; }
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
  Serial.printf("[ota] in uso %s, ultima %s\n", fwVer, latest);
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
  Serial.printf("[ota] installata %s: riavvio\n", latest);
  delay(1000);
  restartSoon();
}

enum Job { JOB_CHECK, JOB_INSTALL };
static void otaTask(void *arg) {
  Job j = (Job)(intptr_t)arg;
  if (j == JOB_CHECK) doCheck(); else doInstall();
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

// ---------------- Wi-Fi ----------------
static void connectSta() {
  if (!savedSsid.length()) { sta = LINK_NONE; return; }
  WiFi.begin(savedSsid.c_str(), savedPass.c_str());
  sta = LINK_CONNECTING;
  staStart = millis();
  checkedThisLink = false;
}

// ---------------- Reti visibili (per la lista sullo schermo) ----------------
void netScanStart() {
  if (scanning) return;
  WiFi.scanDelete();
  scanning = WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING;
}

bool netScanBusy() { return scanning; }

int netScanResults(NetAp *out, int max) {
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

const char *netSavedPass(const char *ssid) { return savedSsid == ssid ? savedPass.c_str() : ""; }

void netSetWifi(const char *ssid, const char *pass) {
  savedSsid = ssid;
  savedPass = pass;
  prefs.putString("ssid", savedSsid);
  prefs.putString("pass", savedPass);
  WiFi.disconnect(false);
  if (ota != OTA_AVAILABLE) ota = OTA_IDLE;
  errMsg[0] = 0;
  connectSta();
  lastActivity = millis();
}

void netActivity() { lastActivity = millis(); }

bool netTakeNtpSync() {
  if (!ntpSynced) return false;
  ntpSynced = false;
  return true;
}

static void onNtp(struct timeval *) { ntpSynced = true; syncGot = true; }

// ---------------- NTP automatico ----------------
// Una sincronizzazione breve in background: si collega alla rete salvata, chiede l'ora e si
// scollega (al massimo SYNC_TIMEOUT_MS). Niente aggiornamenti, niente schermate.
bool netSyncStart() {
  if (active || syncing || !savedSsid.length()) return false;
  WiFi.scanDelete();
  scanning = false;
  WiFi.mode(WIFI_STA);
  WiFi.begin(savedSsid.c_str(), savedPass.c_str());
  syncing = true;
  syncSntp = false;
  syncGot = false;
  syncStart = millis();
  Serial.println("[ntp] sincronizzazione automatica");
  return true;
}

bool netSyncBusy() { return syncing; }

int netSyncLoop() {
  if (!syncing) return 0;
  if (!syncSntp && WiFi.status() == WL_CONNECTED) {
    // l'SNTP parte a collegamento fatto: la prima richiesta non va persa
    sntp_set_time_sync_notification_cb(onNtp);
    configTzTime(TZ_ROME, "pool.ntp.org", "time.google.com");
    syncSntp = true;
  }
  bool got = syncGot;
  if (!got && millis() - syncStart < SYNC_TIMEOUT_MS) return 0;
  if (syncSntp) esp_sntp_stop();
  WiFi.disconnect(false);
  syncing = false;
  Serial.printf("[ntp] %s\n", got ? "ok" : "non riuscita");
  return got ? 1 : -1;
}

// ---------------- Ciclo di vita ----------------
void netBegin(const char *fwVersion, void (*beforeRestart)()) {
  fwVer = fwVersion;
  onRestart = beforeRestart;
  prefs.begin("scatola", false);
  savedSsid = prefs.getString("ssid", "");
  savedPass = prefs.getString("pass", "");
}

void netStart() {
  if (active) return;
  if (syncing) { if (syncSntp) esp_sntp_stop(); syncing = false; }   // la modalita' rete fa anche l'NTP
  WiFi.scanDelete();
  scanning = false;
  WiFi.mode(WIFI_STA);
  sntp_set_time_sync_notification_cb(onNtp);
  configTzTime(TZ_ROME, "pool.ntp.org", "time.google.com");
  active = true;
  lastActivity = millis();
  if (ota != OTA_AVAILABLE) ota = OTA_IDLE;
  errMsg[0] = 0;
  connectSta();
  Serial.println("[rete] modalita' rete attiva");
}

void netStop() {
  if (!active || busy) return;
  WiFi.scanDelete();
  scanning = false;
  WiFi.disconnect(false);
  esp_sntp_stop();               // niente richieste NTP fuori dalla modalita' rete
  sta = LINK_NONE;
  active = false;
  Serial.println("[rete] spenta");
}

void netLoop() {
  if (!active) return;
  wl_status_t st = WiFi.status();
  if (sta == LINK_CONNECTING) {
    if (st == WL_CONNECTED) {
      sta = LINK_CONNECTED;
      Serial.printf("[rete] collegata a %s, IP %s\n", savedSsid.c_str(), netStaIp().c_str());
    } else if (millis() - staStart > STA_TIMEOUT_MS) {
      sta = LINK_FAILED;
      WiFi.disconnect(false);    // smette di riprovare
    }
  } else if (sta == LINK_CONNECTED && st != WL_CONNECTED) {
    sta = LINK_CONNECTING;       // il driver riprova da solo
    staStart = millis();
  }
  // appena collegata, una verifica automatica degli aggiornamenti
  if (sta == LINK_CONNECTED && !checkedThisLink && !busy) {
    checkedThisLink = true;
    if (ota == OTA_IDLE || ota == OTA_ERROR) otaCheck();
  }

  if (busy) lastActivity = millis();
  if (millis() - lastActivity > NET_IDLE_MS) netStop();
}

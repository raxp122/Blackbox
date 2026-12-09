// net.cpp - vedi net.h
// Ogni push su main pubblica una release (.github/workflows/build.yml) con:
//   version.json        {"version":"0.4.N","size":...,"md5":"..."}
//   blackbox-app.bin    l'applicazione, scritta nello slot OTA libero
// Il download e' verificato con l'MD5 di version.json; la rete salvata (NVS) e il log
// sulla microSD non vengono toccati.
#include "net.h"
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Update.h>
#include <time.h>
#include "ca_roots.h"
#include "web_page.h"

#define URL_VERSION "https://github.com/" OTA_REPO "/releases/latest/download/version.json"
#define URL_APP     "https://github.com/" OTA_REPO "/releases/latest/download/blackbox-app.bin"
#define STA_TIMEOUT_MS 20000

static const char *fwVer = "";
static void (*onRestart)() = nullptr;

static bool active = false, routesSet = false;
static WebServer server(80);
static DNSServer dns;
static Preferences prefs;
static String savedSsid, savedPass;
static char apSsid[24], apPass[12];
static volatile NetSta sta = LINK_NONE;
static uint32_t staStart = 0, lastActivity = 0, restartAt = 0;
static bool checkedThisLink = false;

static volatile OtaState ota = OTA_IDLE;
static volatile int otaPct = 0;
static volatile bool busy = false;
static char latest[24], errMsg[64], latestMd5[33];
static int latestSize = 0;
static bool uploadOk = false;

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

static String jsonEsc(const String &s) {
  String o;
  o.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if ((uint8_t)c < 0x20) { char t[8]; snprintf(t, sizeof(t), "\\u%04x", c); o += t; }
    else o += c;
  }
  return o;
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

const char *netApSsid() { return apSsid; }
const char *netApPass() { return apPass; }
NetSta netSta() { return sta; }
const char *netStaSsid() { return savedSsid.c_str(); }
String netStaIp() { return WiFi.localIP().toString(); }
int netClients() { return active ? WiFi.softAPgetStationNum() : 0; }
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

// ---------------- Pagina web ----------------
// risponde solo a chi e' collegato all'hotspot (protetto dalla password mostrata a schermo),
// non a chi sta sulla rete di casa
static bool fromAp() {
  if (server.client().localIP() == WiFi.softAPIP()) return true;
  server.send(403, "text/plain", "solo dall'hotspot della Scatola Nera");
  return false;
}

static const char *staName(NetSta s) {
  switch (s) {
    case LINK_CONNECTING: return "connecting";
    case LINK_CONNECTED: return "connected";
    case LINK_FAILED: return "failed";
    default: return "none";
  }
}

static const char *otaName(OtaState s) {
  static const char *n[] = {"idle", "checking", "up_to_date", "available", "downloading", "done", "error"};
  return n[s];
}

static void handleStatus() {
  if (!fromAp()) return;
  String j = "{\"version\":\"" + String(fwVer) + "\",\"ap\":\"" + jsonEsc(apSsid) +
             "\",\"ssid\":\"" + jsonEsc(savedSsid) + "\",\"sta\":\"" + staName(sta) +
             "\",\"ip\":\"" + (sta == LINK_CONNECTED ? netStaIp() : String("")) +
             "\",\"rssi\":" + String(sta == LINK_CONNECTED ? WiFi.RSSI() : 0) +
             ",\"ota\":\"" + otaName(ota) + "\",\"latest\":\"" + jsonEsc(latest) +
             "\",\"progress\":" + String(otaPct) + ",\"error\":\"" + jsonEsc(errMsg) + "\"}";
  server.send(200, "application/json", j);
}

static void handleScan() {
  if (!fromAp()) return;
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) { server.send(200, "application/json", "{\"busy\":true}"); return; }
  if (n < 0) {                    // nessuna scansione pronta: la avvia
    WiFi.scanNetworks(true);
    server.send(200, "application/json", "{\"busy\":true}");
    return;
  }
  String j = "{\"busy\":false,\"nets\":[";
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i).length() == 0) continue;
    if (j[j.length() - 1] == '}') j += ',';
    j += "{\"ssid\":\"" + jsonEsc(WiFi.SSID(i)) + "\",\"rssi\":" + String(WiFi.RSSI(i)) +
         ",\"open\":" + (WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "true" : "false") + "}";
  }
  j += "]}";
  WiFi.scanDelete();
  server.send(200, "application/json", j);
}

static void handleWifi() {
  if (!fromAp()) return;
  savedSsid = server.arg("ssid");
  savedPass = server.arg("pass");
  savedSsid.trim();
  if (savedSsid.length() > 32 || savedPass.length() > 63) { server.send(400, "text/plain", "nome o password troppo lunghi"); return; }
  prefs.putString("ssid", savedSsid);
  prefs.putString("pass", savedPass);
  WiFi.disconnect(false);
  sta = LINK_NONE;
  ota = OTA_IDLE;
  connectSta();
  server.send(200, "application/json", "{\"ok\":true}");
}

static void handleCheck() {
  if (!fromAp()) return;
  otaCheck();
  server.send(200, "application/json", "{\"ok\":true}");
}

static void handleInstall() {
  if (!fromAp()) return;
  otaInstall();
  server.send(200, "application/json", "{\"ok\":true}");
}

// caricamento manuale di un .bin (senza internet): stessa scrittura nello slot OTA libero
static void handleUploadData() {
  HTTPUpload &up = server.upload();
  if (server.client().localIP() != WiFi.softAPIP()) return;
  if (up.status == UPLOAD_FILE_START) {
    uploadOk = false;
    busy = true;
    ota = OTA_DOWNLOADING;
    otaPct = 0;
    Update.onProgress(nullptr);
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) fail(Update.errorString());
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (Update.isRunning() && Update.write(up.buf, up.currentSize) != up.currentSize) { Update.abort(); fail(Update.errorString()); }
  } else if (up.status == UPLOAD_FILE_END) {
    if (Update.isRunning() && Update.end(true)) { uploadOk = true; ota = OTA_DONE; otaPct = 100; }
    else if (ota != OTA_ERROR) fail(Update.errorString());
    busy = false;
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
    fail("caricamento interrotto");
    busy = false;
  }
}

static void handleUploadDone() {
  if (!fromAp()) return;
  if (uploadOk) {
    server.send(200, "application/json", "{\"ok\":true}");
    restartAt = millis() + 1500;
  } else {
    server.send(500, "application/json", "{\"ok\":false,\"error\":\"" + jsonEsc(errMsg) + "\"}");
  }
}

static void handleRoot() {
  if (!fromAp()) return;
  server.send(200, "text/html; charset=utf-8", WEB_PAGE);
}

// pagina "captive": qualunque indirizzo porta alla pagina (telefoni e PC la aprono da soli)
static void handleNotFound() {
  server.sendHeader("Location", "http://" NET_AP_IP "/", true);
  server.send(302, "text/plain", "");
}

static void setRoutes() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/scan", HTTP_GET, handleScan);
  server.on("/api/wifi", HTTP_POST, handleWifi);
  server.on("/api/check", HTTP_POST, handleCheck);
  server.on("/api/install", HTTP_POST, handleInstall);
  server.on("/update", HTTP_POST, handleUploadDone, handleUploadData);
  server.onNotFound(handleNotFound);
  routesSet = true;
}

// ---------------- Ciclo di vita ----------------
void netBegin(const char *fwVersion, void (*beforeRestart)()) {
  fwVer = fwVersion;
  onRestart = beforeRestart;
  prefs.begin("scatola", false);
  savedSsid = prefs.getString("ssid", "");
  savedPass = prefs.getString("pass", "");
  uint64_t mac = ESP.getEfuseMac();
  snprintf(apSsid, sizeof(apSsid), "ScatolaNera-%02X%02X", (uint8_t)(mac >> 32), (uint8_t)(mac >> 40));
}

void netStart() {
  if (active) return;
  // password nuova a ogni accensione dell'hotspot, mostrata solo sullo schermo
  snprintf(apPass, sizeof(apPass), "%08lu", (unsigned long)(esp_random() % 100000000UL));
  WiFi.scanDelete();
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0));
  WiFi.softAP(apSsid, apPass);
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  dns.start(53, "*", WiFi.softAPIP());
  if (!routesSet) setRoutes();
  server.begin();
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  active = true;
  lastActivity = millis();
  if (ota != OTA_AVAILABLE) ota = OTA_IDLE;
  errMsg[0] = 0;
  connectSta();
  Serial.printf("[rete] hotspot %s attivo\n", apSsid);
}

void netStop() {
  if (!active || busy) return;
  server.stop();
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.disconnect(false);
  WiFi.mode(WIFI_STA);
  sta = LINK_NONE;
  active = false;
  Serial.println("[rete] spenta");
}

void netLoop() {
  if (!active) return;
  dns.processNextRequest();
  server.handleClient();

  if (restartAt && (int32_t)(millis() - restartAt) >= 0) restartSoon();

  wl_status_t st = WiFi.status();
  if (sta == LINK_CONNECTING) {
    if (st == WL_CONNECTED) {
      sta = LINK_CONNECTED;
      Serial.printf("[rete] collegata a %s, IP %s\n", savedSsid.c_str(), netStaIp().c_str());
    } else if (millis() - staStart > STA_TIMEOUT_MS) {
      sta = LINK_FAILED;
      WiFi.disconnect(false);    // smette di riprovare: l'hotspot resta acceso
    }
  } else if (sta == LINK_CONNECTED && st != WL_CONNECTED) {
    sta = LINK_CONNECTING;        // il driver riprova da solo
    staStart = millis();
  }
  // appena collegata, una verifica automatica degli aggiornamenti
  if (sta == LINK_CONNECTED && !checkedThisLink && !busy) {
    checkedThisLink = true;
    if (ota == OTA_IDLE || ota == OTA_ERROR) otaCheck();
  }

  if (WiFi.softAPgetStationNum() > 0 || busy) lastActivity = millis();
  if (millis() - lastActivity > NET_IDLE_MS) netStop();
}

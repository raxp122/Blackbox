/*
  Scatola Nera v0.4 — firmware per Waveshare ESP32-S3-Touch-AMOLED-1.75
  -------------------------------------------------------------------------
  - Microfono (ES7210) sempre attivo: livello in dB ogni ~32 ms, media al minuto
  - Scansione reti Wi-Fi una volta al minuto (solo conteggio, nessuna connessione)
  - Batteria letta dall'AXP2101 ogni minuto + stima dell'autonomia
  - Tre anelli da 120 spicchi (1 spicchio = 1 minuto, ultime 2 ore a "radar"):
      esterno = decibel, medio = reti Wi-Fi, interno = batteria
  - Tasto PWR: pressione breve = schermo acceso/spento
               pressione lunga (2 s) = spegnimento del dispositivo
  - Tasto BOOT: pressione breve = schermo acceso/spento
                tenuto 2 s = modalita' rete (hotspot + pagina per il Wi-Fi di casa e gli
                aggiornamenti dalle release GitHub). In modalita' rete: BOOT breve = installa
                l'aggiornamento trovato, PWR breve o BOOT tenuto = esci.
  - Se c'è una microSD: log al minuto in /scatola_nera.csv per la curva di scarica

  Versione: FW_SERIES qui sotto + numero di build della CI (build_info.h, scritto dalla CI,
  mai in git). Una build locale si chiama "0.4.0-dev".

  Build: Arduino-ESP32 core 3.3.10, scheda "ESP32S3 Dev Module",
         Flash 16MB, Partition "16M Flash (3MB APP/9.9MB FATFS)", PSRAM "OPI PSRAM",
         librerie di examples/arduino/libraries del repo Waveshare.
*/

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <FS.h>
#include <SD_MMC.h>
#include <ESP_I2S.h>
#include <esp_ota_ops.h>
#include "pin_config.h"          // pin della scheda (definisce anche XPOWERS_CHIP_AXP2101)
#include "XPowersLib.h"
#include "Arduino_GFX_Library.h"
#include "net.h"

// ---------------- Versione ----------------
#define FW_SERIES        "0.4"
#if __has_include("build_info.h")
#include "build_info.h"          // #define FW_BUILD "<numero build CI>"
#endif
#ifndef FW_BUILD
#define FW_BUILD         "0-dev"
#endif
#define FW_VERSION       FW_SERIES "." FW_BUILD

// ---------------- Impostazioni ----------------
#define CPU_MHZ          80      // 80 MHz basta e risparmia batteria
#define CPU_MHZ_NET      240     // solo in modalita' rete (TLS e download)
#define BRIGHTNESS       160     // 0-255
#define SAMPLE_RATE      16000
#define DB_OFFSET        110.0f  // dBFS -> dB "stimati": da tarare con un fonometro/app sul telefono
#define DB_MIN           30.0f   // scala colori dell'anello dB
#define DB_MAX           90.0f
#define WIFI_MAX         30      // reti per colore pieno
#define SEGMENTS         120     // spicchi = minuti mostrati
#define LOG_PATH         "/scatola_nera.csv"
#define BOOT_LONG_MS     2000    // BOOT tenuto = modalita' rete

#define ES7210_ADDR      0x40
#define BTN_BOOT         0

// ---------------- Hardware ----------------
Arduino_DataBus *bus = new Arduino_ESP32QSPI(LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
Arduino_CO5300 *panel = new Arduino_CO5300(bus, LCD_RESET, 0, LCD_WIDTH, LCD_HEIGHT, 6, 0, 0, 0);
Arduino_Canvas *canvas = new Arduino_Canvas(LCD_WIDTH, LCD_HEIGHT, panel);
Arduino_GFX *gfx = canvas;          // se il framebuffer non si alloca, si disegna diretto sul pannello
bool useCanvas = true;
static void present() { if (useCanvas) canvas->flush(); }
XPowersPMU pmu;
I2SClass i2s;

// Il controllo di Arduino sul firmware nuovo (rollback) lo facciamo noi a fine setup():
// se un aggiornamento non arriva fin li', al riavvio successivo torna la versione precedente.
extern "C" bool verifyRollbackLater() { return true; }

// ---------------- Stato ----------------
static float ringDb[SEGMENTS];
static int16_t ringWifi[SEGMENTS];
static int16_t ringBatt[SEGMENTS];

portMUX_TYPE audioMux = portMUX_INITIALIZER_UNLOCKED;
volatile double energySum = 0;   // somma dei valori quadratici medi del minuto
volatile uint32_t energyCount = 0;
volatile float dbPeakMinute = -200;
volatile float dbLive = 0;
volatile uint32_t audioBlocks = 0;

bool screenOn = true;
bool sdOk = false;
bool es7210Ok = false;
int lastWifiCount = -1;
bool wifiScanning = false;
bool netThisMinute = false;      // la radio e' servita alla modalita' rete: niente conteggio reti
uint32_t lastMinute = 0;
uint32_t lastDraw = 0;

int battPct = -1, battMv = 0;
bool charging = false, vbus = false;
int basePct = -1;                // riferimento per la stima autonomia
uint32_t baseMs = 0;
float estHours = -1;

// ---------------- ES7210 (microfoni) ----------------
static bool esWrite(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(ES7210_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

// Sequenza ricavata dal driver es7210 di Espressif (esp-bsp):
// I2S standard, 16 bit, 16 kHz, MCLK = 256 x Fs = 4,096 MHz, guadagno 30 dB
static bool es7210Init() {
  bool ok = true;
  ok &= esWrite(0x00, 0xFF);              // reset
  ok &= esWrite(0x00, 0x32);
  ok &= esWrite(0x09, 0x30);              // tempi di accensione
  ok &= esWrite(0x0A, 0x30);
  ok &= esWrite(0x23, 0x2A);              // filtri passa-alto ADC1-4
  ok &= esWrite(0x22, 0x0A);
  ok &= esWrite(0x21, 0x2A);
  ok &= esWrite(0x20, 0x0A);
  ok &= esWrite(0x11, 0x60);              // I2S, 16 bit
  ok &= esWrite(0x12, 0x00);              // niente TDM
  ok &= esWrite(0x40, 0xC3);              // alimentazione analogica / VMID
  ok &= esWrite(0x41, 0x70);              // bias microfoni 2,87 V
  ok &= esWrite(0x42, 0x70);
  for (uint8_t r = 0x43; r <= 0x46; r++) ok &= esWrite(r, 10 | 0x10);   // guadagno 30 dB
  for (uint8_t r = 0x47; r <= 0x4A; r++) ok &= esWrite(r, 0x08);        // accende MIC1-4
  ok &= esWrite(0x07, 0x20);              // OSR
  ok &= esWrite(0x02, 0xC1);              // adc_div=1, doubler, dll
  ok &= esWrite(0x04, 0x01);              // LRCK div
  ok &= esWrite(0x05, 0x00);
  ok &= esWrite(0x06, 0x04);              // spegne la DLL
  ok &= esWrite(0x4B, 0x0F);              // bias + ADC + PGA
  ok &= esWrite(0x4C, 0x0F);
  ok &= esWrite(0x00, 0x71);              // avvio
  ok &= esWrite(0x00, 0x41);
  return ok;
}

// Task audio sul core 0: legge di continuo, nessun campione perso
static void audioTask(void *) {
  static int16_t buf[1024];               // 512 frame stereo = 32 ms
  for (;;) {
    size_t n = i2s.readBytes((char *)buf, sizeof(buf));
    if (n < 4) { vTaskDelay(5); continue; }
    int frames = n / 4;
    double sl = 0, sr = 0;
    for (int i = 0; i < frames; i++) {
      double l = buf[2 * i], r = buf[2 * i + 1];
      sl += l * l;
      sr += r * r;
    }
    double ms = (sl > sr ? sl : sr) / frames;           // canale più forte
    float db = 10.0f * log10f((float)(ms / (32768.0 * 32768.0)) + 1e-12f) + DB_OFFSET;
    portENTER_CRITICAL(&audioMux);
    energySum += ms;
    energyCount++;
    if (db > dbPeakMinute) dbPeakMinute = db;
    dbLive = dbLive * 0.85f + db * 0.15f;
    audioBlocks++;
    portEXIT_CRITICAL(&audioMux);
  }
}

// ---------------- Batteria ----------------
static void readBattery() {
  battPct = pmu.getBatteryPercent();
  battMv = pmu.getBattVoltage();
  charging = pmu.isCharging();
  vbus = pmu.isVbusIn();
  if (charging || vbus || basePct < 0) {          // riparte la misura quando stacchi il cavo
    basePct = battPct;
    baseMs = millis();
    estHours = -1;
    return;
  }
  float hours = (millis() - baseMs) / 3600000.0f;
  int drop = basePct - battPct;
  if (drop >= 2 && hours >= 0.17f) {
    float perHour = drop / hours;
    estHours = battPct / perHour;                   // ore rimanenti
  }
}

// ---------------- Log su microSD ----------------
static void logMinute(uint32_t minute, float leq, float peak, int wifi) {
  if (!sdOk) return;
  File f = SD_MMC.open(LOG_PATH, FILE_APPEND);
  if (!f) { sdOk = false; return; }
  f.printf("%lu,%d,%d,%d,%d,%.1f,%.1f,%d,%d\n", (unsigned long)minute, battPct, battMv,
           charging ? 1 : 0, vbus ? 1 : 0, leq, peak, wifi, screenOn ? 1 : 0);
  f.close();
}

static void logNote(const char *note) {
  if (!sdOk) return;
  File f = SD_MMC.open(LOG_PATH, FILE_APPEND);
  if (f) { f.printf("# %s\n", note); f.close(); }
}

// chiamata dal modulo rete subito prima del riavvio dopo un aggiornamento
static void beforeUpdateRestart() {
  logNote("riavvio per aggiornamento");
  if (sdOk) SD_MMC.end();
  sdOk = false;
}

// ---------------- Disegno ----------------
static uint16_t mix565(uint8_t r, uint8_t g, uint8_t b, float t) {
  t = constrain(t, 0.0f, 1.0f);
  return RGB565((uint8_t)(r * t), (uint8_t)(g * t), (uint8_t)(b * t));
}

static void centerText(const char *s, int y, uint8_t size, uint16_t color) {
  int w = strlen(s) * 6 * size;
  gfx->setTextSize(size);
  gfx->setTextColor(color);
  gfx->setCursor(233 - w / 2, y);
  gfx->print(s);
}

static void drawRing(int rOut, int rIn, int kind, uint32_t curMinute) {
  const uint16_t empty = RGB565(22, 22, 28);
  for (int i = 0; i < SEGMENTS; i++) {
    float a0 = i * 3.0f - 90 + 0.4f, a1 = (i + 1) * 3.0f - 90 - 0.4f;
    uint16_t c = empty;
    if (kind == 0 && ringDb[i] > -100) {
      c = mix565(255, 181, 71, 0.12f + 0.88f * (ringDb[i] - DB_MIN) / (DB_MAX - DB_MIN));
    } else if (kind == 1 && ringWifi[i] >= 0) {
      c = mix565(157, 140, 255, 0.15f + 0.85f * ringWifi[i] / (float)WIFI_MAX);
    } else if (kind == 2 && ringBatt[i] >= 0) {
      int p = ringBatt[i];
      c = p > 50 ? RGB565(93, 211, 158) : p > 20 ? RGB565(242, 193, 78) : RGB565(255, 107, 89);
    }
    gfx->fillArc(233, 233, rOut, rIn, a0, a1, c);
  }
  // indicatore del minuto attuale
  int cur = curMinute % SEGMENTS;
  float a = cur * 3.0f - 90;
  gfx->fillArc(233, 233, rOut + 6, rOut + 2, a, a + 3.0f, RGB565(255, 255, 255));
}

static bool ringsDirty = true;     // gli anelli si ridisegnano solo quando cambia il minuto

// Schermata della modalita' rete: come collegarsi e stato degli aggiornamenti
static void drawNetScreen() {
  const uint16_t white = RGB565(232, 230, 225), dim = RGB565(154, 151, 143);
  const uint16_t violet = RGB565(157, 140, 255), amber = RGB565(255, 181, 71);
  const uint16_t green = RGB565(93, 211, 158), red = RGB565(255, 107, 89);
  gfx->fillScreen(RGB565_BLACK);
  gfx->drawCircle(233, 233, 226, violet);
  gfx->drawCircle(233, 233, 225, violet);

  char line[48];
  centerText("RETE E AGGIORNAMENTI", 64, 2, white);
  centerText("collega il telefono a", 104, 2, dim);
  centerText(netApSsid(), 130, 3, violet);
  centerText("password", 170, 2, dim);
  centerText(netApPass(), 194, 4, amber);
  centerText("poi apri http://" NET_AP_IP, 240, 2, dim);

  // rete di casa
  char ssid[20];
  strlcpy(ssid, netStaSsid(), sizeof(ssid));
  switch (netSta()) {
    case LINK_CONNECTED:  snprintf(line, sizeof(line), "casa: %s ok", ssid); break;
    case LINK_CONNECTING: snprintf(line, sizeof(line), "mi collego a %s...", ssid); break;
    case LINK_FAILED:     snprintf(line, sizeof(line), "%s: non riuscito", ssid); break;
    default:              snprintf(line, sizeof(line), "nessuna rete di casa salvata"); break;
  }
  NetSta ns = netSta();
  centerText(line, 276, 2, ns == LINK_CONNECTED ? green : ns == LINK_FAILED ? red : dim);

  // aggiornamenti
  uint16_t c = dim;
  uint8_t sz = 2;
  switch (otaState()) {
    case OTA_CHECKING:    snprintf(line, sizeof(line), "controllo su GitHub..."); break;
    case OTA_UP_TO_DATE:  snprintf(line, sizeof(line), "firmware aggiornato"); c = green; break;
    case OTA_AVAILABLE:   snprintf(line, sizeof(line), "nuova versione %s", otaLatest()); c = amber; break;
    case OTA_DOWNLOADING: snprintf(line, sizeof(line), "installo... %d%%", otaProgress()); c = amber; break;
    case OTA_DONE:        snprintf(line, sizeof(line), "installato: riavvio"); c = green; break;
    case OTA_ERROR:       snprintf(line, sizeof(line), "%s", otaError()); c = red; sz = 1; break;
    default:              line[0] = 0; break;
  }
  if (line[0]) centerText(line, sz == 2 ? 306 : 312, sz, c);

  if (otaState() == OTA_AVAILABLE) centerText("BOOT: installa", 340, 2, amber);
  else if (otaState() != OTA_DOWNLOADING && otaState() != OTA_DONE) centerText("PWR: esci", 340, 2, dim);
  snprintf(line, sizeof(line), "in uso v%s", FW_VERSION);
  centerText(line, 374, 1, dim);
  present();
}

static void drawScreen() {
  if (netActive()) { drawNetScreen(); ringsDirty = true; return; }
  uint32_t minute = millis() / 60000;
  if (ringsDirty || !useCanvas) {
    gfx->fillScreen(RGB565_BLACK);
    drawRing(218, 202, 0, minute);   // decibel
    drawRing(194, 178, 1, minute);   // Wi-Fi
    drawRing(170, 160, 2, minute);   // batteria
    ringsDirty = false;
  } else {
    gfx->fillCircle(233, 233, 154, RGB565_BLACK);   // ripulisce solo il centro
  }

  char line[48];
  if (battPct >= 0) snprintf(line, sizeof(line), "%d%%", battPct); else snprintf(line, sizeof(line), "--%%");
  centerText(line, 120, 7, RGB565(232, 230, 225));

  snprintf(line, sizeof(line), "%.2f V %s", battMv / 1000.0f, charging ? "IN CARICA" : (vbus ? "USB" : "BATTERIA"));
  centerText(line, 186, 2, RGB565(154, 151, 143));

  snprintf(line, sizeof(line), "%.0f dB", (double)dbLive);
  centerText(line, 218, 3, es7210Ok ? RGB565(255, 181, 71) : RGB565(255, 107, 89));

  if (lastWifiCount >= 0) snprintf(line, sizeof(line), "%d reti Wi-Fi", lastWifiCount);
  else snprintf(line, sizeof(line), "Wi-Fi: scansione...");
  centerText(line, 254, 2, RGB565(157, 140, 255));

  uint32_t s = millis() / 1000;
  snprintf(line, sizeof(line), "acceso %02lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
  centerText(line, 282, 2, RGB565(154, 151, 143));

  if (estHours > 0) snprintf(line, sizeof(line), "autonomia ~%.1f h", estHours);
  else if (charging || vbus) snprintf(line, sizeof(line), "stacca l'USB per la stima");
  else snprintf(line, sizeof(line), "stima in corso...");
  centerText(line, 310, 2, RGB565(93, 211, 158));

  centerText(sdOk ? "SD: log attivo" : "SD: assente", 340, 1, RGB565(110, 110, 120));
  if (otaState() == OTA_AVAILABLE) snprintf(line, sizeof(line), "v%s - nuova: tieni BOOT", FW_VERSION);
  else snprintf(line, sizeof(line), "v%s - tieni BOOT: rete", FW_VERSION);
  centerText(line, 356, 1, RGB565(110, 110, 120));
  present();
}

static void setScreen(bool on) {
  screenOn = on;
  if (on) {
    ringsDirty = true;
    panel->displayOn();
    panel->setBrightness(BRIGHTNESS);
    drawScreen();
  } else {
    panel->setBrightness(0);
    panel->displayOff();
  }
}

static void powerOff() {
  if (!screenOn) { panel->displayOn(); panel->setBrightness(BRIGHTNESS); }
  gfx->fillScreen(RGB565_BLACK);
  centerText("SPEGNIMENTO", 222, 3, RGB565(232, 230, 225));
  present();
  if (sdOk) { logNote("spegnimento"); SD_MMC.end(); }
  delay(800);
  panel->setBrightness(0);
  panel->displayOff();
  pmu.shutdown();
  for (;;) delay(1000);
}

// ---------------- Modalita' rete ----------------
static void enterNet() {
  if (wifiScanning) { WiFi.scanDelete(); wifiScanning = false; }
  setCpuFrequencyMhz(CPU_MHZ_NET);
  netStart();
  netThisMinute = true;
  logNote("modalita' rete");
  if (!screenOn) setScreen(true); else drawScreen();
}

// dopo l'uscita (tasto o 10 minuti senza nessuno collegato)
static void afterNet() {
  setCpuFrequencyMhz(CPU_MHZ);
  ringsDirty = true;
  if (screenOn) drawScreen();
}

static void leaveNet() {
  if (otaBusy()) return;           // mai a meta' di un aggiornamento
  netStop();
  afterNet();
}

// ---------------- Tasti in un task dedicato ----------------
// Gira ogni 25 ms indipendentemente dal disegno e dall'audio: nessuna pressione persa
volatile bool reqPwr = false, reqOff = false, reqBoot = false, reqBootLong = false;
static void buttonTask(void *) {
  bool bootPrev = true, longSent = false;
  uint32_t bootDown = 0;
  for (;;) {
    pmu.getIrqStatus();
    bool lng = pmu.isPekeyLongPressIrq();
    bool shr = pmu.isPekeyShortPressIrq();
    if (lng || shr) pmu.clearIrqStatus();
    if (lng) reqOff = true;
    else if (shr) reqPwr = true;

    // BOOT: breve al rilascio, lungo appena passano BOOT_LONG_MS
    bool bootNow = digitalRead(BTN_BOOT);          // basso = premuto
    uint32_t now = millis();
    if (!bootNow && bootPrev) { bootDown = now; longSent = false; }
    if (!bootNow && !longSent && now - bootDown >= BOOT_LONG_MS) { longSent = true; reqBootLong = true; }
    if (bootNow && !bootPrev && !longSent && now - bootDown > 40) reqBoot = true;
    bootPrev = bootNow;
    vTaskDelay(pdMS_TO_TICKS(25));
  }
}

// ---------------- Avvio con checklist a schermo ----------------
static int bootLine = 0;
static void bootStep(const char *name, bool ok) {
  Serial.printf("[avvio] %s: %s\n", name, ok ? "ok" : "ERRORE");
  char t[48];
  snprintf(t, sizeof(t), "%s %s", ok ? "OK " : "ERR", name);
  gfx->setTextSize(2);
  gfx->setTextColor(ok ? RGB565(93, 211, 158) : RGB565(255, 107, 89));
  gfx->setCursor(110, 130 + bootLine * 26);
  gfx->print(t);
  bootLine++;
  present();
  delay(250);
}

// Il firmware e' partito davvero: annulla il ritorno automatico alla versione precedente
static void markFirmwareValid() {
  const esp_partition_t *run = esp_ota_get_running_partition();
  esp_ota_img_states_t st;
  if (esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
    esp_ota_mark_app_valid_cancel_rollback();
    Serial.println("[ota] nuovo firmware confermato");
  }
}

// ---------------- Setup / loop ----------------
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("Scatola Nera v" FW_VERSION " - avvio");
  for (int i = 0; i < SEGMENTS; i++) { ringDb[i] = -200; ringWifi[i] = -1; ringBatt[i] = -1; }

  // 1. Schermo per primo, cosi' si vede dove si ferma l'avvio
  if (!canvas->begin()) {
    Serial.println("Framebuffer non allocato: disegno diretto sul pannello");
    useCanvas = false;
    gfx = panel;
    panel->begin();
  }
  panel->setBrightness(BRIGHTNESS);
  gfx->fillScreen(RGB565_BLACK);
  centerText("SCATOLA NERA v" FW_VERSION, 80, 2, RGB565(232, 230, 225));
  present();
  bootStep(useCanvas ? "schermo+PSRAM" : "schermo (no PSRAM)", true);

  // 2. PMU
  bool pmuOk = pmu.begin(Wire, AXP2101_SLAVE_ADDRESS, IIC_SDA, IIC_SCL);
  if (pmuOk) {
    pmu.enableBattDetection();
    pmu.enableBattVoltageMeasure();
    pmu.enableVbusVoltageMeasure();
    pmu.enableSystemVoltageMeasure();
    pmu.disableIRQ(XPOWERS_AXP2101_ALL_IRQ);
    pmu.setIrqLevelTime(XPOWERS_AXP2101_IRQ_TIME_2S);   // pressione lunga = 2 s
    pmu.clearIrqStatus();
    pmu.enableIRQ(XPOWERS_AXP2101_PKEY_SHORT_IRQ | XPOWERS_AXP2101_PKEY_LONG_IRQ);
  }
  bootStep("batteria AXP2101", pmuOk);
  pinMode(BTN_BOOT, INPUT_PULLUP);
  if (pmuOk) xTaskCreatePinnedToCore(buttonTask, "tasti", 3072, nullptr, 6, nullptr, 1);

  // 3. Microfoni: prima i clock I2S (MCLK), poi la configurazione dell'ES7210
  i2s.setPins(I2S_BCK_IO, I2S_WS_IO, I2S_DO_IO, I2S_DI_IO, MCLKPIN);
  bool i2sOk = i2s.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  if (i2sOk) { delay(20); es7210Ok = es7210Init(); }
  bootStep("microfoni ES7210", i2sOk && es7210Ok);
  if (i2sOk) xTaskCreatePinnedToCore(audioTask, "audio", 4096, nullptr, 5, nullptr, 0);

  // 4. microSD (1 bit)
  SD_MMC.setPins(SDMMC_CLK, SDMMC_CMD, SDMMC_DATA);
  if (SD_MMC.begin("/sdcard", true)) {
    sdOk = true;
    bool isNew = !SD_MMC.exists(LOG_PATH);
    File f = SD_MMC.open(LOG_PATH, FILE_APPEND);
    if (f) {
      if (isNew) f.println("minuto,batt_pct,batt_mv,in_carica,usb,db_medio,db_picco,reti_wifi,schermo");
      f.println("# avvio v" FW_VERSION);
      f.close();
    } else sdOk = false;
  }
  bootStep(sdOk ? "microSD" : "microSD assente", sdOk);

  // 5. Wi-Fi solo per le scansioni (la rete di casa si usa solo in modalita' rete)
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  netBegin(FW_VERSION, beforeUpdateRestart);
  WiFi.scanNetworks(true);
  wifiScanning = true;
  bootStep(netHasSaved() ? "Wi-Fi (rete salvata)" : "Wi-Fi", true);

  // arrivati qui il firmware funziona: un aggiornamento OTA diventa definitivo
  markFirmwareValid();

  // CPU abbassata solo a fine avvio
  setCpuFrequencyMhz(CPU_MHZ);
  readBattery();
  delay(1200);
  drawScreen();
}

void loop() {
  // Richieste dal task dei tasti
  if (reqOff) { reqOff = false; powerOff(); }
  if (reqPwr) { reqPwr = false; if (netActive()) leaveNet(); else setScreen(!screenOn); }
  if (reqBoot) {
    reqBoot = false;
    if (!netActive()) setScreen(!screenOn);
    else if (otaState() == OTA_AVAILABLE) otaInstall();
  }
  if (reqBootLong) { reqBootLong = false; if (netActive()) leaveNet(); else enterNet(); }

  // Modalita' rete: pagina, collegamento, aggiornamenti; si spegne da sola se inattiva
  if (netActive()) {
    netThisMinute = true;
    netLoop();
    if (!netActive()) afterNet();
  }

  // Risultato della scansione Wi-Fi (solo fuori dalla modalita' rete)
  if (wifiScanning && !netActive()) {
    int n = WiFi.scanComplete();
    if (n >= 0) { lastWifiCount = n; WiFi.scanDelete(); wifiScanning = false; }
    else if (n == WIFI_SCAN_FAILED) { wifiScanning = false; }
  }

  // Ogni minuto: chiude lo spicchio, legge la batteria, scrive il log, nuova scansione
  uint32_t minute = millis() / 60000;
  if (minute != lastMinute) {
    double sum; uint32_t cnt; float peak;
    portENTER_CRITICAL(&audioMux);
    sum = energySum; cnt = energyCount; peak = dbPeakMinute;
    energySum = 0; energyCount = 0; dbPeakMinute = -200;
    portEXIT_CRITICAL(&audioMux);
    float leq = cnt ? 10.0f * log10f((float)(sum / cnt / (32768.0 * 32768.0)) + 1e-12f) + DB_OFFSET : -200;

    readBattery();
    int wifi = netThisMinute ? -1 : lastWifiCount;   // -1 = minuto passato in modalita' rete
    int slot = lastMinute % SEGMENTS;
    ringDb[slot] = leq;
    ringWifi[slot] = wifi;
    ringBatt[slot] = battPct;
    logMinute(lastMinute, leq, peak, wifi);
    Serial.printf("min %lu batt %d%% %dmV dB %.1f picco %.1f wifi %d\n", (unsigned long)lastMinute, battPct, battMv, leq, peak, wifi);

    lastMinute = minute;
    ringsDirty = true;
    netThisMinute = netActive();
    if (!wifiScanning && !netActive()) { WiFi.scanNetworks(true); wifiScanning = true; }
  }

  // Ridisegno una volta al secondo, solo a schermo acceso
  if (screenOn && millis() - lastDraw > 1000) {
    lastDraw = millis();
    drawScreen();
  }
  delay(netActive() ? 2 : 10);
}

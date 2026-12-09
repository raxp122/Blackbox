/*
  Scatola Nera v0.10 — firmware per Waveshare ESP32-S3-Touch-AMOLED-1.75
  -------------------------------------------------------------------------
  - Microfono (ES7210) sempre attivo: livello in dB ogni ~32 ms, media al minuto
  - Riconoscimento dei suoni sulla scheda (YAMNet int8, TFLite Micro): parte solo quando il
    livello sale sopra il fondo, scrive in /suoni/AAAA-MM-GG.csv cosa ha sentito (etichetta,
    confidenza, durata, picco), mai l'audio. Il modello sta nella partizione "ffat" e si
    scarica dalle impostazioni (Rete e aggiornamenti) o con l'installer web
  - Da sbloccato: i suoni di oggi con la ghiera (il dito gira lungo il bordo): riassunto, poi una
    scheda per ogni suono (volte, ultima ora, esempio, sicurezza); tacche viola sull'anello dei dB
  - Diagnostica in QR (impostazioni) e pagina della scheda in modalita' rete (log e CSV)
  - Wi-Fi spento: si accende solo nelle impostazioni (rete e aggiornamenti) e per l'NTP
    automatico una volta al giorno
  - Risparmio: GPS LC76G tenuto in reset, canali 3-4 dell'ES7210 spenti (i microfoni sono 2)
  - Batteria letta dall'AXP2101 ogni minuto + stima dell'autonomia
  - Due anelli da 120 spicchi (1 spicchio = 1 minuto, ultime 2 ore a "radar"), solo da
    sbloccato: esterno = decibel, interno = batteria
  - Stati: SCHERMO SPENTO (registra soltanto), OROLOGIO bloccato (solo ora, data e batteria,
    luminosita' bassa, un ridisegno al minuto, touch spento), SBLOCCATO (anelli e dettagli,
    torna bloccato dopo 30 s senza tocchi), SPENTO (resta solo l'RTC). Sotto il 10% si spegne.
  - Tasto PWR: breve = schermo spento <-> orologio; lungo (2 s) = spegnimento
  - Tasto BOOT: breve = sblocca / blocca (nelle impostazioni: indietro)
                tenuto 2 s = impostazioni: rete e aggiornamenti (fino a 5 reti salvate, lista +
                tastiera), ora e data, blocco automatico, luminosita' dell'orologio
  - Ora vera dall'RTC PCF85063 (UTC), mostrata in ora italiana con l'ora legale; NTP automatico
    una volta al giorno sulle reti salvate, oppure a mano ("Ora e data")
  - Se c'è una microSD: log tecnico al minuto in /scatola_nera.csv (curva di scarica) e un file
    al giorno in /giorni/AAAA-MM-GG.csv con una riga ogni 10 minuti (serve l'ora vera)
  - Touch in sleep fuori dallo stato sbloccato e dalla modalita' rete

  Versione: FW_SERIES qui sotto + numero di build della CI (build_info.h, scritto dalla CI,
  mai in git). Una build locale si chiama "0.10.0-dev".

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
#include <Preferences.h>
#include <time.h>
#include "pin_config.h"          // pin della scheda (definisce anche XPOWERS_CHIP_AXP2101)
#include "XPowersLib.h"
#include "Arduino_GFX_Library.h"
#include "net.h"
#include "netui.h"
#include "touch.h"
#include "ui.h"
#include "rtc.h"
#include "settime.h"
#include "sound.h"
#include "diag.h"
#include "qr.h"

// ---------------- Versione ----------------
#define FW_SERIES        "0.10"
#if __has_include("build_info.h")
#include "build_info.h"          // #define FW_BUILD "<numero build CI>"
#endif
#ifndef FW_BUILD
#define FW_BUILD         "0-dev"
#endif
#define FW_VERSION       FW_SERIES "." FW_BUILD

// ---------------- Impostazioni ----------------
#define CPU_MHZ          80      // 80 MHz basta e risparmia batteria
#define CPU_MHZ_NET      240     // da sbloccato e in modalita' rete (touch, TLS, download)
#define BRIGHTNESS       160     // 0-255, sbloccato (l'orologio bloccato usa le impostazioni)
#define LOW_BATT_PCT     10      // sotto: spegnimento automatico (senza USB)
#define SAMPLE_RATE      16000
#define DB_OFFSET        110.0f  // dBFS -> dB "stimati": da tarare con un fonometro/app sul telefono
#define DB_MIN           30.0f   // scala colori dell'anello dB
#define DB_MAX           90.0f
#define SEGMENTS         120     // spicchi = minuti mostrati
#define LOG_PATH         "/scatola_nera.csv"
#define DAY_DIR          "/giorni"          // un file al giorno: /giorni/AAAA-MM-GG.csv
#define DAY_SLOT_S       600                // una riga ogni 10 minuti
#define NTP_EVERY_S      86400UL            // NTP automatico: una volta al giorno
#define NTP_RETRY_MS     (3UL * 3600000UL)  // dopo un tentativo fallito (rete di casa lontana)
#define BOOT_LONG_MS     2000    // BOOT tenuto = modalita' rete

#define ES7210_ADDR      0x40
#define TCA9554_ADDR     0x20               // IO expander: P7 = reset del GPS LC76G (versione -G)
#define TCA_GPS_RST      7
#define BTN_BOOT         0

// ---------------- Hardware ----------------
Arduino_DataBus *bus = new Arduino_ESP32QSPI(LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
Arduino_CO5300 *panel = new Arduino_CO5300(bus, LCD_RESET, 0, LCD_WIDTH, LCD_HEIGHT, 6, 0, 0, 0);
Arduino_Canvas *canvas = new Arduino_Canvas(LCD_WIDTH, LCD_HEIGHT, panel);
Arduino_GFX *gfx = canvas;          // se il framebuffer non si alloca, si disegna diretto sul pannello
bool useCanvas = true;
void present() { if (useCanvas) canvas->flush(); }
const char *fwVersionStr() { return FW_VERSION; }
XPowersPMU pmu;
I2SClass i2s;

// Il controllo di Arduino sul firmware nuovo (rollback) lo facciamo noi a fine setup():
// se un aggiornamento non arriva fin li', al riavvio successivo torna la versione precedente.
extern "C" bool verifyRollbackLater() { return true; }

// ---------------- Stato ----------------
static float ringDb[SEGMENTS];
static bool ringsDirty = true;     // gli anelli si ridisegnano solo quando cambia il minuto (o arriva un suono)
static uint8_t ringEv[SEGMENTS];      // suoni riconosciuti in quel minuto (tacche viola sull'anello dB)
static int16_t ringBatt[SEGMENTS];      // % (bit 0-7) + RING_CHARGING
#define RING_CHARGING 0x100

portMUX_TYPE audioMux = portMUX_INITIALIZER_UNLOCKED;
volatile double energySum = 0;   // somma dei valori quadratici medi del minuto
volatile uint32_t energyCount = 0;
volatile float dbPeakMinute = -200;
volatile float dbLive = 0;
volatile uint32_t audioBlocks = 0;

bool sdOk = false;
bool es7210Ok = false;
bool touchOk = false;
uint32_t lastTouchPoll = 0;
bool netThisMinute = false;      // radio accesa in questo minuto (impostazioni o NTP)
static uint32_t ntpLast = 0;     // ultima sincronizzazione NTP (UTC, NVS)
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

// I microfoni veri sono 2 (MIC1/MIC2): i canali 3-4 si spengono. Valori del driver es7210
// di Espressif: 0x08 = acceso, 0xFF = spento (0x49/0x4A canali, 0x4C bias/ADC/PGA di 3-4).
static bool es7210Mic34(bool on) {
  bool ok = esWrite(0x49, on ? 0x08 : 0xFF);
  ok &= esWrite(0x4A, on ? 0x08 : 0xFF);
  ok &= esWrite(0x4C, on ? 0x0F : 0xFF);
  return ok;
}

// GPS LC76G (versione -G, non usato): tenuto in reset dal TCA9554 P7, come in AmuletOS
// (board_gps_enable(false)): uscita bassa. Il guadagno e' da misurare.
static bool gpsHoldReset() {
  uint8_t out = 0xFF, cfg = 0xFF;
  Wire.beginTransmission(TCA9554_ADDR);
  Wire.write(0x01);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(TCA9554_ADDR, 2) != 2) return false;
  out = Wire.read();
  Wire.read();                              // 0x02: polarita'
  Wire.beginTransmission(TCA9554_ADDR);
  Wire.write(0x03);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(TCA9554_ADDR, 1) != 1) return false;
  cfg = Wire.read();
  Wire.beginTransmission(TCA9554_ADDR);
  Wire.write(0x01);
  Wire.write(out & ~(1 << TCA_GPS_RST));    // prima il livello basso...
  if (Wire.endTransmission() != 0) return false;
  Wire.beginTransmission(TCA9554_ADDR);
  Wire.write(0x03);
  Wire.write(cfg & ~(1 << TCA_GPS_RST));    // ...poi il pin come uscita
  return Wire.endTransmission() == 0;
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
    soundFeed(buf, frames, db);                          // rivelatore di eventi + buffer di 2 s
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
// reti_wifi: dalla v0.8 le reti non si contano piu'; 0 = radio spenta, -1 = radio accesa
static void logMinute(uint32_t minute, float leq, float peak, int wifi, int scr) {
  if (!sdOk) return;
  File f = SD_MMC.open(LOG_PATH, FILE_APPEND);
  if (!f) { sdOk = false; return; }
  f.printf("%lu,%d,%d,%d,%d,%.1f,%.1f,%d,%d\n", (unsigned long)minute, battPct, battMv,
           charging ? 1 : 0, vbus ? 1 : 0, leq, peak, wifi, scr);
  f.close();
}

static void logNote(const char *note) {
  dlog("# %s\n", note);
  if (!sdOk) return;
  File f = SD_MMC.open(LOG_PATH, FILE_APPEND);
  if (f) { f.printf("# %s\n", note); f.close(); }
}

// File del giorno: una riga ogni 10 minuti di ora vera (locale), costruita dai minuti chiusi.
//   ora,db_medio,db_picco,batt_pct,in_carica,min_schermo,min_radio,minuti
// db_medio = Leq dei 10 minuti (media dell'energia), min_schermo / min_radio = minuti con lo
// schermo / il Wi-Fi acceso, minuti = minuti raccolti nella riga.
#define DAY_HEADER "ora,db_medio,db_picco,batt_pct,in_carica,min_schermo,min_radio,minuti"
struct DaySlot {
  long key = -1;                    // (ora UTC in secondi) / DAY_SLOT_S
  double energy = 0;
  int nDb = 0, n = 0, radioMin = 0, batt = -1, scrMin = 0;
  float peak = -200;
  bool chg = false;
};
static DaySlot daySlot;

static void dayWrite() {
  if (daySlot.n == 0 || !sdOk) { daySlot = DaySlot(); return; }
  time_t start = (time_t)daySlot.key * DAY_SLOT_S;
  struct tm t;
  localtime_r(&start, &t);
  char path[40];
  snprintf(path, sizeof(path), DAY_DIR "/%04d-%02d-%02d.csv", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
  // intestazione se il file e' nuovo, o se e' di una versione con altre colonne (v0.7)
  static char checked[40] = "";
  bool needHeader = !SD_MMC.exists(path);
  if (!needHeader && strcmp(checked, path)) {
    File r = SD_MMC.open(path, FILE_READ);
    needHeader = !r || r.readStringUntil('\n') != DAY_HEADER;
    if (r) r.close();
  }
  File f = SD_MMC.open(path, FILE_APPEND);
  if (f) {
    strlcpy(checked, path, sizeof(checked));
    if (needHeader) f.println(DAY_HEADER);
    float leq = daySlot.nDb ? 10.0f * log10f((float)(daySlot.energy / daySlot.nDb)) : -200;
    f.printf("%02d:%02d,%.1f,%.1f,%d,%d,%d,%d,%d\n", t.tm_hour, t.tm_min, leq, daySlot.peak, daySlot.batt,
             daySlot.chg ? 1 : 0, daySlot.scrMin, daySlot.radioMin, daySlot.n);
    f.close();
  }
  daySlot = DaySlot();
}

// un minuto chiuso: va nella riga dei 10 minuti in cui e' passato (serve l'ora vera)
static void dayAdd(float leq, float peak, bool radioOn, bool screenOn) {
  if (!clockValid()) return;
  long key = (long)((time(nullptr) - 30) / DAY_SLOT_S);
  if (key != daySlot.key) { dayWrite(); daySlot.key = key; }
  if (leq > -100) { daySlot.energy += pow(10.0, leq / 10.0); daySlot.nDb++; }
  if (peak > daySlot.peak) daySlot.peak = peak;
  if (radioOn) daySlot.radioMin++;
  if (battPct >= 0) daySlot.batt = battPct;
  daySlot.chg |= charging;
  if (screenOn) daySlot.scrMin++;
  daySlot.n++;
}

// ---------------- Suoni riconosciuti ----------------
// /suoni/AAAA-MM-GG.csv: una riga per ogni suono riconosciuto (mai audio):
//   ora,gruppo,etichetta,confidenza,durata_s,db_picco
// Senza l'ora vera le righe vanno in /suoni/senza-data.csv. I conteggi del giorno stanno in RAM
// e all'avvio (o a mezzanotte) si rileggono dal file del giorno.
#define SOUND_DIR "/suoni"
static uint16_t soundCount[SOUND_MAX_GROUPS];
static int16_t soundLastMin[SOUND_MAX_GROUPS];    // minuto del giorno dell'ultima volta (-1 = senza ora)
static uint8_t soundBestPct[SOUND_MAX_GROUPS];    // confidenza migliore di oggi (%)
static int16_t soundBestCls[SOUND_MAX_GROUPS];    // la classe AudioSet di quella volta
static long soundDayKey = -1;
static SoundEvent lastSound;
static bool haveLastSound = false;

static long dayKeyOf(time_t t, struct tm *out) {
  struct tm tm;
  localtime_r(&t, &tm);
  if (out) *out = tm;
  return (tm.tm_year + 1900) * 1000L + tm.tm_yday;
}

static void soundPath(char *path, size_t n, time_t t) {
  if (!t) { snprintf(path, n, SOUND_DIR "/senza-data.csv"); return; }
  struct tm tm;
  dayKeyOf(t, &tm);
  snprintf(path, n, SOUND_DIR "/%04d-%02d-%02d.csv", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
}

static void soundNote(int g, int minuteOfDay, float conf, int cls) {
  soundCount[g]++;
  if (minuteOfDay >= 0) soundLastMin[g] = minuteOfDay;
  int pct = (int)(conf * 100 + 0.5f);
  if (pct > soundBestPct[g]) { soundBestPct[g] = pct > 100 ? 100 : pct; soundBestCls[g] = cls; }
}

// a ogni cambio di giorno (e all'avvio): conteggi da capo, ripresi dal file di oggi se c'e'
static void soundCheckDay() {
  if (!clockValid()) return;
  time_t now = time(nullptr);
  long key = dayKeyOf(now, nullptr);
  if (key == soundDayKey) return;
  soundDayKey = key;
  memset(soundCount, 0, sizeof(soundCount));
  memset(soundBestPct, 0, sizeof(soundBestPct));
  for (int g = 0; g < SOUND_MAX_GROUPS; g++) { soundLastMin[g] = -1; soundBestCls[g] = -1; }
  if (!sdOk) return;
  char path[40];
  soundPath(path, sizeof(path), now);
  File f = SD_MMC.open(path, FILE_READ);
  if (!f) return;
  f.readStringUntil('\n');                   // intestazione
  while (f.available()) {
    String line = f.readStringUntil('\n');
    int a = line.indexOf(','), b = line.indexOf(',', a + 1);
    if (a < 0 || b < 0) continue;
    int g = soundGroupByName(line.substring(a + 1, b).c_str());
    if (g <= 0 || g >= SOUND_MAX_GROUPS) continue;
    // ora,gruppo,"etichetta",confidenza,...
    int hh, mm, q1 = line.indexOf('"', b), q2 = q1 >= 0 ? line.indexOf('"', q1 + 1) : -1;
    int cls = q2 > q1 ? soundClassByName(line.substring(q1 + 1, q2).c_str()) : -1;
    float conf = q2 > 0 ? line.substring(q2 + 2).toFloat() : 0;
    soundNote(g, sscanf(line.c_str(), "%d:%d", &hh, &mm) == 2 ? hh * 60 + mm : -1, conf, cls);
  }
  f.close();
}

static int soundTotalToday() {
  int t = 0;
  for (int g = 1; g < SOUND_MAX_GROUPS; g++) t += soundCount[g];
  return t;
}

static void soundLog(const SoundEvent &e) {
  soundCheckDay();
  if (e.group < SOUND_MAX_GROUPS && (e.start == 0 || dayKeyOf(e.start, nullptr) == soundDayKey)) {
    int mod = -1;
    if (e.start) { struct tm tm; dayKeyOf(e.start, &tm); mod = tm.tm_hour * 60 + tm.tm_min; }
    soundNote(e.group, mod, e.score, e.cls);
  }
  uint8_t &ev = ringEv[(millis() / 60000) % SEGMENTS];
  if (ev < 255) ev++;
  ringsDirty = true;
  lastSound = e;
  haveLastSound = true;
  dlog("[suoni] %s (%s) %.2f, %u s, %.0f dB\n", soundGroupName(e.group), soundClassName(e.cls), e.score, e.durS, e.peakDb);
  if (!sdOk) return;
  char path[40], ora[12] = "--";
  soundPath(path, sizeof(path), e.start);
  if (e.start) {
    struct tm tm;
    dayKeyOf(e.start, &tm);
    snprintf(ora, sizeof(ora), "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
  }
  bool isNew = !SD_MMC.exists(path);
  File f = SD_MMC.open(path, FILE_APPEND);
  if (!f) return;
  if (isNew) f.println("ora,gruppo,etichetta,confidenza,durata_s,db_picco");
  // le etichette AudioSet possono contenere virgole: tra virgolette
  f.printf("%s,%s,\"%s\",%.2f,%u,%.0f\n", ora, soundGroupName(e.group), soundClassName(e.cls), e.score, e.durS, e.peakDb);
  f.close();
}

// chiamata dal modulo rete subito prima del riavvio dopo un aggiornamento
static void beforeUpdateRestart() {
  dayWrite();
  logNote("riavvio per aggiornamento");
  if (sdOk) SD_MMC.end();
  sdOk = false;
}

// ---------------- Disegno ----------------
static uint16_t mix565(uint8_t r, uint8_t g, uint8_t b, float t) {
  t = constrain(t, 0.0f, 1.0f);
  return RGB565((uint8_t)(r * t), (uint8_t)(g * t), (uint8_t)(b * t));
}

void centerText(const char *s, int y, uint8_t size, uint16_t color) {
  int w = strlen(s) * 6 * size;
  gfx->setTextSize(size);
  gfx->setTextColor(color);
  gfx->setCursor(233 - w / 2, y);
  gfx->print(s);
}

// come centerText, spostato di dx (pixel shift dell'orologio)
static void centerTextAt(const char *s, int y, uint8_t size, uint16_t color, int dx) {
  int w = strlen(s) * 6 * size;
  gfx->setTextSize(size);
  gfx->setTextColor(color);
  gfx->setCursor(233 - w / 2 + dx, y);
  gfx->print(s);
}

// testo centrato su un punto (il carattere 6x8 ha il disegno in 5x7)
void textAt(int cx, int cy, const char *s, uint8_t size, uint16_t color) {
  int w = strlen(s) * 6 * size - size;
  gfx->setTextSize(size);
  gfx->setTextColor(color);
  gfx->setCursor(cx - w / 2, cy - 7 * size / 2);
  gfx->print(s);
}

void button(int cx, int cy, int w, int h, const char *label, uint16_t bg, uint16_t fg) {
  gfx->fillRoundRect(cx - w / 2, cy - h / 2, w, h, h / 3, bg);
  textAt(cx, cy, label, 2, fg);
}

// Colori della batteria: blu in carica, verde (sfumato) 100-40%, giallo 40-20%, rosso sotto il 20%
static uint16_t battColor(int pct, bool inCharge) {
  if (inCharge) return RGB565(90, 160, 255);
  if (pct >= 40) {
    float t = (pct - 40) / 60.0f;                   // 0 a 40%, 1 a 100%
    return RGB565((uint8_t)(170 - 77 * t), (uint8_t)(200 + 11 * t), (uint8_t)(70 + 88 * t));
  }
  if (pct >= 20) return RGB565(242, 193, 78);
  return RGB565(255, 107, 89);
}

// Colore di uno spicchio (kind 0 = dB, 1 = Wi-Fi, 2 = batteria)
static uint16_t segColor(int kind, int i) {
  if (kind == 0 && ringEv[i]) return C_VIOLET;
  if (kind == 0 && ringDb[i] > -100) return mix565(255, 181, 71, 0.12f + 0.88f * (ringDb[i] - DB_MIN) / (DB_MAX - DB_MIN));
  if (kind == 1 && ringBatt[i] >= 0) return battColor(ringBatt[i] & 0xFF, ringBatt[i] & RING_CHARGING);
  return RGB565(22, 22, 28);
}

// Geometria degli anelli calcolata una volta sola all'avvio: per ogni pixel degli anelli si
// ricorda a quale anello e a quale spicchio appartiene. Disegnare gli anelli diventa scrivere
// ~60k pixel nel framebuffer (pochi ms) invece di 360 fillArc (secondi a 80 MHz, durante i
// quali tasti e touch restavano fermi).
//   kind 0-2 = anelli dB / Wi-Fi / batteria; kind 3-5 = indicatore del minuto attuale
static const int16_t RING_R[4][2] = {{218, 202}, {194, 178}, {224, 220}, {200, 196}};
struct RingPx { uint32_t off; uint8_t kind, seg; };
static RingPx *ringPx = nullptr;
static uint32_t ringPxN = 0;

static int ringPixel(int x, int y, uint8_t *kind, uint8_t *seg) {
  int dx = x - 233, dy = y - 233;
  int d2 = dx * dx + dy * dy;
  for (int k = 0; k < 4; k++) {
    int ro = RING_R[k][0], ri = RING_R[k][1];
    if (d2 > ro * ro || d2 < ri * ri) continue;
    // angolo in gradi da ore 12, in senso orario (come i fillArc di prima: -90 = ore 12)
    float a = atan2f((float)dy, (float)dx) * 57.29578f + 90.0f;
    if (a < 0) a += 360.0f;
    if (a >= 360.0f) a -= 360.0f;
    int sg = (int)(a / 3.0f);
    if (sg >= SEGMENTS) sg = SEGMENTS - 1;
    float pos = a - sg * 3.0f;
    if (k < 2 && (pos < 0.4f || pos > 2.6f)) return 0;   // spazio tra gli spicchi
    *kind = k;
    *seg = sg;
    return 1;
  }
  return 0;
}

static void buildRingLut() {
  uint8_t k, sg;
  uint32_t n = 0;
  for (int y = 0; y < LCD_HEIGHT; y++)
    for (int x = 0; x < LCD_WIDTH; x++) n += ringPixel(x, y, &k, &sg);
  ringPx = (RingPx *)ps_malloc(n * sizeof(RingPx));
  if (!ringPx) return;
  for (int y = 0; y < LCD_HEIGHT; y++)
    for (int x = 0; x < LCD_WIDTH; x++)
      if (ringPixel(x, y, &k, &sg)) ringPx[ringPxN++] = {(uint32_t)(y * LCD_WIDTH + x), k, sg};
  dlog("[anelli] %lu pixel precalcolati\n", (unsigned long)ringPxN);
}

static void drawRingsAll(uint32_t curMinute) {
  int cur = curMinute % SEGMENTS;
  if (ringPx && useCanvas) {
    static uint16_t col[2][SEGMENTS];
    for (int k = 0; k < 2; k++)
      for (int i = 0; i < SEGMENTS; i++) col[k][i] = segColor(k, i);
    uint16_t *fb = canvas->getFramebuffer();
    const uint16_t white = RGB565(255, 255, 255);
    for (uint32_t i = 0; i < ringPxN; i++) {
      const RingPx &p = ringPx[i];
      if (p.kind < 2) fb[p.off] = col[p.kind][p.seg];
      else if (p.seg == cur) fb[p.off] = white;
    }
    return;
  }
  // senza PSRAM: il vecchio disegno con fillArc (lento)
  for (int k = 0; k < 2; k++) {
    for (int i = 0; i < SEGMENTS; i++)
      gfx->fillArc(233, 233, RING_R[k][0], RING_R[k][1], i * 3.0f - 90 + 0.4f, (i + 1) * 3.0f - 90 - 0.4f, segColor(k, i));
    gfx->fillArc(233, 233, RING_R[k + 2][0], RING_R[k + 2][1], cur * 3.0f - 90, cur * 3.0f - 87, RGB565(255, 255, 255));
  }
}

static bool uiDirty = true;        // ridisegno richiesto (cambio di stato, tocco)

static void drawRings() {
  uint32_t minute = millis() / 60000;
  if (ringsDirty || !useCanvas) {
    gfx->fillScreen(RGB565_BLACK);
    drawRingsAll(minute);            // dB, batteria + indicatore del minuto
    ringsDirty = false;
  } else {
    gfx->fillCircle(233, 233, 176, RGB565_BLACK);   // ripulisce solo il centro
  }
}

// Orologio (bloccato): ora e data al centro, spostate di poco ogni minuto per non segnare l'AMOLED
static const char *GIORNI[] = {"dom", "lun", "mar", "mer", "gio", "ven", "sab"};
static const char *MESI[] = {"gen", "feb", "mar", "apr", "mag", "giu", "lug", "ago", "set", "ott", "nov", "dic"};

// Niente anelli da bloccato: pochi pixel accesi, un ridisegno al minuto
static void drawClock() {
  ringsDirty = true;                 // da sbloccato gli anelli si ridisegnano da capo
  gfx->fillScreen(RGB565_BLACK);
  uint32_t m = millis() / 60000;
  int dx = (int)((m * 7) % 13) - 6, dy = (int)((m * 5) % 13) - 6;
  char line[32];
  if (battPct >= 0) snprintf(line, sizeof(line), "%d%%", battPct); else snprintf(line, sizeof(line), "--%%");
  gfx->setTextSize(2);
  gfx->setTextColor(battPct >= 0 ? battColor(battPct, charging) : C_DIM);
  gfx->setCursor(233 - (int)strlen(line) * 6 + dx, 158 + dy);
  gfx->print(line);
  if (clockValid()) {
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    snprintf(line, sizeof(line), "%02d:%02d", t.tm_hour, t.tm_min);
    centerTextAt(line, 200 + dy, 8, C_TEXT, dx);
    snprintf(line, sizeof(line), "%s %d %s", GIORNI[t.tm_wday], t.tm_mday, MESI[t.tm_mon]);
    centerTextAt(line, 286 + dy, 2, C_DIM, dx);
  } else {
    centerTextAt("--:--", 200 + dy, 8, C_FAINT, dx);
    centerTextAt("ora da impostare: BOOT 2 s,", 280 + dy, 1, C_DIM, dx);
    centerTextAt("Ora e data (o la rete di casa)", 294 + dy, 1, C_DIM, dx);
  }
  present();
}

// testo lungo su piu' righe centrate (dimensione 1: 6 px per carattere)
static int wrapText(const char *msg, int y, int maxChars, int maxLines, uint16_t color) {
  int n = strlen(msg), lines = 0;
  char line[64];
  if (maxChars > (int)sizeof(line) - 1) maxChars = sizeof(line) - 1;
  for (int i = 0; i < n && lines < maxLines; lines++) {
    int len = n - i;
    if (len > maxChars) {                      // a capo sull'ultimo spazio
      len = maxChars;
      for (int k = maxChars; k > maxChars / 2; k--) if (msg[i + k] == ' ') { len = k; break; }
    }
    memcpy(line, msg + i, len);
    line[len] = 0;
    centerText(line, y + lines * 14, 1, color);
    i += len;
    while (i < n && msg[i] == ' ') i++;
  }
  return lines;
}

// Sbloccato: i suoni di oggi. Posizione 0 della ghiera = riassunto (i piu' frequenti, l'ultimo
// sentito, lo stato del modello); poi una scheda per ogni suono sentito oggi, dal piu' frequente.
// Si scorre facendo girare il dito lungo il bordo (o con uno swipe su/giu'); un tocco: dettagli.
static int soundSel = 0;

// gruppi sentiti oggi, dal piu' frequente (a parita': il piu' recente); restituisce quanti sono
static int soundOrder(int *order) {
  int n = 0;
  bool used[SOUND_MAX_GROUPS] = {false};
  for (;;) {
    int best = -1;
    for (int g = 1; g < soundGroupCount() && g < SOUND_MAX_GROUPS; g++) {
      if (used[g] || !soundCount[g]) continue;
      if (best < 0 || soundCount[g] > soundCount[best] ||
          (soundCount[g] == soundCount[best] && soundLastMin[g] > soundLastMin[best])) best = g;
    }
    if (best < 0) return n;
    used[best] = true;
    if (order) order[n] = best;
    n++;
  }
}

// un pallino per voce lungo il bordo interno degli anelli: dove si e' nella ghiera
static void drawDialDots(int items, int sel) {
  if (items < 2) return;
  for (int i = 0; i < items; i++) {
    float a = -1.5707963f + i * 6.2831853f / items;
    int x = 233 + (int)lroundf(cosf(a) * 164), y = 233 + (int)lroundf(sinf(a) * 164);
    if (i == sel) gfx->fillCircle(x, y, 6, C_AMBER);
    else gfx->fillCircle(x, y, i == 0 ? 3 : 2, i == 0 ? C_TEXT : C_FAINT);
  }
}

static void drawSoundCard(int g, int idx, int n) {
  char line[64];
  snprintf(line, sizeof(line), "%d / %d", idx, n);
  centerText(line, 88, 1, C_DIM);
  const char *nm = soundGroupName(g);
  centerText(nm, 112, strlen(nm) <= 14 ? 3 : 2, C_AMBER);
  snprintf(line, sizeof(line), "%u", (unsigned)soundCount[g]);
  centerText(line, 150, 7, C_TEXT);
  centerText(soundCount[g] == 1 ? "volta oggi" : "volte oggi", 214, 2, C_DIM);
  if (soundLastMin[g] >= 0) {
    snprintf(line, sizeof(line), "ultima alle %02d:%02d", soundLastMin[g] / 60, soundLastMin[g] % 60);
    centerText(line, 248, 2, C_VIOLET);
  }
  if (soundBestCls[g] >= 0) {
    snprintf(line, sizeof(line), "es. %s", soundClassName(soundBestCls[g]));
    wrapText(line, 282, 40, 2, C_TEXT);
  }
  snprintf(line, sizeof(line), "sicurezza massima %u%%", (unsigned)soundBestPct[g]);
  centerText(line, 316, 1, C_DIM);
  centerText("gira il bordo - tocca: dettagli", 348, 1, C_FAINT);
}

static void drawSoundSummary(const int *order, int shown) {
  char line[48];
  centerText("SUONI DI OGGI", 92, 2, C_DIM);
  int total = 0;
  for (int g = 1; g < SOUND_MAX_GROUPS; g++) total += soundCount[g];
  if (!shown) {
    centerText(soundModelState() == MODEL_OK ? "ancora niente" : soundModelText(), 170, 2, C_FAINT);
    if (soundModelState() == MODEL_NONE || soundModelState() == MODEL_OLD || soundModelState() == MODEL_BAD) {
      centerText("BOOT 2 s > Rete e aggiornamenti", 204, 1, C_DIM);
      centerText("> Scarica i suoni", 220, 1, C_DIM);
    } else if (soundModelState() == MODEL_TFLM_ERROR && soundModelDetail()[0]) {
      wrapText(soundModelDetail(), 204, 46, 6, C_RED);
    }
  }
  for (int i = 0; i < shown && i < 6; i++) {
    int g = order[i];
    snprintf(line, sizeof(line), "%s  %u", soundGroupName(g), (unsigned)soundCount[g]);
    centerText(line, 126 + i * 28, 2, i == 0 ? C_AMBER : C_TEXT);
  }
  if (haveLastSound) {
    char ora[8] = "";
    if (lastSound.start) {
      struct tm t;
      localtime_r(&lastSound.start, &t);
      snprintf(ora, sizeof(ora), "%02d:%02d ", t.tm_hour, t.tm_min);
    }
    snprintf(line, sizeof(line), "ultimo: %s%s %d%%", ora, soundGroupName(lastSound.group), (int)(lastSound.score * 100 + 0.5f));
    centerText(line, 304, 1, C_VIOLET);
    centerText(soundClassName(lastSound.cls), 318, 1, C_FAINT);
  }
  if (soundErrors()) {                         // Invoke() non riuscito: il messaggio al posto dell'ultimo
    snprintf(line, sizeof(line), "errori di calcolo: %lu", (unsigned long)soundErrors());
    centerText(line, 290, 1, C_RED);
    wrapText(soundModelDetail(), 304, 46, 2, C_RED);
  }
  if (soundLastMs()) snprintf(line, sizeof(line), "%d oggi - calcolo %lu ms - %.0f dB", total, (unsigned long)soundLastMs(), (double)dbLive);
  else snprintf(line, sizeof(line), "%d oggi - %.0f dB", total, (double)dbLive);
  centerText(line, 338, 1, C_DIM);
  centerText(shown ? "gira il bordo: i singoli suoni" : "tocca: dettagli", 356, 1, C_FAINT);
}

static void drawSounds() {
  drawRings();
  int order[SOUND_MAX_GROUPS];
  int n = soundOrder(order);
  if (soundSel > n) soundSel = 0;
  if (soundSel == 0) drawSoundSummary(order, n);
  else drawSoundCard(order[soundSel - 1], soundSel, n);
  drawDialDots(n + 1, soundSel);
  present();
}


// Sbloccato: i dettagli di sempre; un tocco al centro apre il menu
static void drawDetails() {
  drawRings();
  char line[48];
  if (battPct >= 0) snprintf(line, sizeof(line), "%d%%", battPct); else snprintf(line, sizeof(line), "--%%");
  centerText(line, 100, 6, battPct >= 0 ? battColor(battPct, charging) : C_TEXT);

  snprintf(line, sizeof(line), "%.2f V %s", battMv / 1000.0f, charging ? "IN CARICA" : (vbus ? "USB" : "BATTERIA"));
  centerText(line, 160, 2, C_DIM);

  snprintf(line, sizeof(line), "%.0f dB", (double)dbLive);
  centerText(line, 190, 3, es7210Ok ? C_AMBER : C_RED);

  if (ntpLast) {
    time_t nl = ntpLast;
    struct tm t;
    localtime_r(&nl, &t);
    snprintf(line, sizeof(line), "ora NTP: %d %s %02d:%02d", t.tm_mday, MESI[t.tm_mon], t.tm_hour, t.tm_min);
  } else snprintf(line, sizeof(line), "ora NTP: mai");
  centerText(line, 226, 2, C_VIOLET);

  if (clockValid()) {
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    snprintf(line, sizeof(line), "%02d:%02d:%02d  %d %s", t.tm_hour, t.tm_min, t.tm_sec, t.tm_mday, MESI[t.tm_mon]);
  } else {
    uint32_t s = millis() / 1000;
    snprintf(line, sizeof(line), "acceso %02lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
  }
  centerText(line, 254, 2, C_DIM);

  if (estHours > 0) snprintf(line, sizeof(line), "autonomia ~%.1f h", estHours);
  else if (charging || vbus) snprintf(line, sizeof(line), "stacca l'USB per la stima");
  else snprintf(line, sizeof(line), "stima in corso...");
  centerText(line, 282, 2, C_GREEN);

  centerText(sdOk ? "SD: log attivo" : "SD: assente", 312, 1, C_FAINT);
  if (otaState() == OTA_AVAILABLE) snprintf(line, sizeof(line), "v%s - aggiornamento pronto", FW_VERSION);
  else snprintf(line, sizeof(line), "v%s", FW_VERSION);
  centerText(line, 328, 1, C_FAINT);
  centerText("BOOT 2 s: impostazioni", 350, 1, C_DIM);
  present();
}

// Impostazioni (BOOT tenuto 2 s): salvate nell'NVS. Il touch dello stato sbloccato restera'
// ai suoni: un tocco passa dai suoni ai dettagli e viceversa.
static const int LOCK_CHOICES[] = {15, 30, 60, 0};        // secondi, 0 = mai
static const int CLOCK_BRI_CHOICES[] = {25, 50, 90};      // luminosita' dell'orologio bloccato
static const char *CLOCK_BRI_NAMES[] = {"bassa", "media", "alta"};
static Preferences cfg;
static int lockSec = 30, clockBriIdx = 0;
static uint32_t nextNtpTry = 60000;                       // millis(): primo tentativo dopo 1 minuto

static const MenuBtn M_NET = {112, 320}, M_TIME = {166, 340}, M_DIAG = {220, 350}, M_LOCK = {274, 340}, M_BRI = {328, 320},
                     M_BACK = {384, 180};
#define MENU_BTN_H 46
static bool menuHit(const MenuBtn &b, int x, int y) { return abs(x - 233) <= b.w / 2 && abs(y - b.cy) <= MENU_BTN_H / 2 + 3; }

static void drawMenu() {
  gfx->fillScreen(RGB565_BLACK);
  centerText("IMPOSTAZIONI", 56, 3, C_TEXT);
  char t[40];
  button(233, M_NET.cy, M_NET.w, MENU_BTN_H, "Rete e aggiornamenti", C_CARD, C_TEXT);
  button(233, M_TIME.cy, M_TIME.w, MENU_BTN_H, "Ora e data", C_CARD, C_TEXT);
  button(233, M_DIAG.cy, M_DIAG.w, MENU_BTN_H, "Diagnostica (QR)", C_CARD, soundModelState() == MODEL_OK ? C_TEXT : C_AMBER);
  if (lockSec) snprintf(t, sizeof(t), "Blocco auto: %d s", lockSec); else snprintf(t, sizeof(t), "Blocco auto: mai");
  button(233, M_LOCK.cy, M_LOCK.w, MENU_BTN_H, t, C_CARD, C_TEXT);
  snprintf(t, sizeof(t), "Orologio: %s", CLOCK_BRI_NAMES[clockBriIdx]);
  button(233, M_BRI.cy, M_BRI.w, MENU_BTN_H, t, C_CARD, C_TEXT);
  button(233, M_BACK.cy, M_BACK.w, MENU_BTN_H, "Indietro", C_CARD, C_TEXT);
  present();
}

// ---------------- Stati dello schermo ----------------
// SPENTO (pmu.shutdown, resta solo l'RTC) -> powerOff()
// SCHERMO SPENTO: registra i sensori; nessun disegno
// OROLOGIO (bloccato): luminosita' bassa, ridisegno una volta al minuto, touch ignorato
// SBLOCCATO: dettagli e menu, touch attivo; torna bloccato dopo lockSec senza tocchi
static UiState uiState = ST_CLOCK;
static bool menuOpen = false;
static bool timeOpen = false;      // schermata "Ora e data" (dentro il menu)
static bool diagOpen = false;      // diagnostica in QR (dentro il menu)
static uint32_t lastInput = 0, lastClockKey = 0;

// Il touch serve solo da sbloccato e in modalita' rete: altrimenti il controller dorme
// (risveglio con il reset, ~60 ms). Il guadagno sulla batteria e' da misurare.
static bool touchAwake = true;
static void touchFor(bool want) {
  if (!touchOk || want == touchAwake) return;
  if (want) touchBegin(); else touchSleep();
  touchAwake = want;
}

// CPU veloce solo mentre si usa (sbloccato o modalita' rete: risposta pronta al touch) o
// mentre il classificatore calcola (una finestra ogni 2 s durante un suono)
static void applyCpu() {
  uint32_t want = uiState == ST_UNLOCKED || netActive() || soundWantFast() ? CPU_MHZ_NET : CPU_MHZ;
  if (getCpuFrequencyMhz() != want) setCpuFrequencyMhz(want);
}

static bool soundsView = true;     // sbloccato: suoni di oggi (true) o dettagli (false)

static void setState(UiState st) {
  uiState = st;
  soundsView = true;
  soundSel = 0;
  menuOpen = false;
  timeOpen = false;
  diagOpen = false;
  ringsDirty = true;
  uiDirty = true;
  lastInput = millis();
  applyCpu();
  touchFor(st == ST_UNLOCKED || netActive());
  if (st == ST_SCREEN_OFF) {
    panel->setBrightness(0);
    panel->displayOff();
    return;
  }
  panel->displayOn();
  panel->setBrightness(st == ST_CLOCK ? CLOCK_BRI_CHOICES[clockBriIdx] : BRIGHTNESS);
}

static void drawScreen() {
  uiDirty = false;
  if (netActive()) { netUiDraw(); ringsDirty = true; return; }
  if (uiState == ST_CLOCK) drawClock();
  else if (uiState == ST_UNLOCKED) { if (diagOpen) qrPagesDraw(); else if (timeOpen) stDraw(); else if (menuOpen) drawMenu(); else if (soundsView) drawSounds(); else drawDetails(); }
}

static void powerOff(const char *why) {
  panel->displayOn();
  panel->setBrightness(BRIGHTNESS);
  gfx->fillScreen(RGB565_BLACK);
  centerText(why, 222, 3, C_TEXT);
  present();
  if (sdOk) { dayWrite(); logNote(why); SD_MMC.end(); }
  delay(800);
  panel->setBrightness(0);
  panel->displayOff();
  pmu.shutdown();
  for (;;) delay(1000);
}

// ---------------- Modalita' rete ----------------
static void enterNet() {
  setCpuFrequencyMhz(CPU_MHZ_NET);
  netStart();
  netUiEnter();
  netThisMinute = true;
  logNote("modalita' rete");
  setState(ST_UNLOCKED);             // la modalita' rete e' una schermata dello stato sbloccato
  drawScreen();
}

// dopo l'uscita (Esci, BOOT tenuto, o 10 minuti senza tocchi): si torna alle impostazioni
static void afterNet() {
  if (uiState != ST_SCREEN_OFF) { setState(ST_UNLOCKED); menuOpen = true; }
  else { applyCpu(); touchFor(false); }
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
  dlog("[avvio] %s: %s\n", name, ok ? "ok" : "ERRORE");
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
    dlog("[ota] nuovo firmware confermato\n");
  }
}

// righe di stato per il record della diagnostica (QR e pagina della scheda)
static void diagStatus(String &r) {
  char t[200];
  snprintf(t, sizeof(t), "batt %d%% %d mV%s%s, SD %s, ES7210 %s, reti salvate %d, ora %s\n", battPct, battMv,
           charging ? " in carica" : "", vbus ? " USB" : "", sdOk ? "ok" : "assente", es7210Ok ? "ok" : "ERR",
           netSavedCount(), clockValid() ? "valida" : "da impostare");
  r += t;
  snprintf(t, sizeof(t), "suoni: %s, calcolo %lu ms, finestre %lu, errori %lu, oggi %d\n", soundModelText(),
           (unsigned long)soundLastMs(), (unsigned long)soundWindows(), (unsigned long)soundErrors(), soundTotalToday());
  r += t;
  if (soundModelDetail()[0]) { r += "TFLM: "; r += soundModelDetail(); r += "\n"; }
}

// ---------------- Setup / loop ----------------
void setup() {
  Serial.begin(115200);
  delay(300);
  diagBegin();
  diagSetStatus(diagStatus);
  dlog("Scatola Nera v" FW_VERSION " - avvio: %s\n", diagResetText());
  for (int i = 0; i < SEGMENTS; i++) { ringDb[i] = -200; ringBatt[i] = -1; }

  // 1. Schermo per primo, cosi' si vede dove si ferma l'avvio
  if (!canvas->begin()) {
    dlog("Framebuffer non allocato: disegno diretto sul pannello\n");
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
  bootStep("GPS in reset", gpsHoldReset());
  pinMode(BTN_BOOT, INPUT_PULLUP);
  // ora: l'RTC tiene l'UTC anche a scheda spenta (scritto dall'NTP in modalita' rete)
  RtcStatus rs = pmuOk ? rtcToSystem() : RTC_NO_CHIP;
  bootStep(rs == RTC_OK ? "ora dall'RTC" : rs == RTC_NO_CHIP ? "RTC assente" : "ora da impostare", rs == RTC_OK);
  cfg.begin("scatola", false);
  lockSec = cfg.getInt("lock_s", 30);
  clockBriIdx = constrain(cfg.getInt("clock_bri", 0), 0, 2);
  ntpLast = cfg.getUInt("ntp_last", 0);
  // touch: per ora serve solo in modalita' rete (lista reti e tastiera)
  touchOk = touchBegin();
  bootStep("touch CST9217", touchOk);
  if (pmuOk) xTaskCreatePinnedToCore(buttonTask, "tasti", 3072, nullptr, 6, nullptr, 1);

  // 3. Microfoni: prima i clock I2S (MCLK), poi la configurazione dell'ES7210
  i2s.setPins(I2S_BCK_IO, I2S_WS_IO, I2S_DO_IO, I2S_DI_IO, MCLKPIN);
  bool i2sOk = i2s.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  if (i2sOk) { delay(20); es7210Ok = es7210Init(); }
  bootStep("microfoni ES7210", i2sOk && es7210Ok);
  // riconoscimento dei suoni: modello dalla partizione ffat (verifica MD5), prima del task audio
  {
    bool ok = soundBegin();
    char t[40];
    snprintf(t, sizeof(t), "suoni: %s", soundModelText());
    bootStep(t, ok);
    if (!ok && soundModelDetail()[0]) {        // il motivo, da fotografare: resta qualche secondo
      dlog("[suoni] %s\n", soundModelDetail());
      bootLine += (wrapText(soundModelDetail(), 130 + bootLine * 26, 46, 4, RGB565(255, 107, 89)) * 14 + 25) / 26;
      present();
      delay(6000);
    }
  }
  if (i2sOk) xTaskCreatePinnedToCore(audioTask, "audio", 4096, nullptr, 5, nullptr, 0);
  // canali 3-4 spenti; se il livello crolla (i microfoni veri erano li') si riaccendono
  if (i2sOk && es7210Ok) {
    delay(800);
    float before = dbLive;
    es7210Mic34(false);
    delay(800);
    float after = dbLive;
    bool ok = after > before - 20.0f;
    if (!ok) es7210Mic34(true);
    dlog("[audio] canali 3-4 spenti: %.1f -> %.1f dB\n", before, after);
    bootStep(ok ? "ES7210: 2 canali" : "ES7210: 4 canali", ok);
  }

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
    if (sdOk && !SD_MMC.exists(DAY_DIR)) SD_MMC.mkdir(DAY_DIR);
    if (sdOk && !SD_MMC.exists(SOUND_DIR)) SD_MMC.mkdir(SOUND_DIR);
  }
  bootStep(sdOk ? "microSD" : "microSD assente", sdOk);
  soundCheckDay();                   // conteggi di oggi dal file /suoni

  // 5. Wi-Fi spento: si accende solo nelle impostazioni e per l'NTP automatico
  netBegin(FW_VERSION, beforeUpdateRestart);
  WiFi.mode(WIFI_OFF);
  char wl[32];
  snprintf(wl, sizeof(wl), "Wi-Fi spento (%d reti)", netSavedCount());
  bootStep(wl, true);

  // arrivati qui il firmware funziona: un aggiornamento OTA diventa definitivo
  markFirmwareValid();

  // geometria degli anelli (a 240 MHz, prima di abbassare la CPU)
  if (useCanvas) buildRingLut();

  readBattery();
  delay(1200);
  setState(ST_CLOCK);                // si parte dall'orologio bloccato
}

// Ghiera: il dito parte vicino al bordo e gira; ogni ~24 gradi si passa alla voce dopo (senso
// orario) o prima. Al rilascio la rotazione non conta come tocco o gesto.
#define BEZEL_R    150               // il dito deve partire a piu' di 150 px dal centro
#define BEZEL_STEP 0.42f             // radianti per voce
static bool bezelOn = false, bezelMoved = false;
static float bezelLast = 0, bezelAcc = 0;

static void soundStep(int d) {
  int n = soundOrder(nullptr) + 1;
  soundSel = ((soundSel + d) % n + n) % n;
  uiDirty = true;
}

static void bezelTrack(TouchEvent &e, bool viewOk) {
  int x, y, sx, sy;
  if (touchPos(&x, &y, &sx, &sy)) {
    if (!viewOk) return;
    if (!bezelOn) {
      if (hypotf((float)(sx - 233), (float)(sy - 233)) < BEZEL_R) return;
      bezelOn = true;
      bezelMoved = false;
      bezelAcc = 0;
      bezelLast = atan2f((float)(sy - 233), (float)(sx - 233));
    }
    float a = atan2f((float)(y - 233), (float)(x - 233)), d = a - bezelLast;
    if (d > 3.1415927f) d -= 6.2831853f;
    else if (d < -3.1415927f) d += 6.2831853f;
    bezelLast = a;
    bezelAcc += d;
    while (bezelAcc >= BEZEL_STEP) { soundStep(1); bezelAcc -= BEZEL_STEP; bezelMoved = true; }
    while (bezelAcc <= -BEZEL_STEP) { soundStep(-1); bezelAcc += BEZEL_STEP; bezelMoved = true; }
    lastInput = millis();
  } else if (bezelOn) {
    bezelOn = false;
    if (bezelMoved) e.type = TE_NONE;
  }
}

// Tocchi da sbloccato (fuori dalla modalita' rete): dettagli -> menu -> impostazioni
static void handleTouch(const TouchEvent &e) {
  if (e.type == TE_NONE) return;
  lastInput = millis();
  if (diagOpen) {                    // un tocco: il prossimo codice, dopo l'ultimo si chiude
    if (e.type == TE_TAP && !qrPagesTap()) diagOpen = false;
    if (e.type == TE_TAP) uiDirty = true;
    return;
  }
  if (timeOpen) {
    SetTimeResult r = stTouch(e);
    if (r == TS_SAVED) {
      logNote("ora impostata a mano");
      soundCheckDay();
      timeOpen = false;
      menuOpen = false;
      ringsDirty = true;
    } else if (r == TS_CANCEL) timeOpen = false;
    uiDirty = true;
    return;
  }
  if (!menuOpen && soundsView && e.type == TE_SWIPE_UP) { soundStep(1); return; }
  if (!menuOpen && soundsView && e.type == TE_SWIPE_DOWN) { soundStep(-1); return; }
  if (e.type != TE_TAP) return;
  if (!menuOpen) { soundsView = !soundsView; uiDirty = true; return; }   // suoni <-> dettagli
  if (menuHit(M_NET, e.x, e.y)) { enterNet(); return; }
  if (menuHit(M_TIME, e.x, e.y)) { stOpen(); timeOpen = true; uiDirty = true; return; }
  if (menuHit(M_DIAG, e.x, e.y)) {
    qrPagesOpen("DIAGNOSTICA", diagRecord(700), DIAG_PAGE_URL);
    diagOpen = true;
    uiDirty = true;
    return;
  }
  if (menuHit(M_LOCK, e.x, e.y)) {
    int n = sizeof(LOCK_CHOICES) / sizeof(LOCK_CHOICES[0]), i = 0;
    while (i < n && LOCK_CHOICES[i] != lockSec) i++;
    lockSec = LOCK_CHOICES[(i + 1) % n];
    cfg.putInt("lock_s", lockSec);
  } else if (menuHit(M_BRI, e.x, e.y)) {
    clockBriIdx = (clockBriIdx + 1) % 3;
    cfg.putInt("clock_bri", clockBriIdx);
  } else if (menuHit(M_BACK, e.x, e.y)) {
    menuOpen = false;
    ringsDirty = true;
  }
  uiDirty = true;
}

// codice dello schermo per il CSV: 0 spento, 1 orologio, 2 sbloccato (o modalita' rete)
static int screenCode() { return uiState == ST_SCREEN_OFF ? 0 : uiState == ST_CLOCK ? 1 : 2; }

void loop() {
  // Richieste dal task dei tasti
  if (reqOff) { reqOff = false; powerOff("SPEGNIMENTO"); }
  if (reqPwr) {                      // PWR breve: schermo spento <-> orologio
    reqPwr = false;
    if (netActive()) { leaveNet(); if (!netActive()) setState(ST_SCREEN_OFF); }
    else setState(uiState == ST_SCREEN_OFF ? ST_CLOCK : ST_SCREEN_OFF);
  }
  if (reqBoot) {                     // BOOT breve: sblocca / blocca (nel menu e in rete: indietro)
    reqBoot = false;
    if (netActive()) netUiBoot();
    else if (uiState == ST_UNLOCKED && diagOpen) { diagOpen = false; uiDirty = true; lastInput = millis(); }
    else if (uiState == ST_UNLOCKED && timeOpen) { timeOpen = false; uiDirty = true; lastInput = millis(); }
    else if (uiState == ST_UNLOCKED && menuOpen) { menuOpen = false; ringsDirty = true; uiDirty = true; lastInput = millis(); }
    else setState(uiState == ST_UNLOCKED ? ST_CLOCK : ST_UNLOCKED);
  }
  if (reqBootLong) {                 // BOOT tenuto 2 s: impostazioni (di nuovo: si esce)
    reqBootLong = false;
    if (netActive()) leaveNet();
    else if (uiState == ST_UNLOCKED && menuOpen) { menuOpen = false; timeOpen = false; diagOpen = false; ringsDirty = true; uiDirty = true; lastInput = millis(); }
    else { setState(ST_UNLOCKED); menuOpen = true; }
  }

  // Suoni riconosciuti: nel log del giorno e nei conteggi
  SoundEvent ev;
  while (soundTakeEvent(&ev)) {
    soundLog(ev);
    if (uiState == ST_UNLOCKED && !menuOpen && soundsView) uiDirty = true;
  }
  applyCpu();

  // Ora: dopo una sincronizzazione NTP (modalita' rete) si aggiorna l'RTC
  if (netTakeNtpSync()) {
    bool ok = rtcFromSystem();
    logNote(ok ? "ora sincronizzata (NTP -> RTC)" : "NTP ok, scrittura RTC non riuscita");
    ntpLast = (uint32_t)time(nullptr);
    cfg.putUInt("ntp_last", ntpLast);
    soundCheckDay();
    uiDirty = true;
  }

  // NTP automatico: una volta al giorno (o subito se l'ora non c'e'), sulla rete salvata,
  // mai con la batteria sotto il 20% senza USB. Un tentativo fallito si ripete dopo 3 ore.
  if (netSyncLoop() < 0) { logNote("NTP automatico non riuscito"); nextNtpTry = millis() + NTP_RETRY_MS; }
  if (!netActive() && !netSyncBusy() && netHasSaved() && (int32_t)(millis() - nextNtpTry) >= 0) {
    uint32_t now = (uint32_t)time(nullptr);
    bool need = !clockValid() || now < ntpLast || now - ntpLast >= NTP_EVERY_S;
    bool battOk = vbus || charging || battPct >= 20;
    nextNtpTry = millis() + 10UL * 60000UL;               // si ricontrolla tra 10 minuti
    if (need && battOk && netSyncStart()) netThisMinute = true;
  }
  if (netSyncBusy()) netThisMinute = true;               // radio accesa in questo minuto

  // Modalita' rete: schermate touch, collegamento, aggiornamenti; si spegne da sola se inattiva
  if (netActive()) {
    netThisMinute = true;
    if (uiState != ST_SCREEN_OFF && touchOk && millis() - lastTouchPoll >= 15) {
      lastTouchPoll = millis();
      netUiTouch(touchPoll());
    }
    if (netActive()) netLoop();
    if (!netActive()) afterNet();
    else if (uiState != ST_SCREEN_OFF && netUiNeedsRedraw()) netUiDraw();
  } else if (uiState == ST_UNLOCKED) {
    // touch solo da sbloccato; blocco automatico dopo lockSec senza tocchi
    if (touchOk && millis() - lastTouchPoll >= 20) {
      lastTouchPoll = millis();
      TouchEvent te = touchPoll();
      bezelTrack(te, !menuOpen && soundsView);
      handleTouch(te);
    }
    if (lockSec > 0 && !touchDown() && millis() - lastInput > (uint32_t)lockSec * 1000) setState(ST_CLOCK);
  }

  // Ogni minuto: chiude lo spicchio, legge la batteria, scrive il log
  uint32_t minute = millis() / 60000;
  if (minute != lastMinute) {
    double sum; uint32_t cnt; float peak;
    portENTER_CRITICAL(&audioMux);
    sum = energySum; cnt = energyCount; peak = dbPeakMinute;
    energySum = 0; energyCount = 0; dbPeakMinute = -200;
    portEXIT_CRITICAL(&audioMux);
    float leq = cnt ? 10.0f * log10f((float)(sum / cnt / (32768.0 * 32768.0)) + 1e-12f) + DB_OFFSET : -200;

    readBattery();
    int wifi = netThisMinute ? -1 : 0;               // colonna reti_wifi: -1 = radio accesa
    int slot = lastMinute % SEGMENTS;
    ringDb[slot] = leq;
    ringBatt[slot] = battPct >= 0 ? (battPct | (charging ? RING_CHARGING : 0)) : -1;
    logMinute(lastMinute, leq, peak, wifi, screenCode());
    dayAdd(leq, peak, netThisMinute, screenCode() != 0);
    dlog("min %lu batt %d%% %dmV dB %.1f picco %.1f radio %d\n", (unsigned long)lastMinute, battPct, battMv, leq, peak, netThisMinute ? 1 : 0);

    lastMinute = minute;
    ringEv[minute % SEGMENTS] = 0;   // lo spicchio del nuovo minuto: senza suoni (di due ore fa)
    ringsDirty = true;
    soundCheckDay();                 // a mezzanotte i conteggi ripartono
    netThisMinute = netActive() || netSyncBusy();

    // batteria quasi scarica: spegnimento in qualunque stato (due letture di fila, senza USB)
    static int lowCount = 0;
    if (battPct >= 0 && battPct < LOW_BATT_PCT && !vbus && !charging && !otaBusy()) lowCount++;
    else lowCount = 0;
    if (lowCount >= 2) powerOff("BATTERIA SCARICA");
  }

  // Ridisegno (la modalita' rete si ridisegna da se'):
  //   orologio bloccato: una volta al minuto; sbloccato: ogni secondo; schermo spento: mai
  if (!netActive() && uiState != ST_SCREEN_OFF) {
    uint32_t clockKey = clockValid() ? (uint32_t)(time(nullptr) / 60) : millis() / 60000;
    bool due = uiState == ST_CLOCK ? clockKey != lastClockKey : (!menuOpen && millis() - lastDraw > 1000);
    if (uiDirty || due) {
      lastDraw = millis();
      lastClockKey = clockKey;
      drawScreen();
    }
  }
  delay(netActive() || uiState == ST_UNLOCKED ? 2 : 10);
}

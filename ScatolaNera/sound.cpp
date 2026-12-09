// sound.cpp - vedi sound.h
#ifndef TF_LITE_STATIC_MEMORY
#define TF_LITE_STATIC_MEMORY        // come la libreria precompilata nel core (esp-tflite-micro)
#endif
#include "sound.h"
#include <math.h>
#include <MD5Builder.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include <stdio.h>
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"
#include "sound_tables.h"
#include "diag.h"

static_assert(SOUND_GROUPS <= SOUND_MAX_GROUPS, "troppi gruppi");

// ---------------- parametri (da tarare con le prove) ----------------
#define WIN_SAMPLES  15600           // 96 finestre da 25 ms ogni 10 ms = 0,975 s
#define FRAMES       96
#define FRAME_LEN    400
#define HOP          160
#define FFT_N        512
#define RING_N       32768           // 2,05 s di audio mono (potenza di 2)
#define PRE_SAMPLES  8000            // si classifica 0,5 s dopo l'inizio dell'evento
#define NEXT_SAMPLES 32000           // poi una finestra ogni 2 s finche' dura
#define EV_ON_DB     8.0f            // inizio: sopra il fondo di tanto...
#define EV_MIN_DB    42.0f           // ...e comunque sopra questo livello (dB stimati)
#define EV_OFF_DB    4.0f            // fine: sotto fondo + 4 dB per 0,6 s
#define EV_QUIET_BLK 19
#define EV_MAX_S     300             // un evento lungo si chiude comunque ogni 5 minuti
#define SCORE_MIN    0.30f           // confidenza minima per contare un suono
#define TARGET_RMS   0.05f           // normalizzazione della finestra (-26 dBFS)...
#define MAX_GAIN     40.0f           // ...con un guadagno massimo
#define ARENA_SIZE   (1024 * 1024)   // ~250 KB bastano su PC; il resto per i buffer di ESP-NN

// ---------------- modello nella flash ----------------
struct __attribute__((packed)) ModelHeader {
  char magic[4];                     // "BBSM"
  uint32_t fmt, version, tflOff, tflSize, denseOff, nClasses, nEmb;
  float inScale; int32_t inZero;
  float embScale; int32_t embZero;
  uint8_t md5[16];                   // dei byte dopo l'intestazione
};
#define HEADER_SIZE 4096

static volatile ModelState mstate = MODEL_NONE;
static const esp_partition_t *part = nullptr;
static esp_partition_mmap_handle_t mapHandle;
static bool mapped = false;
static const uint8_t *blob = nullptr;
static ModelHeader hdr;
static const int8_t *denseW = nullptr;
static const float *denseS = nullptr, *denseB = nullptr;

static uint8_t *arena = nullptr;
static tflite::MicroMutableOpResolver<4> *resolver = nullptr;
static tflite::MicroInterpreter *interp = nullptr;
static TaskHandle_t clsTask = nullptr;
static volatile bool suspended = false;

// ---------------- messaggi di TFLite Micro ----------------
// La libreria scrive gli errori con printf/ESP_LOG sulla console dell'IDF, che con l'USB CDC
// di Arduino non si vede: durante il caricamento (e nel task del classificatore) lo stdout va
// in questo buffer, che si mostra a schermo e sulla seriale.
static char tflmMsg[200];
static size_t tflmLen = 0;
static FILE *capFile = nullptr;

static ssize_t capWrite(void *, const char *buf, size_t n) {
  for (size_t i = 0; i < n && tflmLen < sizeof(tflmMsg) - 1; i++) {
    char c = buf[i];
    if (c == '\r') continue;
    if (c == '\n') c = ' ';
    if (c == ' ' && (tflmLen == 0 || tflmMsg[tflmLen - 1] == ' ')) continue;
    tflmMsg[tflmLen++] = c;
  }
  tflmMsg[tflmLen] = 0;
  return n;
}

static int capVprintf(const char *fmt, va_list ap) {
  char t[160];
  int n = vsnprintf(t, sizeof(t), fmt, ap);
  if (n > 0) capWrite(nullptr, t, strnlen(t, sizeof(t)));
  return n;
}

static FILE *capStream() {
  if (!capFile) {
    cookie_io_functions_t fn = {nullptr, capWrite, nullptr, nullptr};
    capFile = fopencookie(nullptr, "w", fn);
    if (capFile) setvbuf(capFile, nullptr, _IONBF, 0);
  }
  return capFile;
}

static void tflmNote(const char *what) {       // la fase che e' fallita, prima del messaggio
  tflmLen = 0;
  tflmMsg[0] = 0;
  capWrite(nullptr, what, strlen(what));
  capWrite(nullptr, ": ", 2);
}

// ---------------- buffer e rivelatore (task audio) ----------------
static int16_t *ring = nullptr;      // PSRAM
static int16_t *win = nullptr;       // finestra copiata per il classificatore
static volatile uint32_t written = 0;     // campioni scritti nel buffer dall'avvio
static float floorDb = 0, chanL = 0, chanR = 0;
static bool floorInit = false;

struct Accum { float best; int16_t cls; };
static bool evActive = false, evClosing = false;
static uint32_t evStartMs, evNextAt;
static time_t evStart;
static float evPeak;
static int evQuiet, evWindows;
static Accum acc[SOUND_GROUPS];

// risultato del classificatore, raccolto dal task audio
static volatile bool clsBusy = false, resReady = false, wantFast = false;
static volatile int16_t resCls = -1;
static volatile float resScore = 0;
static int16_t resTopCls[SOUND_GROUPS];
static float resTop[SOUND_GROUPS];
static volatile uint32_t lastMs = 0, nWindows = 0, nErrors = 0;

static QueueHandle_t evQueue = nullptr;

// ---------------- FFT reale da 512 punti (radix 2) ----------------
static float twr[FFT_N / 2], twi[FFT_N / 2], hann[FRAME_LEN];
static uint16_t bitrev[FFT_N];

static void fftInit() {
  for (int i = 0; i < FFT_N / 2; i++) {
    twr[i] = cosf(2.0f * (float)M_PI * i / FFT_N);
    twi[i] = -sinf(2.0f * (float)M_PI * i / FFT_N);
  }
  for (int i = 0; i < FRAME_LEN; i++) hann[i] = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * i / FRAME_LEN);   // periodica, come TF
  int bits = 9;
  for (int i = 0; i < FFT_N; i++) {
    int r = 0;
    for (int b = 0; b < bits; b++) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
    bitrev[i] = r;
  }
}

static void fft(float *re, float *im) {
  for (int i = 0; i < FFT_N; i++) {
    int j = bitrev[i];
    if (j > i) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
  }
  for (int len = 2; len <= FFT_N; len <<= 1) {
    int half = len >> 1, step = FFT_N / len;
    for (int i = 0; i < FFT_N; i += len)
      for (int k = 0; k < half; k++) {
        float wr = twr[k * step], wi = twi[k * step];
        int a = i + k, b = a + half;
        float xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
        re[b] = re[a] - xr; im[b] = im[a] - xi;
        re[a] += xr; im[a] += xi;
      }
  }
}

// log-mel come YAMNet (features.py): |STFT| -> mel -> log(x + 0.001), quantizzato in ingresso
static void features(int8_t *in, float gain) {
  static float re[FFT_N], im[FFT_N];
  float inv = 1.0f / hdr.inScale;
  for (int f = 0; f < FRAMES; f++) {
    const int16_t *x = win + f * HOP;
    for (int i = 0; i < FFT_N; i++) {
      re[i] = i < FRAME_LEN ? x[i] * (gain / 32768.0f) * hann[i] : 0.0f;
      im[i] = 0.0f;
    }
    fft(re, im);
    float mel[MEL_BANDS] = {0};
    for (int k = 0; k < MEL_BINS; k++) {
      uint8_t b = MEL_LO[k];
      if (b == 255) continue;
      float m = sqrtf(re[k] * re[k] + im[k] * im[k]);
      mel[b] += m * MEL_W0[k];
      if (b + 1 < MEL_BANDS) mel[b + 1] += m * MEL_W1[k];
    }
    for (int b = 0; b < MEL_BANDS; b++) {
      int q = (int)lrintf(logf(mel[b] + 0.001f) * inv) + hdr.inZero;
      in[f * MEL_BANDS + b] = (int8_t)(q < -128 ? -128 : q > 127 ? 127 : q);
    }
  }
}

// ultimo strato in C: logit = scala * sum(w * (e - zero)) + bias; per gruppo la classe migliore
static void classify(const int8_t *emb) {
  for (int g = 0; g < SOUND_GROUPS; g++) { resTop[g] = 0; resTopCls[g] = -1; }
  int n = hdr.nEmb, best = -1;
  float bestS = 0;
  for (int c = 0; c < (int)hdr.nClasses; c++) {
    int g = CLASS_GROUP[c];
    if (g == 0) continue;                    // ambienti, rumore, silenzio: ignorati
    const int8_t *w = denseW + (size_t)c * n;
    int32_t acc32 = 0;
    for (int j = 0; j < n; j++) acc32 += (int32_t)w[j] * ((int32_t)emb[j] - hdr.embZero);
    float logit = acc32 * hdr.embScale * denseS[c] + denseB[c];
    float p = 1.0f / (1.0f + expf(-logit));
    if (p > resTop[g]) { resTop[g] = p; resTopCls[g] = c; }
    if (p > bestS) { bestS = p; best = c; }
  }
  resCls = best;
  resScore = bestS;
}

static void classifierTask(void *) {
  if (capStream()) stdout = capFile;     // gli errori di Invoke() finiscono in tflmMsg
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (suspended || mstate != MODEL_OK) { clsBusy = false; continue; }
    wantFast = true;
    for (int i = 0; i < 20 && getCpuFrequencyMhz() < 240; i++) vTaskDelay(pdMS_TO_TICKS(5));
    uint32_t t0 = millis();
    // normalizzazione: i suoni lontani hanno valori log-mel troppo bassi per il modello
    double e = 0;
    for (int i = 0; i < WIN_SAMPLES; i++) e += (double)win[i] * win[i];
    float rms = sqrtf((float)(e / WIN_SAMPLES)) / 32768.0f;
    float gain = rms > 1e-6f ? TARGET_RMS / rms : MAX_GAIN;
    if (gain > MAX_GAIN) gain = MAX_GAIN;
    if (gain < 1.0f) gain = 1.0f;
    TfLiteTensor *in = interp->input(0);
    features(in->data.int8, gain);
    tflmNote("Invoke");
    if (interp->Invoke() == kTfLiteOk) {
      tflmLen = 0;
      tflmMsg[0] = 0;
      classify(interp->output(0)->data.int8);
      nWindows = nWindows + 1;
      resReady = true;
    } else nErrors = nErrors + 1;
    lastMs = millis() - t0;
    wantFast = false;
    clsBusy = false;
  }
}

// ---------------- eventi ----------------
static void evReset() {
  for (int g = 0; g < SOUND_GROUPS; g++) { acc[g].best = 0; acc[g].cls = -1; }
  evWindows = 0;
}

static void evMerge() {
  for (int g = 1; g < SOUND_GROUPS; g++)
    if (resTop[g] > acc[g].best) { acc[g].best = resTop[g]; acc[g].cls = resTopCls[g]; }
  evWindows++;
}

// fine evento: i gruppi sopra la soglia, al massimo 3, dal piu' sicuro
static void evClose() {
  uint16_t dur = (millis() - evStartMs) / 1000;
  for (int k = 0; k < 3; k++) {
    int bg = -1;
    for (int g = 1; g < SOUND_GROUPS; g++)
      if (acc[g].best >= SCORE_MIN && (bg < 0 || acc[g].best > acc[bg].best)) bg = g;
    if (bg < 0) break;
    SoundEvent ev = {evStart, dur, (uint8_t)bg, acc[bg].cls, acc[bg].best, evPeak};
    xQueueSend(evQueue, &ev, 0);
    acc[bg].best = 0;
  }
  evActive = evClosing = false;
}

static void startWindow() {
  uint32_t end = written;
  for (int i = 0; i < WIN_SAMPLES; i++) win[i] = ring[(end - WIN_SAMPLES + i) & (RING_N - 1)];
  clsBusy = true;
  xTaskNotifyGive(clsTask);
}

void soundFeed(const int16_t *stereo, int frames, float db) {
  if (!ring) return;
  // canale: quello piu' forte in media (i due microfoni possono avere livelli diversi)
  double sl = 0, sr = 0;
  for (int i = 0; i < frames; i++) { sl += abs(stereo[2 * i]); sr += abs(stereo[2 * i + 1]); }
  chanL = chanL * 0.99f + (float)sl * 0.01f;
  chanR = chanR * 0.99f + (float)sr * 0.01f;
  int ch = chanR > chanL ? 1 : 0;
  uint32_t w = written;
  for (int i = 0; i < frames; i++) ring[(w + i) & (RING_N - 1)] = stereo[2 * i + ch];
  written = w + frames;

  // fondo: scende in fretta, sale piano (circa 10 s)
  if (!floorInit) { floorDb = db; floorInit = true; }
  floorDb += (db - floorDb) * (db < floorDb ? 0.2f : 0.003f);

  if (resReady) { resReady = false; if (evActive) evMerge(); }
  if (mstate != MODEL_OK || suspended) { evActive = false; return; }

  if (!evActive) {
    if (db > floorDb + EV_ON_DB && db > EV_MIN_DB && !clsBusy) {
      evActive = true;
      evClosing = false;
      evStartMs = millis();
      evStart = time(nullptr) > 1735689600 ? time(nullptr) : 0;
      evPeak = db;
      evQuiet = 0;
      evNextAt = written + PRE_SAMPLES;
      evReset();
    }
    return;
  }
  if (db > evPeak) evPeak = db;
  if (evClosing) {
    if (!clsBusy) {
      if (resReady) { resReady = false; evMerge(); }   // l'ultimo risultato, arrivato adesso
      evClose();
    }
    return;
  }
  evQuiet = db > floorDb + EV_OFF_DB ? 0 : evQuiet + 1;
  if ((int32_t)(written - evNextAt) >= 0 && !clsBusy) {
    startWindow();
    evNextAt = written + NEXT_SAMPLES;
  }
  bool ended = evQuiet >= EV_QUIET_BLK || millis() - evStartMs > EV_MAX_S * 1000UL;
  if (ended) {
    if (evWindows == 0 && !clsBusy) startWindow();   // evento breve: almeno una finestra
    evClosing = true;
  }
}

// ---------------- modello ----------------
static void unmap() {
  if (interp) { delete interp; interp = nullptr; }
  if (mapped) { esp_partition_munmap(mapHandle); mapped = false; }
  blob = nullptr;
}

static ModelState loadModel() {
  unmap();
  if (!part) return MODEL_NONE;
  if (esp_partition_read(part, 0, &hdr, sizeof(hdr)) != ESP_OK) return MODEL_NONE;
  if (memcmp(hdr.magic, "BBSM", 4) != 0 || hdr.fmt != 1) return MODEL_NONE;
  if (hdr.version != MODEL_VER) return MODEL_OLD;
  uint32_t total = hdr.denseOff + hdr.nClasses * hdr.nEmb + 2 * 4 * hdr.nClasses;
  if (hdr.nClasses != SOUND_CLASSES || hdr.nEmb != 1024 || total > part->size) return MODEL_BAD;
  uint32_t mapSize = (total + 0xFFFF) & ~0xFFFF;
  const void *p;
  if (esp_partition_mmap(part, 0, mapSize, ESP_PARTITION_MMAP_DATA, &p, &mapHandle) != ESP_OK) return MODEL_BAD;
  mapped = true;
  blob = (const uint8_t *)p;
  MD5Builder md5;
  md5.begin();
  md5.add(blob + HEADER_SIZE, total - HEADER_SIZE);
  md5.calculate();
  uint8_t got[16];
  md5.getBytes(got);
  if (memcmp(got, hdr.md5, 16) != 0) { unmap(); return MODEL_BAD; }
  denseW = (const int8_t *)(blob + hdr.denseOff);
  denseS = (const float *)(blob + hdr.denseOff + hdr.nClasses * hdr.nEmb);
  denseB = denseS + hdr.nClasses;
  if (!arena) arena = (uint8_t *)heap_caps_aligned_alloc(16, ARENA_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!arena) { unmap(); return MODEL_NO_MEMORY; }
  if (!resolver) {
    resolver = new tflite::MicroMutableOpResolver<4>();
    resolver->AddConv2D();
    resolver->AddDepthwiseConv2D();
    resolver->AddMean();
    resolver->AddReshape();
  }
  const tflite::Model *model = tflite::GetModel(blob + hdr.tflOff);
  if (model->version() != TFLITE_SCHEMA_VERSION) {
    char t[48];
    snprintf(t, sizeof(t), "schema %lu invece di %d", (unsigned long)model->version(), TFLITE_SCHEMA_VERSION);
    tflmNote(t);
    unmap();
    return MODEL_TFLM_ERROR;
  }
  // stdout ed ESP_LOG nel buffer finche' si prepara l'interprete
  FILE *oldOut = stdout;
  vprintf_like_t oldLog = esp_log_set_vprintf(capVprintf);
  if (capStream()) stdout = capFile;
  tflmNote("interprete");
  interp = new tflite::MicroInterpreter(model, *resolver, arena, ARENA_SIZE);
  TfLiteStatus st = interp->initialization_status();
  if (st == kTfLiteOk) { tflmNote("AllocateTensors"); st = interp->AllocateTensors(); }
  stdout = oldOut;
  esp_log_set_vprintf(oldLog);
  if (st != kTfLiteOk) {
    dlog("[suoni] TFLite Micro: %s\n", tflmMsg);
    unmap();
    return MODEL_TFLM_ERROR;
  }
  TfLiteTensor *in = interp->input(0);
  TfLiteTensor *out = interp->output(0);
  bool inOk = in->type == kTfLiteInt8 && in->bytes == FRAMES * MEL_BANDS;
  bool outOk = out->type == kTfLiteInt8 && out->bytes == 1024;
  dlog("[suoni] ingresso tipo %d %u byte, uscita tipo %d %u byte, arena usata %u byte\n", (int)in->type,
                (unsigned)in->bytes, (int)out->type, (unsigned)out->bytes, (unsigned)interp->arena_used_bytes());
  if (!inOk || !outOk) {
    char t[80];
    snprintf(t, sizeof(t), "tensori: in %d/%u, out %d/%u", (int)in->type, (unsigned)in->bytes, (int)out->type, (unsigned)out->bytes);
    tflmNote(t);
    unmap();
    return MODEL_TFLM_ERROR;
  }
  tflmLen = 0;
  tflmMsg[0] = 0;
  dlog("[suoni] modello v%lu: %lu byte, arena usata %u byte\n", (unsigned long)hdr.version,
                (unsigned long)total, (unsigned)interp->arena_used_bytes());
  return MODEL_OK;
}

bool soundBegin() {
  fftInit();
  evQueue = xQueueCreate(16, sizeof(SoundEvent));
  ring = (int16_t *)heap_caps_calloc(RING_N, sizeof(int16_t), MALLOC_CAP_SPIRAM);
  win = (int16_t *)heap_caps_malloc(WIN_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
  if (!ring || !win) { mstate = MODEL_NO_MEMORY; return false; }
  part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "ffat");
  mstate = loadModel();
  // core 0 con l'audio, ma priorita' piu' bassa: la lettura I2S non si ferma mai
  xTaskCreatePinnedToCore(classifierTask, "suoni", 12288, nullptr, 2, &clsTask, 0);
  return mstate == MODEL_OK;
}

ModelState soundModelState() { return mstate; }
const char *soundModelDetail() { return tflmMsg; }
uint32_t soundErrors() { return nErrors; }

const char *soundModelText() {
  switch (mstate) {
    case MODEL_OK:         return "modello pronto";
    case MODEL_OLD:        return "modello da aggiornare";
    case MODEL_BAD:        return "modello rovinato";
    case MODEL_NO_MEMORY:  return "memoria insufficiente";
    case MODEL_TFLM_ERROR: return "errore TFLite Micro";
    default:               return "modello mancante";
  }
}

bool soundTakeEvent(SoundEvent *e) { return evQueue && xQueueReceive(evQueue, e, 0) == pdTRUE; }
bool soundWantFast() { return wantFast; }
uint32_t soundLastMs() { return lastMs; }
uint32_t soundWindows() { return nWindows; }
int soundGroupCount() { return SOUND_GROUPS; }
const char *soundGroupName(int g) { return g >= 0 && g < SOUND_GROUPS ? GROUP_NAME[g] : "?"; }
const char *soundClassName(int c) { return c >= 0 && c < SOUND_CLASSES ? CLASS_NAME[c] : "?"; }
int soundClassByName(const char *name) {
  for (int c = 0; c < SOUND_CLASSES; c++) if (!strcmp(CLASS_NAME[c], name)) return c;
  return -1;
}

int soundGroupByName(const char *name) {
  for (int g = 1; g < SOUND_GROUPS; g++) if (!strcmp(GROUP_NAME[g], name)) return g;
  return -1;
}

const esp_partition_t *soundPartition() { return part; }

void soundSuspend() {
  suspended = true;
  for (int i = 0; i < 300 && clsBusy; i++) delay(10);   // aspetta il calcolo in corso
  unmap();
  mstate = MODEL_NONE;
}

bool soundResume() {
  mstate = loadModel();
  suspended = false;
  return mstate == MODEL_OK;
}

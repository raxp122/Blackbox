// diag.cpp - vedi diag.h
#include "diag.h"
#include <stdarg.h>
#include <time.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "sdkconfig.h"
#if defined(CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH) && defined(CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF)
#include "esp_core_dump.h"
#define HAVE_COREDUMP 1
#endif

extern const char *fwVersionStr();       // dallo sketch

#define RING_SIZE 8192
static char *ring = nullptr;              // PSRAM se c'e'
static size_t ringHead = 0, ringLen = 0, cap = 0;
static portMUX_TYPE ringMux = portMUX_INITIALIZER_UNLOCKED;
static void (*statusFn)(String &) = nullptr;

void diagBegin() {
  if (ring) return;
  ring = (char *)heap_caps_malloc(RING_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  cap = RING_SIZE;
  if (!ring) { ring = (char *)malloc(2048); cap = 2048; }
  if (!ring) cap = 0;
}

void dlog(const char *fmt, ...) {
  char buf[200];
  int n = 0;
  time_t now = time(nullptr);
  if (now > 1700000000) {
    struct tm t;
    localtime_r(&now, &t);
    n = snprintf(buf, sizeof(buf), "%02d:%02d:%02d ", t.tm_hour, t.tm_min, t.tm_sec);
  } else n = snprintf(buf, sizeof(buf), "+%lus ", (unsigned long)(millis() / 1000));
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf + n, sizeof(buf) - n, fmt, ap);
  va_end(ap);
  size_t len = strlen(buf);
  if (len && buf[len - 1] != '\n' && len < sizeof(buf) - 1) { buf[len++] = '\n'; buf[len] = 0; }
  Serial.print(buf + n);                  // la seriale senza l'ora, come prima
  if (!ring) return;
  portENTER_CRITICAL(&ringMux);
  for (size_t i = 0; i < len; i++) {
    ring[(ringHead + ringLen) % cap] = buf[i];
    if (ringLen < cap) ringLen++;
    else ringHead = (ringHead + 1) % cap;
  }
  portEXIT_CRITICAL(&ringMux);
}

String diagLog(size_t maxChars) {
  String s;
  if (!ring) return s;
  char *tmp = (char *)heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!tmp) tmp = (char *)malloc(cap + 1);
  if (!tmp) return s;
  size_t len;
  portENTER_CRITICAL(&ringMux);
  len = ringLen;
  for (size_t i = 0; i < len; i++) tmp[i] = ring[(ringHead + i) % cap];
  portEXIT_CRITICAL(&ringMux);
  tmp[len] = 0;
  const char *start = tmp;
  if (maxChars && len > maxChars) {       // la coda, da inizio riga
    start = tmp + len - maxChars;
    const char *nl = strchr(start, '\n');
    if (nl && nl[1]) start = nl + 1;
  }
  s = start;
  free(tmp);
  return s;
}

const char *diagResetText() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:   return "accensione";
    case ESP_RST_SW:        return "riavvio software (aggiornamento?)";
    case ESP_RST_PANIC:     return "CRASH (panic)";
    case ESP_RST_INT_WDT:   return "watchdog (interrupt)";
    case ESP_RST_TASK_WDT:  return "watchdog (task)";
    case ESP_RST_WDT:       return "watchdog";
    case ESP_RST_BROWNOUT:  return "tensione bassa (brownout)";
    case ESP_RST_DEEPSLEEP: return "risveglio";
    case ESP_RST_EXT:       return "reset esterno";
    case ESP_RST_USB:       return "reset da USB";
    default:                return "altro";
  }
}

String diagCrash() {
#ifdef HAVE_COREDUMP
  if (esp_core_dump_image_check() != ESP_OK) return "";
  esp_core_dump_summary_t *s = (esp_core_dump_summary_t *)malloc(sizeof(esp_core_dump_summary_t));
  if (!s) return "";
  String out;
  if (esp_core_dump_get_summary(s) == ESP_OK) {
    char t[64];
    snprintf(t, sizeof(t), "task %s pc 0x%08lx elf %.8s\nbt", s->exc_task, (unsigned long)s->exc_pc,
             (const char *)s->app_elf_sha256);
    out = t;
    for (uint32_t i = 0; i < s->exc_bt_info.depth && i < 16; i++) {
      snprintf(t, sizeof(t), " 0x%08lx", (unsigned long)s->exc_bt_info.bt[i]);
      out += t;
    }
    if (s->exc_bt_info.corrupted) out += " (corrotto)";
  }
  free(s);
  return out;
#else
  return "";
#endif
}

void diagSetStatus(void (*fn)(String &)) { statusFn = fn; }

String diagRecord(size_t logChars) {
  String r = "Blackbox ";
  r += fwVersionStr();
  r += " - avvio: ";
  r += diagResetText();
  r += "\n";
  if (statusFn) statusFn(r);
  char t[96];
  snprintf(t, sizeof(t), "heap %u KB (min %u), PSRAM %u KB, acceso da %lu min\n",
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), (unsigned long)(millis() / 60000));
  r += t;
  String c = diagCrash();
  if (c.length()) { r += "core dump: "; r += c; r += "\n"; }
#ifndef HAVE_COREDUMP
  r += "core dump: non attivo nel core\n";
#endif
  if (logChars) { r += "--- log\n"; r += diagLog(logChars); }
  return r;
}

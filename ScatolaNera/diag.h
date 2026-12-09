// diag.h - diagnostica da condividere: log recente in RAM, motivo dell'ultimo riavvio, crash
// salvato dal core dump, e il "record" (testo breve) che va nel QR delle impostazioni o nella
// pagina servita dalla scheda in modalita' rete. Mai audio: solo i messaggi del firmware.
#pragma once
#include <Arduino.h>

#define DIAG_PAGE_URL "https://raxp122.github.io/Blackbox/diag.html"

void diagBegin();                         // all'avvio, dopo Serial.begin
// come Serial.printf, e in piu' nel log in RAM (ultimi ~8 KB, con l'ora o i secondi dall'avvio)
void dlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
String diagLog(size_t maxChars = 0);      // il log in RAM (0 = tutto), dal piu' vecchio
const char *diagResetText();              // "accensione", "crash", "watchdog", ...
String diagCrash();                       // riassunto del core dump in flash ("" se non c'e')

// stato attuale per il record (righe "chiave: valore"), lo scrive lo sketch
void diagSetStatus(void (*fn)(String &out));
String diagRecord(size_t logChars);       // intestazione + stato + crash + coda del log

// qr.h - codici QR sullo schermo (generatore qrcode dell'IDF, incluso nel core Arduino).
// qrPages*: un testo lungo diviso in piu' codici, ognuno un link alla pagina del sito che lo
// mostra come testo da copiare (come le "info" di AmuletOS): il testo sta nel frammento (#...),
// che il browser non manda a nessun server. '+' = spazio, '!' = a capo, il resto %XX.
#pragma once
#include <Arduino.h>

bool qrDraw(const char *text, int cx, int cy, int maxPx);   // false se il testo non ci sta

void qrPagesOpen(const char *title, const String &text, const char *url);
void qrPagesDraw();
bool qrPagesTap();            // prossimo codice; false dopo l'ultimo (si chiude)

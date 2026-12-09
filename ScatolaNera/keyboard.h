// keyboard.h - tastiera QWERTY dentro il cerchio (righe piu' strette verso il basso).
// Portata da AmuletOS (main/apps/keyboard.c): stessa geometria e stesse pagine abc / 123 / #+=.
// Tocca un tasto; scorri a sinistra = cancella; scorri a destra o BOOT = annulla.
#pragma once
#include "touch.h"

enum KbResult { KB_BUSY, KB_DONE, KB_CANCEL };

void kbOpen(const char *title, const char *initial, int maxlen);
void kbDraw();                       // disegna tutta la tastiera (poi present())
KbResult kbTouch(const TouchEvent &e);
bool kbNeedsRedraw();                // un tasto evidenziato da spegnere, o testo cambiato
const char *kbText();

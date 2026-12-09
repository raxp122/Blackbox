// netui.h - schermate della modalita' rete, tutte sul dispositivo (touch):
//   stato (rete di casa, aggiornamenti) -> lista reti -> tastiera per la password.
// BOOT breve: indietro (o "installa" sulla schermata di stato); PWR breve: esci.
#pragma once
#include "touch.h"

void netUiEnter();                    // all'ingresso in modalita' rete
void netUiDraw();
bool netUiNeedsRedraw();              // qualcosa e' cambiato (o e' passato 1 s sullo stato)
void netUiTouch(const TouchEvent &e);
void netUiBoot();                     // BOOT breve

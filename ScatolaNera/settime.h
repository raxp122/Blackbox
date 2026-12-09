// settime.h - ora e data a mano dal touch (menu > "Ora e data"): si tocca un campo,
// poi "-" / "+" (scorrendo su o giu' il campo cambia di 10). "Salva" scrive l'ora di
// sistema e l'RTC; l'NTP automatico la corregge appena trova la rete di casa.
#pragma once
#include "touch.h"

enum SetTimeResult { TS_BUSY, TS_SAVED, TS_CANCEL };

void stOpen();                             // parte dall'ora attuale (o da 1/1/2026 00:00)
void stDraw();
SetTimeResult stTouch(const TouchEvent &e);

// web.h - pagina servita dalla scheda in modalita' rete (solo mentre e' collegata alla rete di
// casa): diagnostica, log recente e i file CSV della microSD, in sola lettura. Niente audio.
#pragma once
#include <Arduino.h>

void webStart();              // dopo il collegamento (modalita' rete)
void webStop();
void webLoop();
bool webRunning();

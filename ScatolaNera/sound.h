// sound.h - riconoscimento dei suoni sulla scheda (YAMNet int8 con TFLite Micro).
//
// Due stadi, per la batteria:
//   1. rivelatore sempre acceso (nel task audio): livello di ogni blocco da 32 ms contro il
//      fondo che si adatta; gli ultimi 2 s di audio stanno in un buffer circolare in RAM
//      (mai sulla microSD, mai fuori dalla scheda);
//   2. quando parte un evento, il classificatore analizza 0,975 s (0,46 s prima dell'inizio e
//      0,5 s dopo), poi una finestra ogni 2 s finche' l'evento dura. La CPU va a 240 MHz solo
//      durante il calcolo.
// A evento finito escono fino a 3 gruppi (voce, cane, musica...) con la confidenza migliore.
//
// Il modello (blackbox-model.bin della release, ~4 MB) sta nella partizione "ffat", usata come
// memoria grezza e letta direttamente dalla flash: lo scarica la modalita' rete o lo scrive
// l'installer web. Intestazione da 4096 byte (tools/yamnet/build_model.py), poi il .tflite
// (ingresso 96x64 log-mel int8, uscita 1024 embedding) e l'ultimo strato 1024 -> 521 in int8.
#pragma once
#include <Arduino.h>
#include <time.h>
#include "esp_partition.h"

#define MODEL_VER 1                  // versione del modello che il firmware si aspetta
#define SOUND_MAX_GROUPS 40          // gruppi al massimo (sound_tables.h ne ha SOUND_GROUPS)

enum ModelState { MODEL_NONE, MODEL_OLD, MODEL_BAD, MODEL_OK, MODEL_NO_MEMORY, MODEL_TFLM_ERROR };

struct SoundEvent {
  time_t start;                      // inizio (0 se l'ora non e' valida)
  uint16_t durS;                     // durata in secondi
  uint8_t group;                     // gruppo (sound_tables.h)
  int16_t cls;                       // classe AudioSet migliore del gruppo
  float score;                       // confidenza 0-1
  float peakDb;
};

bool soundBegin();                   // all'avvio: modello dalla flash, TFLite Micro, task
ModelState soundModelState();
const char *soundModelText();        // stato in breve per lo schermo
const char *soundModelDetail();      // ultimo messaggio di TFLite Micro (vuoto se tutto bene)
uint32_t soundErrors();              // Invoke() non riusciti dall'avvio

// dal task audio, per ogni blocco: campioni stereo (L, R alternati) e livello in dB
void soundFeed(const int16_t *stereo, int frames, float db);

bool soundTakeEvent(SoundEvent *e);  // dal loop: eventi finiti, da scrivere nel log
bool soundWantFast();                // il classificatore vuole la CPU a 240 MHz
uint32_t soundLastMs();              // durata dell'ultimo calcolo (ms), 0 = mai
uint32_t soundWindows();             // finestre analizzate dall'avvio
const char *soundGroupName(int g);
const char *soundClassName(int c);
int soundGroupCount();
int soundGroupByName(const char *name);   // -1 se non c'e'
int soundClassByName(const char *name);   // -1 se non c'e'

// download del modello (modalita' rete): si ferma il classificatore e si libera la flash
const esp_partition_t *soundPartition();
void soundSuspend();
bool soundResume();                  // rilegge il modello; true se e' valido

// touch.h - touch CST9217 letto a polling (I2C 0x5A) e gesti semplici.
// Logica ripresa da AmuletOS (main/input.c); si usa solo dove serve (tastiera, menu).
#pragma once
#include <Arduino.h>

enum TouchEv { TE_NONE, TE_TAP, TE_SWIPE_LEFT, TE_SWIPE_RIGHT, TE_SWIPE_UP, TE_SWIPE_DOWN };

struct TouchEvent {
  TouchEv type;
  int x, y;          // tocco: punto toccato; gesto: punto di partenza
};

bool touchBegin();                 // reset del controller e verifica che risponda (anche risveglio)
bool touchSleep();                 // controller in sleep fino al prossimo touchBegin()
TouchEvent touchPoll();            // da chiamare ogni ~15 ms mentre il touch serve
bool touchDown();                  // dito appoggiato adesso
bool touchPos(int *x, int *y, int *sx, int *sy);   // dito appoggiato: punto attuale e di partenza

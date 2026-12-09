// ui.h - disegno condiviso tra lo sketch e le schermate in file separati
#pragma once
#include <Arduino.h>
#include "Arduino_GFX_Library.h"

#define SCR_C 233                    // centro dello schermo tondo 466x466

extern Arduino_GFX *gfx;
void present();                                              // invia il framebuffer al pannello
void centerText(const char *s, int y, uint8_t size, uint16_t color);
void textAt(int cx, int cy, const char *s, uint8_t size, uint16_t color);   // centrato su (cx, cy)
void button(int cx, int cy, int w, int h, const char *label, uint16_t bg, uint16_t fg);

// Tipi usati nelle firme delle funzioni dello sketch: devono stare in un header, perche' il
// preprocessore Arduino mette i prototipi automatici prima di qualunque tipo definito nel .ino.
enum UiState { ST_SCREEN_OFF, ST_CLOCK, ST_UNLOCKED };   // stati dello schermo
struct MenuBtn { int cy, w; };                            // pulsante del menu (centro y, larghezza)

// colori comuni
#define C_TEXT   RGB565(232, 230, 225)
#define C_DIM    RGB565(154, 151, 143)
#define C_FAINT  RGB565(110, 110, 120)
#define C_CARD   RGB565(34, 34, 42)
#define C_CARD_HI RGB565(80, 64, 32)
#define C_AMBER  RGB565(255, 181, 71)
#define C_VIOLET RGB565(157, 140, 255)
#define C_GREEN  RGB565(93, 211, 158)
#define C_RED    RGB565(255, 107, 89)

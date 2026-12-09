// net.h - "modalita' rete": hotspot con pagina di configurazione, collegamento alla rete di casa
// e aggiornamenti del firmware dalle release GitHub (OTA).
// Si accende solo su richiesta (tasto BOOT tenuto 2 s) e si spegne da sola dopo 10 minuti
// senza nessuno collegato all'hotspot: il resto del tempo la radio fa solo le scansioni.
#pragma once
#include <Arduino.h>

#define OTA_REPO      "raxp122/Blackbox"
#define NET_AP_IP     "192.168.4.1"
#define NET_IDLE_MS   (10UL * 60UL * 1000UL)

enum NetSta { LINK_NONE, LINK_CONNECTING, LINK_CONNECTED, LINK_FAILED };
enum OtaState { OTA_IDLE, OTA_CHECKING, OTA_UP_TO_DATE, OTA_AVAILABLE, OTA_DOWNLOADING, OTA_DONE, OTA_ERROR };

void netBegin(const char *fwVersion, void (*beforeRestart)());   // legge la rete salvata (NVS)
void netStart();               // hotspot + pagina + collegamento alla rete salvata
void netStop();                // torna al solo STA per le scansioni
void netLoop();                // da chiamare spesso dal loop(); si spegne da sola quando inattiva
bool netActive();
bool netHasSaved();            // c'e' una rete di casa salvata

const char *netApSsid();
const char *netApPass();
NetSta netSta();
const char *netStaSsid();
String netStaIp();
int netClients();

void otaCheck();
void otaInstall();             // solo se otaState() == OTA_AVAILABLE
OtaState otaState();
int otaProgress();
const char *otaLatest();
const char *otaError();
bool otaBusy();

int versionCompare(const char *a, const char *b);   // >0 se a e' piu' nuova di b

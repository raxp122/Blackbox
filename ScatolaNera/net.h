// net.h - "modalita' rete": collegamento alla rete di casa (scelta sullo schermo con lista e
// tastiera) e aggiornamenti del firmware dalle release GitHub (OTA).
// Si accende solo dalle impostazioni (tasto BOOT tenuto 2 s) e si spegne da sola dopo 10 minuti
// senza tocchi ne' tasti; l'NTP automatico la accende per meno di un minuto al giorno.
// Il resto del tempo la radio e' spenta (WIFI_OFF).
#pragma once
#include <Arduino.h>

#define OTA_REPO      "raxp122/Blackbox"
#define NET_IDLE_MS   (10UL * 60UL * 1000UL)

enum NetSta { LINK_NONE, LINK_CONNECTING, LINK_CONNECTED, LINK_FAILED };
enum OtaState { OTA_IDLE, OTA_CHECKING, OTA_UP_TO_DATE, OTA_AVAILABLE, OTA_DOWNLOADING, OTA_DONE, OTA_ERROR };
enum ModelDl { MDL_IDLE, MDL_DOWNLOADING, MDL_DONE, MDL_ERROR };   // modello dei suoni

void netBegin(const char *fwVersion, void (*beforeRestart)());   // legge la rete salvata (NVS)
void netStart();               // collegamento alla rete salvata (se c'e')
void netStop();                // scollega: restano solo le scansioni
void netLoop();                // da chiamare spesso dal loop(); si spegne da sola quando inattiva
bool netActive();
bool netHasSaved();            // c'e' almeno una rete salvata
int netSavedCount();           // reti salvate (al massimo 5, la prima e' l'ultima usata)
const char *netSavedSsid(int i);
bool netIsSaved(const char *ssid);
void netConnectSaved(int i);   // si collega senza chiedere la password
void netForget(int i);         // toglie la rete dall'elenco

NetSta netSta();
const char *netStaSsid();
String netStaIp();
bool netTakeNtpSync();         // true una volta dopo ogni sincronizzazione NTP
void netActivity();
// NTP automatico (fuori dalla modalita' rete): collegamento breve alla rete salvata
bool netSyncStart();           // false se non c'e' una rete salvata o la rete e' gia' in uso
bool netSyncBusy();
int netSyncLoop();             // 0 = in corso o ferma, 1 = ora arrivata, -1 = non riuscita            // un tocco o un tasto: rimanda lo spegnimento automatico

struct NetAp { char ssid[33]; int8_t rssi; bool open; };
void netScanStart();
bool netScanBusy();
int netScanResults(NetAp *out, int max);   // -1 = scansione in corso
void netSetWifi(const char *ssid, const char *pass);   // salva (NVS, in cima all'elenco) e si collega
const char *netSavedPass(const char *ssid);            // password salvata se e' la stessa rete

void otaCheck();
void otaInstall();             // solo se otaState() == OTA_AVAILABLE
OtaState otaState();
int otaProgress();
const char *otaLatest();
const char *otaError();
bool otaBusy();

// modello dei suoni (~4 MB nella partizione "ffat"): scaricato in automatico quando manca
void modelInstall();
ModelDl modelDlState();
int modelDlProgress();
const char *modelDlError();

int versionCompare(const char *a, const char *b);   // >0 se a e' piu' nuova di b

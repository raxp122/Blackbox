// web.cpp - vedi web.h
#include "web.h"
#include <WebServer.h>
#include <SD_MMC.h>
#include "diag.h"
#include "net.h"

extern const char *fwVersionStr();   // dallo sketch

static WebServer *srv = nullptr;

static String esc(const String &s) {
  String o;
  o.reserve(s.length() + 16);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '&') o += "&amp;"; else o += c;
  }
  return o;
}

static bool sdReady() { return SD_MMC.cardType() != CARD_NONE; }

// i file di una cartella, i piu' recenti (nome piu' alto) prima
static void listDir(String &h, const char *dir, int maxN) {
  File d = SD_MMC.open(dir);
  if (!d || !d.isDirectory()) return;
  String names[64];
  int n = 0;
  for (File f = d.openNextFile(); f && n < 64; f = d.openNextFile()) {
    if (!f.isDirectory()) {
      String nm = f.name();
      if (nm.endsWith(".csv") || nm.endsWith(".txt")) names[n++] = nm;
    }
    f.close();
  }
  d.close();
  for (int i = 1; i < n; i++)                       // ordine decrescente
    for (int j = i; j > 0 && names[j] > names[j - 1]; j--) { String t = names[j]; names[j] = names[j - 1]; names[j - 1] = t; }
  h += "<h2>";
  h += dir;
  h += "</h2><ul>";
  for (int i = 0; i < n && i < maxN; i++) {
    String p = String(dir) + (strcmp(dir, "/") ? "/" : "") + names[i];
    h += "<li><a href=\"/f?p=" + p + "\">" + names[i] + "</a></li>";
  }
  if (!n) h += "<li>vuota</li>";
  h += "</ul>";
}

static void handleRoot() {
  netActivity();
  String h;
  h.reserve(6000);
  h += "<!doctype html><html lang=it><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
       "<title>Scatola Nera</title><style>body{font:16px system-ui,sans-serif;max-width:720px;margin:auto;padding:12px;"
       "background:#121212;color:#eee}a{color:#9d8cff}pre{background:#1e1e1e;padding:10px;border-radius:10px;"
       "white-space:pre-wrap;word-break:break-all;font:13px ui-monospace,monospace}h2{font-size:1.05rem;margin:18px 0 6px}</style>"
       "<h1>Scatola Nera ";
  h += fwVersionStr();
  h += "</h1><p><a href=/record>record completo (testo)</a> &middot; <a href=/log>log recente</a></p><pre>";
  h += esc(diagRecord(0));
  h += "</pre><h2>log recente</h2><pre>";
  h += esc(diagLog(3000));
  h += "</pre>";
  if (sdReady()) {
    listDir(h, "/", 10);
    listDir(h, "/suoni", 30);
    listDir(h, "/giorni", 30);
  } else h += "<p>microSD assente</p>";
  h += "<p>Solo lettura. La pagina c'e' finche' la scheda e' in modalita' rete.</p></html>";
  srv->send(200, "text/html; charset=utf-8", h);
}

static void handleFile() {
  netActivity();
  String p = srv->arg("p");
  if (!p.startsWith("/") || p.indexOf("..") >= 0 || !(p.endsWith(".csv") || p.endsWith(".txt")) || !sdReady()) {
    srv->send(400, "text/plain", "file non valido");
    return;
  }
  File f = SD_MMC.open(p, FILE_READ);
  if (!f || f.isDirectory()) { srv->send(404, "text/plain", "non trovato"); return; }
  srv->streamFile(f, "text/plain; charset=utf-8");
  f.close();
}

void webStart() {
  if (srv) return;
  srv = new WebServer(80);
  srv->on("/", handleRoot);
  srv->on("/log", [] { srv->send(200, "text/plain; charset=utf-8", diagLog()); });
  srv->on("/record", [] { srv->send(200, "text/plain; charset=utf-8", diagRecord(8192)); });
  srv->on("/f", handleFile);
  srv->onNotFound([] { srv->send(404, "text/plain", "non trovato"); });
  srv->begin();
  dlog("[web] pagina attiva sulla porta 80\n");
}

void webStop() {
  if (!srv) return;
  srv->stop();
  delete srv;
  srv = nullptr;
}

void webLoop() { if (srv) srv->handleClient(); }
bool webRunning() { return srv != nullptr; }

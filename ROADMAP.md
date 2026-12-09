# Roadmap — Scatola Nera

**L'idea (rivista il 9/12/2026):** un orologio da taschino che riconosce i suoni intorno. Da
bloccato mostra solo ora, data e batteria. Da sbloccato mostra cosa ha sentito: ogni suono
riconosciuto (voce, cane, campanello, traffico, musica...) con quante volte e quando, e si scorre
facendo girare il dito lungo il bordo come una ghiera. Mai audio, mai trascrizioni: solo livelli,
etichette e conteggi. Il Wi-Fi serve solo per gli aggiornamenti e l'ora, dentro le impostazioni.

Decisioni prese:

| Tema | Scelta |
|---|---|
| Uso | Addosso di giorno, sulla scrivania / in carica la notte |
| Autonomia | **Una giornata (16 h)** a batteria (v0.3: ~9-10 h) |
| Funzione principale | **Riconoscimento dei suoni** con log e conteggi (sostituisce reti Wi-Fi e Bluetooth) |
| Wi-Fi | **Solo nelle impostazioni** (BOOT 2 s): aggiornamenti, ora; fino a 5 reti salvate senza reinserire la password. Spento il resto del tempo, a parte l'NTP automatico giornaliero |
| Reti Wi-Fi / BT incontrate | **Abbandonato** (serviva la radio accesa) |
| Orologio bloccato | Solo **ora (senza secondi), data e batteria**, ridisegno una volta al minuto, luminosità bassa, niente anelli |
| Anelli | Solo da **sbloccato** (decibel e batteria) |
| Ora | RTC + NTP (impostazioni e automatico una volta al giorno) + a mano dal touch |
| Giornate | Un file al giorno sulla microSD |
| Blocco automatico | 30 s senza tocchi (nelle impostazioni) |
| Batteria scarica | Spegnimento automatico sotto il 10%, in qualunque stato |
| Parlato | **Niente trascrizione** (non fattibile su questa scheda e contro le regole del progetto); al massimo "qualcuno parla" come etichetta |

## Gli stati di alimentazione

| Stato | Schermo | Touch | Wi-Fi | Cosa fa | Come ci si arriva |
|---|---|---|---|---|---|
| **Spento** | spento | spento | spento | solo l'RTC tiene l'ora | PWR lungo (2 s), o batteria < 10% |
| **Schermo spento** | spento | spento | spento | ascolta e registra | PWR breve da "orologio" |
| **Orologio (bloccato)** | luminosità bassa, ridisegno **1 volta al minuto** | spento | spento | ora, data, batteria (pixel shift) | PWR breve da "schermo spento"; BOOT da "sbloccato"; dopo 30 s senza tocchi |
| **Sbloccato** | luminosità normale | attivo | spento | anelli e suoni di oggi (ghiera dalla v0.10) | BOOT breve da "orologio" |
| **Impostazioni** | luminosità normale | attivo | solo in "Rete e aggiornamenti" | rete, aggiornamenti, ora, blocco, luminosità | BOOT tenuto 2 s |

Tasti: **PWR breve** = schermo spento ↔ orologio · **PWR lungo** = spegni · **BOOT breve** =
sblocca / blocca (nelle impostazioni: indietro) · **BOOT 2 s** = impostazioni.

## Come funziona l'ascolto (dalla v0.9)

Questa scheda non ha un microfono che si risveglia da solo con il rumore: l'ES7210 resta acceso
e l'ESP32-S3 non può dormire profondamente mentre ascolta. Il risparmio viene da due stadi:

1. **Rivelatore sempre acceso**, leggerissimo (quello di oggi: livello ogni 32 ms a 80 MHz) con
   gli ultimi 1-2 s di audio in un buffer circolare in RAM (mai su microSD).
2. Quando il livello sale sopra il fondo, la CPU va a 240 MHz e il **classificatore** analizza
   il buffer (così l'inizio del suono non si perde), poi torna a 80 MHz.

Classificatore: si parte da **YAMNet int8** (521 classi AudioSet, ~3,7 MB). Non entra nello slot
del firmware (3 MB): va in una partizione dati o sulla microSD e si carica nella PSRAM (8 MB).
Da misurare: tempo per finestra da 0,96 s (stima 0,3-0,5 s a 240 MHz con ESP-NN), consumo per
evento, qualità. Piano B: un modello piccolo con 20-30 classi scelte (decine di KB, va addestrato).

## Versioni

Ogni versione: una release su `main` (OTA), poi una prova sulla scheda.
I guadagni di batteria vanno **misurati**: le stime qui sono solo ordini di grandezza.

### v0.5 — Wi-Fi sul dispositivo ✅
- [x] Touch CST9217 e tastiera presi da AmuletOS; lista delle reti sullo schermo.
- [x] Via l'hotspot e la pagina sul telefono.
- [x] OTA da una release alla successiva (0.4.7 -> 0.5.11).
- [ ] Prova sulla scheda: orientamento del touch, tasti della tastiera, collegamento.

### v0.6 — Stati, tasti e ora vera ✅ (anticipata)
- [x] I quattro stati della tabella sopra, blocco automatico (30 s, nel menu), spegnimento sotto il 10%.
- [x] Menu da sbloccato (prima versione con pulsanti, poi il menu tondo): rete e aggiornamenti,
  blocco automatico, luminosità dell'orologio; impostazioni nell'NVS.
- [x] RTC PCF85063 letto all'avvio, ora italiana con l'ora legale; NTP in modalità rete che
  scrive l'RTC.
- [x] Colori della batteria (blu in carica, verde sfumato, giallo, rosso).
- [ ] Prova: l'RTC resta alimentato quando l'AXP2101 spegne tutto? (spegni, aspetta, riaccendi
  senza Wi-Fi: l'ora deve essere giusta).

### v0.7 — Giornate e risparmio energetico (obiettivo 16 h)
In due rilasci, così il risparmio si misura da solo con una prova notturna.

**0.7a — Giornate** (in corso)
- [x] NTP automatico una volta al giorno sulla rete salvata (collegamento breve, al massimo
  40 s; dopo un tentativo fallito riprova tra 3 ore; mai sotto il 20% senza USB). Ultima
  sincronizzazione nell'NVS (`ntp_last`).
- [x] Ora e data a mano dal touch (menu > "Ora e data"), scritte anche nell'RTC.
- [x] Un file al giorno: `/giorni/AAAA-MM-GG.csv`, una riga ogni 10 minuti di ora vera
  (`ora,db_medio,db_picco,reti_wifi,batt_pct,in_carica,min_schermo,minuti`); resta il log
  tecnico al minuto per la curva di scarica.
- [x] Touch (CST9217) in sleep fuori da "sbloccato" e dalla modalità rete; risveglio con il reset.
- [ ] Prova sulla scheda: il touch si risveglia ogni volta? Il file del giorno ha le righe giuste?

**0.7b — Risparmio** (le voci di `CLAUDE.md`, poi prova notturna)
- [x] GPS LC76G tenuto in reset (TCA9554 P7, come `board_gps_enable(false)` in AmuletOS).
- [x] Canali inutili dell'ES7210 spenti (MIC3/MIC4), con controllo del livello all'avvio.
- [x] Scansioni Wi-Fi ogni 10 minuti, allineate alle righe del file del giorno.
- [ ] Prova notturna con lo schermo spento: confronto con la v0.3 (circa 10%/h).
- 8 kHz: probabilmente no, il riconoscimento dei suoni (v0.9, YAMNet) vuole 16 kHz.
- Light sleep tra i blocchi audio: rimandato (difficile con l'I2S sempre acceso).

### v0.8 — Impostazioni e Wi-Fi spento
- [x] BOOT 2 s apre le impostazioni: rete e aggiornamenti, ora e data, blocco automatico,
  luminosità dell'orologio. Il tocco sullo schermo sbloccato resta libero per i suoni.
- [x] Fino a 5 reti salvate (NVS `n0..n4` / `p0..p4`, la v0.7 si migra da sola): ci si collega
  alla più forte tra quelle visibili, senza reinserire la password; elenco *Salvate* con "X"
  per dimenticarle.
- [x] Wi-Fi spento fuori dalle impostazioni: niente più scansioni né anello delle reti. L'NTP
  automatico giornaliero usa le reti salvate e poi rispegne la radio.
- [x] Orologio bloccato senza anelli: solo ora, data e batteria, una volta al minuto.
- [x] Anelli (decibel e batteria) solo da sbloccato.
- [ ] Prova: autonomia con il Wi-Fi spento (atteso un guadagno, da misurare).

### v0.9 — Riconoscimento dei suoni (log)
- [x] Modello nella partizione `ffat` (0x610000, letto in place), arena in PSRAM, TFLite Micro
  del core Arduino; costruito dalla CI e scaricato dalle impostazioni (o dall'installer web).
- [x] Log-mel 64 bande da 16 kHz come YAMNet; buffer circolare di 2 s in PSRAM.
- [x] Rivelatore di eventi (soglia adattiva sul fondo), classificazione solo sugli eventi.
- [x] Log sulla microSD: `/suoni/AAAA-MM-GG.csv` con ora, etichetta, confidenza, durata, picco;
  conteggi del giorno. Mai audio.
- [x] Le 521 classi AudioSet raggruppate in 35 etichette (`tools/yamnet/groups.py`).
- [x] Schermata provvisoria "Suoni di oggi" da sbloccato (un tocco: dettagli).
- [ ] Misure sulla scheda: tempo di inferenza (mostrato a schermo), consumo per evento, falsi
  positivi; ritoccare soglie e gruppi.

### v0.10 — Schermata dei suoni
- [x] Da sbloccato: i suoni del giorno, una scheda per suono con numero di volte, ultima ora,
  esempio di etichetta e sicurezza (icone: più avanti, servono disegni a pixel).
- [x] **Ghiera**: si scorre facendo girare il dito lungo il bordo dello schermo tondo (o swipe).
- [x] Anelli: dB e batteria intorno, i minuti con un suono come tacche viola sull'anello dei dB.
- [x] Diagnostica da condividere: QR nelle impostazioni e pagina della scheda in modalità rete.
- [ ] Prova sulla scheda: sensibilità della ghiera (24° per voce), leggibilità delle schede.

### Più avanti (idee, nessun impegno)
- Quadrante 24 h (144 segmenti da 10 minuti).
- Parola chiave come segnalibro (WakeNet di ESP-SR; MultiNet riconosce comandi brevi ma solo
  in inglese o cinese).
- Attività dall'IMU (passi, fermo, in auto).
- Pagina web servita dalla scheda nelle impostazioni (giornate e suoni dalla microSD).
- Altre viste dai mockup: Costellazione (ogni suono è una stella), Collezione pixel, Sigillo del
  giorno.

## Punti aperti

- Capacità della batteria LiPo (serve per tradurre i % in mA).
- Taratura dei dB (`DB_OFFSET` = 110 è una stima): serve un fonometro o un'app sul telefono.
- Il test della v0.3 (8 h → 16%) era con lo schermo acceso o spento? Il CSV lo dice.
- YAMNet è Apache 2.0; int8 senza front-end: ~3,5 MB di .tflite + 0,5 MB dell'ultimo strato,
  arena ~300 KB. Tempo per finestra sulla scheda: da misurare (stima 0,5-1,5 s a 240 MHz).

# Roadmap — Scatola Nera

**L'idea:** un orologio da taschino che è anche la "scatola nera della giornata". Prima di tutto
mostra ora e data. Poi, intorno, registra cosa succede (suoni, reti Wi-Fi, dispositivi Bluetooth,
batteria), mai cosa viene detto: niente audio, solo livelli, conteggi, etichette e hash.

Decisioni prese (questionario del 9/12/2026):

| Tema | Scelta |
|---|---|
| Uso | Addosso di giorno, sulla scrivania / in carica la notte |
| Autonomia | **Una giornata (16 h)** a batteria (oggi ~9-10 h) |
| Riconoscimento suoni | Priorità **alta**, subito dopo il risparmio energetico |
| Rivedere i dati | Sullo schermo + pagina web servita dalla scheda (sulla rete di casa) |
| Dati in più | Per ora consolidare quelli che ci sono + **ora vera** (RTC + NTP) |
| Reti Wi-Fi / BT | Solo **hash**, per uno storico di tutte quelle incontrate e quante volte (**per visita**: +1 quando ricompare dopo ≥30 min di assenza). Niente riconoscimento dei luoghi. |
| Bluetooth | Conteggio per segmento + storico hash, come il Wi-Fi |
| Ora | NTP dalla modalità rete + NTP automatico ogni tanto + impostazione a mano dal touch |
| Giornate | A mezzanotte gli anelli ripartono; **un file al giorno** sulla microSD |
| Schermata principale | Orologio: ora e data al centro, anelli sottili intorno |
| Blocco automatico | Da sbloccato torna bloccato dopo **30 s** senza tocchi (nelle impostazioni) |
| Batteria scarica | **Spegnimento automatico sotto il 10%**, in qualunque stato |

## Gli stati di alimentazione

| Stato | Schermo | Touch | Cosa fa | Come ci si arriva |
|---|---|---|---|---|
| **Spento** | spento | spento | solo l'RTC tiene l'ora | PWR lungo (2 s), o batteria < 10% |
| **Schermo spento** | spento | spento | registra i sensori; anelli aggiornati solo alla riaccensione dello schermo | PWR breve da "orologio" |
| **Orologio (bloccato)** | luminosità bassa, ridisegno **1 volta al minuto** | spento | ora, data, batteria, anelli; ora e data si spostano di poco per non segnare l'AMOLED | PWR breve da "schermo spento"; BOOT da "sbloccato"; dopo 30 s senza tocchi |
| **Sbloccato** | luminosità normale | attivo | menu e schermate interattive | BOOT breve da "orologio" |

Tasti: **PWR breve** = schermo spento ↔ orologio · **BOOT breve** = sblocca / blocca (nei menu:
indietro) · **PWR lungo** = spegni.

**Da sbloccato** (deciso io, come chiesto): si apre un **menu tondo** come in AmuletOS, una voce
per volta al centro (si scorre col dito, si tocca per entrare, BOOT torna indietro). Voci:
*Suoni*, *Reti incontrate*, *Giornate*, *Impostazioni*, *Rete e aggiornamenti*. Perché il menu e
non i gesti sull'orologio: l'orologio resta una schermata "passiva" che non deve rispondere a
niente, e il menu si ricicla quasi tutto da AmuletOS (`menu.c`).

## Il quadrante

- 24 h × 6 = **144 segmenti da 10 minuti** per anello, la giornata intera (mezzanotte in alto),
  anelli **sottili** (non più quadratini grossi). Indicatore dell'ora attuale.
- Quattro anelli, dall'esterno: **decibel**, **reti Wi-Fi**, **dispositivi Bluetooth**, **batteria**.
- Colori della batteria: **blu** in carica; **verde** in gradiente da 100% a 40%; **giallo** da
  40% a 20%; **rosso** da 20% a 0%.
- Al centro: ora grande e data (+ batteria), con un piccolo spostamento periodico (pixel shift).

## Versioni

Ogni versione: una release su `main` (OTA), poi una notte di prova con il CSV a confronto.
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

### v0.8 — Nuovo quadrante e Bluetooth
- Quadrante a 144 segmenti, quattro anelli sottili, colori della batteria, pixel shift.
- Scansione BLE (passiva) ogni 10 minuti: numero di dispositivi per segmento.
- Da misurare: costo della scansione BLE e convivenza con quella Wi-Fi (stessa radio).

### v0.9 — Riconoscimento dei suoni
- Due stadi: un rivelatore leggero sempre acceso (livello/variazione) + un buffer circolare di
  1-2 s; il classificatore (es. YAMNet int8 con TFLite Micro) gira **solo sugli eventi**, così
  l'inizio del suono non si perde.
- Si salvano solo etichette e conteggi (voce, musica, traffico, cane...), mai audio.
- Schermata *Suoni*: cosa si è sentito oggi e quando.
- Da misurare: tempo di inferenza a 80/240 MHz e costo in batteria per evento.

### v0.10 — Storici e pagina web
- Storico **hash** delle reti Wi-Fi (BSSID) e dei dispositivi BLE (indirizzo): prima volta
  vista, ultima, numero di visite (nuova visita dopo ≥30 min di assenza). L'hash usa un sale
  casuale salvato sulla scheda, così gli hash non si confrontano con altri elenchi.
- Schermata *Reti incontrate*: totali, nuove oggi, le più frequenti (solo conteggi).
- Pagina web servita dalla scheda in modalità rete (sulla rete di casa): giornate, grafici e
  storici, letti dalla microSD.

### Più avanti (idee, nessun impegno)
- Attività dall'IMU (passi, fermo, in auto).
- Segnalibri: marcare un momento con un tasto o una parola chiave.
- Altre viste dai mockup: Costellazione, Collezione pixel, Sigillo del giorno.

## Punti aperti

- Capacità della batteria LiPo (serve per tradurre i % in mA).
- Taratura dei dB (`DB_OFFSET` = 110 è una stima): serve un fonometro o un'app sul telefono.
- Il test della v0.3 (8 h → 16%) era con lo schermo acceso o spento? Il CSV lo dice.
- Pagina web vs privacy: la pagina sulla rete di casa va protetta (PIN sullo schermo, come in
  AmuletOS).

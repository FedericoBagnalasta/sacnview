# Roadmap — sACNView come strumento di test per ricevitori sACN

Obiettivo del fork: usare sACNView per verificare come un ricevitore sACN (nodo, dimmer,
apparecchio) gestisce **priorità per sorgente e per indirizzo (PAP, 0xDD)**, **merge HTP e LTP**
e **Universe Synchronization**, in modo **ripetibile** e possibilmente **automatico**.

Questo documento elenca cosa manca, in ordine di priorità, con una proposta di implementazione
per ogni voce. È un piano di lavoro, non una specifica: ogni voce, quando viene implementata,
avrà il suo `docs/<funzione>.md` e la sua riga in [`storico-commit.md`](storico-commit.md).

## Punto di partenza

Riferimento: branch `feature/universe-sync-tx`, commit `56badcd`.

| Area | Già disponibile | Dove |
|---|---|---|
| Priorità per sorgente | TX e RX, modificabile durante la trasmissione (fork) | `sacnsender.*`, `transmitwindow.*` |
| PAP (0xDD) | TX nella finestra Transmit, cambio di modalità durante la trasmissione con handover senza Stream_Terminated (fork); RX con merge per indirizzo | [priority-mode-runtime.md](priority-mode-runtime.md), `sacnlistener.cpp` |
| Merge in ricezione | solo priorità + HTP | `sACNListener::performMerge()` |
| Sync in trasmissione | Sync Address, un flusso di sync per (indirizzo, destinazione) con CID dedicato, Force Sync (fork) | [universe-synchronization.md](universe-synchronization.md) |
| Sync in ricezione | i pacchetti di sync sono riconosciuti e contati, ma **non applicati** ai dati | `sACNSynchronizationRX` |
| Più sorgenti | una finestra Transmit per sorgente; Multi Universe senza PAP e senza Force Sync | `multiuniverse.*` |
| Fault injection | nessuna dall'interfaccia; nel motore ci sono solo `DEBUG_DROP_PACKET` e `DEBUG_DESTROY_PRIORITY_UNIVERSE` | `sacnsender.h` |
| Test automatici | solo `test_fpscounter` e `test_glscopewidget`; i test di pacchetti citati nei documenti non sono nel repository | `tests/` |

## Panoramica

Stima indicativa: **S** = piccola modifica locale, **M** = più file con nuova interfaccia,
**L** = nuovo sottosistema.

| ID | Funzione | Priorità | Stima | Dipende da |
|---|---|---|---|---|
| R0 | Fondamenta: build verificata e test di pacchetti nel repository | Prerequisito | M | — |
| R1 | Ricevitore di riferimento: sync applicato, merge HTP/LTP selezionabile | Alta | L | R0 |
| R2 | Sequencer di scenari multi-sorgente con tempi precisi | Alta | L | R0 (R1 per le verifiche) |
| R3 | Fault injection sul sync | Media-alta | M | R0 |
| R4 | Completamento PAP | Media | M | R0 |
| R5 | Fault injection generale sulle sorgenti | Media | M | R0 |
| R6 | Acquisizione dell'uscita del DUT e confronto automatico | Rimandata (possibile in futuro) | L | R1, R2 |
| R7 | Log dei pacchetti e report dei test | Bassa | S-M | R2 |
| R8 | Pacchetti malformati (robustezza del parser del ricevitore) | Proposta (8 dicembre 2026) | M | R2 |
| R9 | Carico e stress (molte sorgenti e universi, raffiche, universi non ascoltati) | Proposta | M | R2 |
| R10 | Condizioni di rete (riordino, jitter, perdita casuale) | Proposta | S-M | R5 |

### Quick win

Voci piccole e indipendenti, da fare anche prima di R1/R2. Stato dopo la fase 1:

- **Stop senza Stream_Terminated** (R5.1): fatto, pulsante "Stop (timeout)" nella Transmit (dalla fase 3c in modalità test avanzata)
  ([fault-injection.md](fault-injection.md)).
- **Preview modificabile durante la trasmissione** (R5.4): fatto
  ([fault-injection.md](fault-injection.md)).
- **Force Sync nella Multi Universe** (R4.1, solo la colonna Force Sync): fatto
  ([universe-synchronization.md](universe-synchronization.md)).
- **Lettura del bit Force_Synchronization in ricezione** (parte di R1.1): fatto
  ([ricevitore-di-riferimento.md](ricevitore-di-riferimento.md)).
- **Sync master autonomo** (R3.1): fatto nella fase 3a ([fault-injection-sync.md](fault-injection-sync.md)). Da solo non serviva: il motore di
  trasmissione invia già il sync per ogni indirizzo usato dalle sorgenti, e un master separato
  diventa utile solo insieme alla sospensione del sync (R3.2).

### Fasi consigliate

1. **Fase 0** — R0 (completata).
2. **Fase 1** — Quick win + R1 (ricevitore di riferimento) (completata; R3.1 fatto nella fase 3a).
3. **Fase 2** — R2 (sequencer), usando R1 per verificare gli scenari su loopback (completata; il salvataggio della configurazione delle finestre Transmit è arrivato dopo la fase 3).
4. **Fase 3** — R3, R4, R5 (le azioni di fault injection diventano anche azioni dello scenario), in tre commit: 3a R3, 3b R4 e 3c R5, tutte completate.
5. **Fase 4** — R2.5 test guidati del ricevitore (fatto, [test-ricevitore.md](test-ricevitore.md)), R2.6 casi limite del catalogo (fatto, [test-ricevitore-casi-limite.md](test-ricevitore-casi-limite.md)) e R2.7 correzioni dalla code review (fatto, [correzioni-review.md](correzioni-review.md)); poi R8 (pacchetti malformati), R9 e R10. R7 è in parte coperta dai report di R2.4 e R2.5; R6 rimandata, possibile in futuro.

---

## R0 — Fondamenta

**Stato: completata in CI** (vedi [test-automatici.md](test-automatici.md)). Resta da fare solo
l'esecuzione della guida di build su un PC di sviluppo (R0.1): sul PC usato finora mancano Visual
Studio, CMake e Qt. I test hanno fatto emergere un difetto della trasmissione sincronizzata su
Windows, corretto (vedi [universe-synchronization.md](universe-synchronization.md)).

**Obiettivo.** Avere un'applicazione compilata e verificata su Windows e test di pacchetti
eseguibili da chiunque, prima di aggiungere altre funzioni.

**Perché.** Le modifiche del fork sono state verificate solo con `g++ -fsyntax-only`, form
generati da `uic` e test su loopback non salvati nel repository. La guida
[build-windows.md](build-windows.md) non è mai stata eseguita.

**Proposta.**

- **R0.1 Build Windows**: eseguire la guida, correggerla, togliere la nota "non verificata".
  Controllare che il workflow `.github/workflows/build.yml` passi sul branch del fork.
- **R0.2 Harness di test dei pacchetti** (`tests/test_sender_packets.cpp`, Qt Test):
  - un `QUdpSocket` in ascolto su loopback, sorgenti `sACNSentUniverse` in unicast verso
    `127.0.0.1`;
  - un piccolo parser E1.31 di test (start code, sequenza, options, priorità, Sync Address,
    pacchetti di sync da 49 byte) con una lista di pacchetti catturati e il loro timestamp;
  - asserzioni sulla sequenza dei pacchetti ("dopo i dati degli universi 1-2 arriva un sync
    100", "nessuno Stream_Terminated", ...).
- **R0.3 Portare nel repository i test già descritti** in
  [universe-synchronization.md](universe-synchronization.md) e
  [priority-mode-runtime.md](priority-mode-runtime.md), compreso il test di regressione di
  `stopSending()` sull'handle riusato.

**Criteri di accettazione.** `ctest` esegue i test di pacchetti su Windows e in CI; l'installer
Windows si genera dal branch.

**Note.** I test basati sui tempi (handover di 3 s, timeout di 2,5 s) vanno scritti con
tolleranze ampie, perché i runner CI hanno tempi irregolari.

---

## R1 — Ricevitore di riferimento

**Stato: implementata nella fase 1** (vedi [ricevitore-di-riferimento.md](ricevitore-di-riferimento.md)).

**Obiettivo.** Far calcolare a sACNView, in ricezione, il risultato che un ricevitore conforme
*dovrebbe* produrre con la modalità di merge e la gestione del sync scelte, così da confrontarlo
con il DUT.

**Regole decise** (dal proprietario del fork, 2 dicembre 2026):

- **LTP, una sola variante ("ultimo cambio")**, valutata indirizzo per indirizzo e solo tra le
  sorgenti alla priorità più alta: vince la sorgente che ha cambiato il livello più di recente.
  Una nuova sorgente conta come il cambio più recente, ma rispetta comunque la priorità. Se
  sparisce la sorgente vincente, vince quella con priorità maggiore e, a parità, quella con il
  cambio più recente. Le opzioni "Ignora priorità", "Nuova sorgente vince al primo cambio" e la
  variante "ultimo pacchetto" non servono.
- **Sync in ricezione**: prima di un pacchetto di sync la sorgente è non sincronizzata (livelli
  applicati all'arrivo). Se il sync si perde: con Force_Synchronization a 0 la sorgente resta
  sincronizzata finché arriva un nuovo sync o finché la sorgente va in timeout; con
  Force_Synchronization a 1 torna non sincronizzata. A ogni passaggio da sincronizzata a non
  sincronizzata i dati non ancora applicati vengono scartati.

| Voce | Stato |
|---|---|
| R1.1 Sync applicato in ricezione, bit Force_Synchronization letto, opzione nelle Preferenze (spenta di default), stato del sync nella colonna Sync delle sorgenti | fatto |
| R1.2 Merge HTP / LTP selezionabile nelle Preferenze | fatto (per tutti gli universi, non per singolo universo) |
| R1.3 Esportazione CSV del risultato del merge (Universe View, "Export Merge Result...") | fatto |
| Sorgenti come nel ricevitore in prova: niente hold last look (perdita al timeout di 2,5 s, uscita immediata con Stream_Terminated), dati Preview mai nel merge | fatto ([scelte-implementative.md](scelte-implementative.md)) |
| Universe View: motivo della vittoria per indirizzo (priorità, livello, ultimo cambio) | da fare |
| Verifica con la sospensione del sync del trasmettitore | fatto (scenario `SyncSuspendedForceSyncZeroAndOne`, fase 3a) |

---

## R2 — Sequencer di scenari

**Stato: completata nella fase 2** (vedi [scenari.md](scenari.md)): formato JSON, esecuzione in un
thread dedicato, verifica sul ricevitore di riferimento, finestra Scenario con report CSV. Il
criterio di accettazione è un test in CI (`ScenarioRun.LtpExamplePassesTenRuns` e
`LtpExampleFailsInHtp`). Il formato definitivo differisce dalla proposta qui sotto: tempi
assoluti, niente `wait` e `loop`, merge del ricevitore per tutto lo scenario (`receiver`); le
scelte sono in [scelte-implementative.md](scelte-implementative.md), sezione "Scenari".

| Voce | Stato |
|---|---|
| R2.1 Formato JSON, lettura e scrittura, errori con il numero del passo | fatto |
| R2.2 Esecuzione con tempi previsti ed effettivi | fatto (cambi con `SetUniverseDirty()`, non `SendUniverseNow()`) |
| R2.3 Verifica sul ricevitore di riferimento, esito per passo e complessivo | fatto (controllo istantaneo) |
| R2.4 Finestra Scenario: carica, avvia, ferma, ripeti, avanzamento, log, report | fatto |
| R2.4 Salvataggio della configurazione delle finestre Transmit come scenario | fatto (pulsante From Transmit... nella finestra Scenario, [scenario-da-transmit.md](scenario-da-transmit.md)) |
| R2.5 Test guidati del ricevitore: finestra Receiver Test, passi `check` e `note`, libreria di test per funzione del dispositivo, report Markdown | fatto (8 dicembre 2026, [test-ricevitore.md](test-ricevitore.md)) |
| R2.6 Casi limite del catalogo `sACN_receiver_casi_limite_1.xlsx` nella libreria del test del ricevitore (27 test, matrici delle 144 combinazioni di merge) | fatto (8 dicembre 2026, [test-ricevitore-casi-limite.md](test-ricevitore-casi-limite.md)); i casi saltati per pacchetti malformati passano a R8, quelli che dipendono da N o da decisioni aperte restano in attesa |
| R2.7 Correzioni dalla code review del branch (timeout di trasmissione, un runner alla volta, frequenza dello 0xDD, scritture oltre il buffer, sync master) | fatto (8 dicembre 2026, [correzioni-review.md](correzioni-review.md)) |
| R2.8 Correzioni dalla seconda code review e dalle review ripetute (gruppi di sync, guasti a tempo, Stream_Terminated dello 0xDD, riavvio della sorgente, sync master, `syncSkip`, sorgente terminata nel ricevitore) | fatto (13 dicembre 2026, [correzioni-review.md](correzioni-review.md)) |
| Azioni di fault injection | R3 fatto (fase 3a: `syncFault`, `syncSkip`, `syncMaster`); R4 fatto (fase 3b: `papSuspend`, `dmxSuspend`, chiavi PAP delle sorgenti); R5 fatto (fase 3c: `pause`, `terminateResume`, `sequence`, `cid` delle sorgenti, priorità fino a 255) |

**Obiettivo.** Descrivere un test come file e rieseguirlo identico: più sorgenti, azioni a tempi
precisi, risultati attesi.

**Perché.** Oggi ogni test si fa a mano, una finestra per sorgente. Per l'LTP l'ordine e la
distanza tra i cambi di sorgenti diverse sono il test stesso; per sync e PAP servono sequenze
precise (cambio modalità, sospensione del sync, stop) che a mano non si ripetono uguali.

### R2.1 Formato dello scenario (JSON)

Proposta iniziale, da rifinire:

```json
{
  "name": "LTP - due sorgenti, stessa priorità",
  "sources": {
    "A": { "universe": 1, "priority": 100, "name": "Sorgente A" },
    "B": { "universe": 1, "priority": 100, "name": "Sorgente B",
           "priorityMode": "perAddress", "sync": 100, "forceSync": false,
           "slotCount": 512, "unicast": "192.168.1.50" }
  },
  "steps": [
    { "t": 0,    "do": "start", "source": ["A", "B"] },
    { "t": 500,  "do": "levels", "source": "A", "range": [1, 10], "value": 200 },
    { "t": 1000, "do": "levels", "source": "B", "range": [1, 10], "value": 50 },
    { "t": 1200, "expect": { "universe": 1, "range": [1, 10], "value": 50, "merge": "ltp" } },
    { "t": 1500, "do": "stop", "source": "B", "terminate": false },
    { "t": 4500, "expect": { "universe": 1, "range": [1, 10], "value": 200 } }
  ]
}
```

Azioni previste: `start`, `stop` (con o senza Stream_Terminated), `levels`, `priority`, `pap`
(intervallo e valore), `priorityMode`, `sync` (indirizzo / off), `forceSync`, `preview`, `wait`,
`loop`, e le azioni di fault injection di R3 e R5 man mano che esistono.

### R2.2 Esecuzione

- Un `ScenarioRunner` nel proprio thread, con orologio `QElapsedTimer` e azioni pianificate in
  ordine di tempo, che chiama le API di `sACNSentUniverse` (le stesse della finestra Transmit).
- Ogni cambio di livelli va inviato subito (`CStreamServer::SendUniverseNow()`), senza aspettare
  il ciclo di `TickLoop`; con i gruppi di sync il comportamento esistente (tutto il gruppo
  nello stesso ciclo, poi un sync) va mantenuto.
- Registrare per ogni azione l'orario previsto e quello effettivo, per misurare il jitter.
  Su Windows `TickLoop` gira senza pausa (`tickLoopInterval = 0ms`), quindi la risoluzione è
  limitata soprattutto dal thread del runner.

### R2.3 Verifica dei risultati

- I passi `expect` vengono valutati sul **ricevitore di riferimento** (R1) in ascolto sulla
  stessa macchina, con la modalità di merge indicata dal passo.
- Con R6 lo stesso passo si valuta anche sull'uscita reale del DUT.
- Esito per passo (superato / fallito con valore letto) e complessivo.

### R2.4 Interfaccia e persistenza

- Finestra **Scenario** nella MDI: carica, avvia, ferma, ripeti, avanzamento per passo, log.
- Uno scenario senza passi serve anche per **salvare e ricaricare una configurazione** di
  sorgenti. Così si risolve anche la limitazione attuale: le impostazioni di sync non vengono
  salvate.

**File.** nuovi `src/scenario/scenario.*`, `src/scenario/scenariorunner.*`,
`src/ui/scenariowindow.*`, `ui/scenariowindow.ui`; `mdimainwindow.*`.

**Criteri di accettazione.** Lo scenario di esempio sopra passa su loopback contro R1 in modalità
LTP e fallisce in modalità HTP, in 10 esecuzioni consecutive.

---

## R3 — Fault injection sul sync

**Stato: completata nella fase 3a** (vedi [fault-injection-sync.md](fault-injection-sync.md)):
guasti del sync per indirizzo nella finestra Sync Faults (modalità test avanzata) e come azioni
degli scenari, sync master autonomo. Il criterio di accettazione è un test in CI
(`ScenarioRun.SyncSuspendedForceSyncZeroAndOne`). Le scelte sono in
[scelte-implementative.md](scelte-implementative.md) (F1-F13). L'interfaccia è una finestra
dedicata, non un riquadro della finestra Transmit.

| Voce | Stato |
|---|---|
| R3.1 Sync master autonomo | fatto (finestra Sync Faults e azione `syncMaster`) |
| R3.2 Sospensione del sync | fatto |
| R3.3 Un sync ogni N cicli, frequenza propria | fatto |
| R3.4 Ritardo dati → sync | fatto |
| R3.5 Sync prima dei dati, duplicato, salto di sequenza | fatto |
| R3.6 CID della sorgente | fatto |

**Obiettivo.** Provare come il ricevitore reagisce a un sync assente, irregolare o diverso dal
previsto, non solo a un sync corretto.

| Voce | Proposta | Note |
|---|---|---|
| R3.1 Sync master autonomo | Finestra con universo di sync, frequenza, destinazione (multicast/unicast), CID; usa `sACNSynchronizationTX` con socket proprio | Già predisposto (vedi "funzione B" in [universe-synchronization.md](universe-synchronization.md)) |
| R3.2 Sospensione del sync | Per indirizzo di sync: smettere di inviare i pacchetti di sync lasciando correre i dati, e riprendere | È l'unico modo di provare la perdita del sync e Force Sync. In `CStreamServer`: insieme di `syncKey` sospesi, saltati in `sendSynchronization()` |
| R3.3 Frequenza del sync indipendente | Un sync ogni N cicli di dati, oppure una frequenza propria | Prova ricevitori che ricevono più dati che sync |
| R3.4 Ritardo dati → sync | Ritardo configurabile (ms) tra l'ultimo dato del gruppo e il sync | Coda di sync con scadenza in `TickLoop`; prova il buffering del ricevitore |
| R3.5 Ordine e duplicati | Sync prima dei dati, sync duplicato, salto di sequenza nel sync | |
| R3.6 CID del sync | Scelta tra CID dedicato (attuale) e CID della sorgente (un flusso per CID, come nel primo commit `6d6f5d7`) | Per ricevitori che accettano il sync solo dal CID della sorgente dati |

Interfaccia: un riquadro "Sync avanzato" nella finestra Transmit (o nella finestra del sync
master) e le corrispondenti azioni dello scenario (R2).

**Criteri di accettazione.** Test di pacchetti per ogni voce; con R1.1 attivo, la sospensione del
sync produce il comportamento atteso secondo il bit Force Sync.

---

## R4 — Completamento PAP

**Stato: completata nella fase 3b** (vedi [pap-avanzato.md](pap-avanzato.md)): Priority Mode e
priorità per indirizzo nella Multi Universe, riquadro Advanced PAP nella Transmit (modalità test
avanzata) e chiavi e azioni degli scenari. Il criterio di accettazione è un test in CI
(`ScenarioRun.PapSilentStopFallsBackToSourcePriority`). Le scelte sono in
[scelte-implementative.md](scelte-implementative.md) (K1-K11).

| Voce | Stato |
|---|---|
| R4.1 Priority Mode e priorità per indirizzo nella Multi Universe | fatto (Force Sync già nella fase 1) |
| R4.2 Stop silenzioso dello 0xDD | fatto (Suspend 0xDD, `papSuspend`) |
| R4.2 Solo 0xDD | fatto (Suspend 0x00, `dmxSuspend`) |
| R4.2 0xDD prima dello 0x00 | fatto (0x00 start delay, `dmxStartDelay`) |
| R4.2 Slot Count dello 0xDD diverso | fatto (`papSlotCount`) |
| R4.2 Priorità 0 su alcuni indirizzi | già possibile (editor Per-Address, `pap`) |
| R4.2 Priorità oltre 200 | negli scenari `pap` fino a 255; nella UI con la preferenza esistente |
| R4.2 Frequenza dello 0xDD | fatto (keep-alive, `papRate`) |

### R4.1 PAP e Force Sync nella Multi Universe

Oggi le prove con molte sorgenti PAP richiedono una finestra Transmit per sorgente.

- Colonne **Priority Mode** e **Force Sync** in `multiuniverse.*` (Force Sync fatta nella fase 1).
- Pulsante per riga che apre `ConfigurePerChanPrioDlg` (lo stesso editor della Transmit).
- Riusare la logica di handover già presente in `sACNSentUniverse`, che non dipende dalla
  finestra.

### R4.2 Casi limite 0xDD

| Caso | Cosa prova nel ricevitore |
|---|---|
| Stop silenzioso dello 0xDD (senza handover) | ritorno alla priorità della sorgente dopo il timeout dello 0xDD |
| Solo 0xDD, senza 0x00 | sorgente che dichiara priorità ma non invia dati |
| 0xDD prima dello 0x00 all'avvio | finestra di attesa di 1,5 s per lo 0xDD (`WAIT_PRIORITY` nel listener di riferimento) |
| Slot Count dello 0xDD diverso da quello dello 0x00 | indirizzi senza priorità o senza livelli |
| Priorità 0 su alcuni indirizzi | indirizzo "non usato" da quella sorgente |
| Priorità oltre 200 | valori non validi; già possibile alzando `GetTxMaxUiPriority()` nelle Preferenze, da rendere esplicito |
| Frequenza dello 0xDD configurabile | ricevitori sensibili alla frequenza dello 0xDD |

Questi casi vanno in un riquadro "PAP avanzato" della Transmit e come azioni dello scenario.

---

## R5 — Fault injection generale sulle sorgenti

**Stato: completata nella fase 3c** (vedi [fault-injection.md](fault-injection.md)): riquadro
Source faults nella Transmit e Stop (timeout), entrambi in modalità test avanzata, più le azioni e
le chiavi degli scenari. Il criterio di accettazione è un test in CI
(`ScenarioRun.WinningSourcePausedAndTerminated`). Le scelte sono in
[scelte-implementative.md](scelte-implementative.md) (G1-G11).

| Voce | Stato |
|---|---|
| R5.1 Stop senza Stream_Terminated | fatto (fase 1); ora in modalità test avanzata |
| R5.2 Stream_Terminated senza fermarsi | fatto (Terminate & Resume, `terminateResume`); Stream_Terminated solo sullo 0x00 |
| R5.3 Pausa di N ms | fatto (Pause, `pause`) |
| R5.4 Preview modificabile | fatto (fase 1) |
| R5.5 Anomalie di sequenza | fatto (perso, salto, duplicato, vecchio, ripartenza da 0; `sequence`) |
| R5.6 CID manuale | fatto (campo CID, `cid` delle sorgenti); CID duplicato su più IP solo con due PC |
| R5.7 Priorità della sorgente oltre 200 | nella UI con la preferenza esistente; negli scenari fino a 255 |

**Obiettivo.** Provare il merge quando una sorgente si comporta male, in particolare quando la
sorgente vincente sparisce.

| Voce | Proposta | Base esistente |
|---|---|---|
| R5.1 Stop senza Stream_Terminated (fatto) | Pulsante "Stop (timeout)" accanto a Start: la sorgente smette di trasmettere e il ricevitore deve accorgersene dopo 2,5 s | `CStreamServer::RemoveUniverse()` |
| R5.2 Stream_Terminated senza fermarsi | Invia i 3 pacchetti di terminazione e poi riprende | `OptionsStreamTerminated()` |
| R5.3 Pausa di N ms | Interrompe l'invio per un tempo inferiore o superiore al timeout | flag di sospensione in `TickLoop` |
| R5.4 Preview modificabile durante la trasmissione (fatto) | Il bit Preview si cambia senza fermare la sorgente | `OptionsPreviewData()` |
| R5.5 Anomalie di sequenza | Pacchetto perso, salto, duplicato, pacchetto vecchio (nella finestra di scarto -20..0), ripartenza da 0 come dopo un riavvio | `DEBUG_DROP_PACKET`, `GetPSeq()` |
| R5.6 CID manuale | CID impostabile o copiato da un'altra finestra (CID duplicato su più IP) | `sACNSentUniverse::setCID()` |
| R5.7 Priorità della sorgente non valida | Priorità > 200 nell'intestazione | come R4.2 |

Interfaccia: riquadro "Fault injection" nella Transmit, visibile solo con un'opzione nelle
Preferenze ("Modalità test avanzata"), per non confondere chi usa lo strumento normalmente.
Nella fase 1 il pulsante "Stop (timeout)" era sempre visibile; dalla fase 3c anche lui dipende
dall'opzione, che si chiama "Advanced test mode" (il riquadro si chiama "Source faults").

**Regola da mantenere.** Le iniezioni di guasti non devono violare le regole di `CLAUDE.md`
quando non sono attive: in particolare, mai Stream_Terminated su un flusso 0xDD a trasmissione
in corso, salvo che sia proprio l'azione richiesta (R5.2), e in quel caso deve essere chiaro
nell'interfaccia.

---

## R6 — Acquisizione dell'uscita del DUT

**Stato: rimandata, possibile in futuro** (decisione del 2 dicembre 2026). Il dispositivo in prova è
uno STM32F429 collegato al PC con ST-Link, che riceve sACN da sACNView via Ethernet. Se si
riprende, la via consigliata è un'eco su Ethernet: il firmware rimanda a sACNView, via UDP (sACN su
un universo dedicato o un pacchetto compatto), il risultato del suo merge, e i passi `expect`
degli scenari lo confrontano con il ricevitore di riferimento, con una finestra di tolleranza sui
tempi. Alternative: la porta COM virtuale dell'ST-Link (banda limitata) o la lettura della RAM via
ST-Link (nessuna modifica al firmware, ma campionamento lento). L'interfaccia USB-DMX serve solo per
verificare un'uscita DMX fisica.

**Obiettivo.** Confrontare automaticamente l'uscita reale del ricevitore con il risultato atteso
e misurare latenza e sfasamento tra universi.

**Proposta.**

- **Ingresso**, due vie:
  1. DUT che ritrasmette in sACN o Art-Net: si usa il listener esistente su un'altra interfaccia
     o un altro universo (sACN subito; Art-Net va aggiunto).
  2. Uscita DMX fisica: interfaccia USB-DMX in ingresso (per esempio protocollo Enttec DMX USB
     Pro tramite `QSerialPort`, nuova dipendenza Qt SerialPort).
- **Confronto**: timeline atteso (R1) contro letto, con tolleranza di tempo; esito nei passi
  `expect` dello scenario (R2.3).
- **Misure**: latenza tra invio e cambio in uscita; sfasamento tra universi dello stesso gruppo
  di sync (con più ingressi DMX).

**Limiti.** Il DMX a frame completo va a circa 44 Hz, quindi la risoluzione delle misure in
uscita fisica è di circa 23 ms; per misure più fini serve l'uscita in rete del DUT.

---

## R7 — Log e report

- Log dei pacchetti ricevuti con timestamp: sorgente, universo, start code, sequenza, priorità,
  Sync Address, bit Options (Preview, Stream_Terminated, Force_Synchronization), pacchetti di
  sync. Esportazione in CSV.
- Report dell'esecuzione di uno scenario (Markdown o HTML): configurazione, passi, esiti, jitter.
- Per catture dettagliate resta valido Wireshark (dissector E1.31) e la riproduzione PCAP già
  presente.

---

## R8-R10 — Proposte dell'8 dicembre 2026

Scoperte rimaste dopo R1-R5 per chi prova un ricevitore embedded (STM32F429, lwIP). Ordine
consigliato: R2.5 (fatta), R8, poi R9 e R10.

- **R8 Pacchetti malformati.** Lunghezze incoerenti (campi length, pacchetto troncato, Slot Count
  diverso dalla lunghezza reale o oltre 512), intestazione non valida (vector, ACN Packet
  Identifier, CID nullo, universo 0 o oltre 63999), start code alternativi, bit Options
  sconosciuti, sync malformati. Ogni caso come azione di scenario, così una batteria di robustezza
  si riesegue a ogni versione del firmware. Serve un generatore di pacchetti grezzi separato dal
  motore di trasmissione. Il catalogo dei casi limite (R2.6) ha 33 casi che aspettano R8 (tutti i
  VAL-xx tranne 4, i confini della finestra di sequenza con livelli diversi, i pacchetti di
  terminazione, i sync con sequenza non valida): elenco in
  [test-ricevitore-casi-limite.md](test-ricevitore-casi-limite.md), da usare come base.
- **R9 Carico e stress.** N sorgenti per M universi a frequenza configurabile, raffiche, traffico
  su universi che il dispositivo non ascolta (filtro multicast), più sorgenti dello stesso universo
  di quelle che il firmware gestisce.
- **R10 Condizioni di rete.** Riordino dei pacchetti, jitter e ritardi variabili, perdita casuale a
  percentuale (oltre alle anomalie una tantum di R5.5).

---

## Questioni aperte

Risolte il 2 dicembre 2026: la definizione di LTP e il comportamento del sync in ricezione (vedi
R1). Restano:

1. **Hardware per R6** (rimandata): dispositivo in prova STM32F429 con ST-Link e sACN via Ethernet;
   se si riprende R6, la via consigliata è l'eco del risultato del merge su Ethernet (vedi R6).
2. **Formato degli scenari**: adottato JSON come proposto (fase 2); si può ancora cambiare, vedi
   [scenari.md](scenari.md).
3. **Lock sui buffer di trasmissione**: risolta (livelli, priorità per indirizzo e intestazione scritti
   sotto il lock del thread di trasmissione, che su Windows ora cede il turno a ogni giro; vedi
   [lock-buffer-trasmissione.md](lock-buffer-trasmissione.md)).
4. **Upstream**: R1 e R5.1 potrebbero interessare anche `docsteer/sacnview`; tenerle separate in
   commit puliti se si vuole proporle come pull request.
5. **Scelte arbitrarie del ricevitore di riferimento**: elenco in
   [scelte-implementative.md](scelte-implementative.md), sezione "Da rivedere" (per esempio: LTP con
   due pacchetti tra due sync, attesa di 1,5 s dello 0xDD per le sorgenti nuove).

# Scelte implementative — ricevitore di riferimento, scenari e fault injection

Registro delle scelte fatte dalla fase 1 in poi e delle modifiche successive, da usare per controlli e modifiche
future. Per ogni scelta: cosa fa il codice, da dove viene e dove cambiarla.

**Origine della scelta**

| Sigla | Significato |
|---|---|
| **D** | Decisa dal proprietario del fork (2 dicembre 2026) |
| **C** | Confermata dal proprietario dopo l'implementazione (2 dicembre 2026; S2 il 13 dicembre 2026) |
| **A** | **Arbitraria**: scelta durante lo sviluppo, non decisa né confermata |
| **E** | Ereditata da sACNView upstream, non modificata (può differire dal ricevitore in prova) |

Le scelte **A** ed **E** sono quelle da rivedere se il ricevitore di riferimento non coincide con
il ricevitore in prova. Il riepilogo è in fondo, in [Da rivedere](#da-rivedere).

## Merge in ricezione (HTP / LTP)

Codice: `sACNListener::performMerge()` e `sACNSource::storeReceivedLevels()`
(`src/sacn/sacnlistener.cpp`, `src/sacn/streamingacn.cpp`).

| # | Scelta | Origine | Dove si cambia |
|---|---|---|---|
| M1 | Merge in due passaggi per indirizzo: prima la priorità più alta (della sorgente o, con 0xDD, per indirizzo), poi HTP o LTP tra le sorgenti a quella priorità | D | `performMerge()` |
| M2 | LTP vale solo tra le sorgenti alla priorità più alta; la priorità prevale sempre | D | `performMerge()` |
| M3 | Un **cambio** è una differenza, sullo stesso indirizzo, tra il pacchetto applicato della sorgente e il precedente. Per quell'indirizzo la sorgente va in cima all'LTP | C | `storeReceivedLevels()` |
| M4 | Un pacchetto che ripete gli stessi valori non è un cambio | C | `storeReceivedLevels()` |
| M5 | Una nuova sorgente conta come il cambio più recente su tutti gli indirizzi che invia | D | `ltp_new` in `storeReceivedLevels()` |
| M6 | Persa la sorgente vincente: priorità più alta tra le rimaste, poi cambio più recente. Non serve logica dedicata: si riapplica la regola alle sorgenti rimaste | D | `performMerge()` |
| M7 | Una sorgente che torna dopo la perdita (timeout di dati e, se c'era, di 0xDD) è trattata come nuova | C | `ltp_new = true` in `checkSourceExpiration()` e alla ripresa in `processDatagram()` |
| M8 | **"Più recente" = ordine di arrivo dei pacchetti**, un contatore per listener (`m_arrivalCounter`), non un orario. Due sorgenti non possono avere lo stesso valore | A | `processDatagram()`, `ltp_stamp` |
| M9 | Parità di ordine (non può capitare): vince il livello più alto | A | `performMerge()` |
| M10 | Un indirizzo che la sorgente prima non inviava (lo Slot Count cresce) conta come cambio per quell'indirizzo | A | `storeReceivedLevels()` |
| M11 | **Un cambio di priorità provoca il ricalcolo dell'uscita, ma non è un cambio LTP**: l'ordine LTP considera solo i cambi dei dati. Vale per la priorità della sorgente e per quella per indirizzo (0xDD), anche da 0 a un valore valido. Esempio sotto | C | `storeReceivedPriorities()` non aggiorna `ltp_stamp` |
| M12 | Modalità unica per tutti gli universi, nelle Preferenze (`Rx/MergeMode`), default HTP | A | `Preferences::RxMergeMode` |
| M13 | Cambiare modalità rifonde tutti gli indirizzi al merge successivo | A | `m_lastMergeMode` in `performMerge()` |

**Esempio per M11.** A e B sono a priorità 100 e B ha cambiato un valore per ultimo: vince B. A
passa a priorità 120 e vince per priorità; poi torna a 100 senza cambiare valori. Con la scelta
attuale, confermata, torna a vincere B, che ha il cambio di valore più recente. Con la scelta opposta (cambio
di priorità = cambio LTP) vincerebbe A. Il ricalcolo dell'uscita avviene in entrambi i casi.

## Sorgenti: comparsa, perdita, priorità

Decide **quando** una sorgente entra o esce dal merge. In gran parte è il comportamento del listener
upstream; hold last look e Preview sono stati cambiati il 2 dicembre 2026 su indicazione del
proprietario, per allinearli al ricevitore in prova.

| # | Scelta | Origine | Dove si cambia |
|---|---|---|---|
| S1 | **Perdita della sorgente al timeout di 2,5 s** senza pacchetti 0x00 (`E131_NETWORK_DATA_LOSS_TIMEOUT`), senza "hold last look": esce dal merge appena scade. La cancellazione dalla lista (`sourceLost`) richiede che siano scaduti anche gli 0xDD, se li inviava. Upstream la sorgente restava per altri 1000 ms (`m_ssHLL`); ora `m_ssHLL = 0` | D | `m_ssHLL` (`sacnlistener.h`) |
| S2 | **Dopo Stream_Terminated la sorgente esce dal merge subito**, con un merge completo eseguito all'arrivo del pacchetto (upstream: resta 1 s). Da R2.8 la sorgente risulta persa subito (come al timeout): se riparte con lo stesso CID è una sorgente nuova per LTP e sync; il 2° e 3° Stream_Terminated non la riattivano, né uno 0xDD: torna solo con uno 0x00 (confermato il 13 dicembre 2026) | C | rami `STREAM_TERMINATED_OPTION` in `processDatagram()` |
| S3 | Una sorgente nuova, dopo i primi 1,5 s di ascolto, viene usata solo quando arriva uno 0xDD oppure dopo 1,5 s di attesa (`WAIT_PRIORITY`, regola di ETC per il PAP). Nei primi 1,5 s (`SAMPLE_TIME`) è usata subito | E | `WAIT_PRIORITY`, `SAMPLE_TIME` |
| S4 | Lo 0xDD che smette (con i dati che continuano) non cancella la sorgente: si torna alla sua priorità dopo 2,5 s (upstream 3,5 s, per l'hold last look) | E | `checkSourceExpiration()` |
| S5 | **I dati Preview non entrano mai nel merge**, come nel ricevitore in prova che li ignora. La sorgente resta visibile nella lista se è attiva "Show Blind/Visualizer sources (never merged)" (prima "Display Blind/Visualizer Data", default attiva); spenta, i pacchetti Preview vengono scartati all'ingresso come prima | D | `isPreview` in `performMerge()`, `GetBlindVisualizer()` in `processDatagram()` |
| S5a | Una sorgente che passa a Preview esce dal merge subito, al primo pacchetto Preview. Un ricevitore che li ignora la vedrebbe sparire solo al timeout (2,5 s), mantenendo nel frattempo gli ultimi livelli | A | `performMerge()` |
| S5b | Una sorgente che esce da Preview è una nuova sorgente per l'LTP (cambio più recente su tutti gli indirizzi), come la vedrebbe un ricevitore che ignora i Preview. Non riparte l'attesa dello 0xDD (S3) | A | `ltp_new` in `processDatagram()` |
| S6 | Le sorgenti con priorità oltre 200 sono escluse, salvo "Merge out-of-range Priorities" | E | `GetMergeIllegalPriorities()` |
| S7 | Merge a ogni pacchetto e ogni 500 ms (`BACKGROUND_MERGE`): una sorgente scaduta per timeout esce dal merge al più tardi entro 500 ms. Il controllo di scadenza ora precede il merge nello stesso ciclo | E (ordine: A) | `timerEvent()` |
| S8 | **Un cambio della priorità della sorgente rifonde subito tutto l'universo.** Upstream rifondeva solo gli indirizzi con livelli cambiati: la nuova priorità restava ignorata fino a un cambio di livello o a un merge completo. Corretto perché il proprietario richiede il ricalcolo a ogni cambio di priorità (le priorità 0xDD lo facevano già) | D (correzione) | `processDatagram()`, `m_mergeAll` |

## Universe Synchronization in ricezione

Codice: `sACNListener::processDatagram()`, `synchronize()`, `checkSyncLoss()`,
`leaveSyncMode()`, `updateSyncState()`.

| # | Scelta | Origine | Dove si cambia |
|---|---|---|---|
| Y1 | Prima di un pacchetto di sync la sorgente non è sincronizzata: livelli applicati all'arrivo | D | `processDatagram()` |
| Y2 | Sincronizzata quando arriva un pacchetto di sync per l'indirizzo che i suoi dati portano; da lì i livelli si applicano al sync successivo | D | `synchronize()` |
| Y3 | Sync perso con Force_Synchronization 0: continua a trattenere finché arriva un sync o finché la sorgente va in timeout (timeout dei dati, che la cancella) | D, C | `processDatagram()`, `checkSourceExpiration()` |
| Y4 | Sync perso con Force_Synchronization 1: torna non sincronizzata | D | `processDatagram()`, `checkSyncLoss()` |
| Y5 | A ogni uscita dal sync i livelli trattenuti vengono scartati | D | `leaveSyncMode()` |
| Y6 | Lo stato è **per sorgente**, non per universo o per indirizzo di sync | A | campi `sync_*` di `sACNSource` |
| Y7 | **Sync perso = nessun pacchetto di sync per quell'indirizzo da 2,5 s** (`E131_NETWORK_DATA_LOSS_TIMEOUT`) | A | `syncLost()` |
| Y8 | Il sync è accettato da qualunque CID, purché sull'indirizzo giusto | A | `synchronize()` (nessun filtro sul CID) |
| Y9 | Tra due sync si tiene solo l'ultimo pacchetto ricevuto | A | `pending_levels` in `processDatagram()` |
| Y10 | Il bit Force_Synchronization considerato è quello dell'ultimo pacchetto 0x00 ricevuto, anche se trattenuto | A | `force_sync` in `processDatagram()` |
| Y11 | Con Force_Synchronization 1 la perdita è rilevata al pacchetto dati successivo, o dal timer di background entro 500 ms | A | `checkSyncLoss()`, `BACKGROUND_MERGE` |
| Y12 | Altre uscite dal sync (con scarto): dati senza indirizzo di sync; dati con un indirizzo diverso (non sincronizzata fino a un sync del nuovo indirizzo); Stream_Terminated sui dati 0x00; opzione spenta | A | `processDatagram()`, `checkSyncLoss()` |
| Y13 | Il sync vale solo per i dati 0x00; le priorità 0xDD si applicano all'arrivo | A | `processDatagram()` |
| Y14 | **LTP con sync**: il cambio si calcola tra i livelli applicati prima e quelli applicati dal sync, con l'ordine di arrivo dell'ultimo pacchetto trattenuto. Differenza con M3 se arrivano due pacchetti tra due sync: un valore cambiato nel primo e riportato indietro nel secondo non conta come cambio | A | `synchronize()`, `pending_stamp` |
| Y15 | Prima di applicare un sync il listener legge i pacchetti dati ancora in coda sui suoi socket (dati e sync possono arrivare su socket diversi) | A | `synchronize()` |
| Y16 | Opzione nelle Preferenze (`Rx/ApplySync`), spenta di default (comportamento upstream) | A | `Preferences::RxApplySync` |
| Y17 | Le callback dirette (scope, ecc.) ricevono i livelli quando vengono applicati, non quando arrivano | A | `processDatagram()`, `synchronize()` |
| Y18 | Il listener apre un listener sull'universo di sync solo se ha socket propri (un listener senza rete, come nei test, non lo apre) | A | `processDatagram()` |

## Interfaccia ed esportazione

| # | Scelta | Origine | Dove si cambia |
|---|---|---|---|
| U1 | Colonna Sync: indirizzo, `Force` se il bit è a 1, stato (`not synced`, `synced`, `holding, sync lost`) solo con il sync applicato | A | `sacnsourcetablemodel.cpp` |
| U2 | Il contatore dei frame scartati (`sync_discarded`) non è mostrato | A | `sacnsourcetablemodel.*` |
| U3 | CSV del merge: indirizzi 1-512, livello vuoto se nessuna sorgente, altre sorgenti in ordine alfabetico separate da `; `, modalità e sync ripetuti su ogni riga | A | `src/models/mergeresultexport.cpp` |
| U4 | Testi dell'interfaccia in inglese, come il resto di sACNView | A | `.ui`, `tr()` |

## Trasmissione (quick win)

| # | Scelta | Origine | Dove si cambia |
|---|---|---|---|
| T1 | "Stop (timeout)" rimuove subito sia lo 0x00 sia lo 0xDD, senza Stream_Terminated | A | `sACNSentUniverse::stopSending(false)` |
| T2 | Il pulsante è sempre visibile (non dietro una "Modalità test avanzata") | A | `ui/transmitwindow.ui` |
| T3 | Il Preview cambiato durante la trasmissione vale per 0x00 e 0xDD | A | `sACNSentUniverse::setPreview()` |
| T4 | I riavvii interni della sorgente mantengono il Preview (prima lo perdevano) | A (correzione) | `startSending(m_preview)` |
| T5 | Force Sync nella Multi Universe: una casella per riga, inviata solo con una Sync Universe | A | `multiuniverse.cpp` |
| T6 | Sync master (R3.1) rimandato alla fase 3, insieme alla sospensione del sync (R3.2) | A | — |
| T7 | **Stop con Stream_Terminated immediato**: i 3 pacchetti partono subito (il primo segna l'universo da inviare, gli altri due con le ripetizioni rapide). Upstream il flag veniva solo impostato e il primo pacchetto partiva al keep-alive successivo, fino a ~850 ms dopo lo stop (sulla 0xDD gli altri due restano al ritmo del keep-alive) | A (correzione) | `CStreamServer::DestroyUniverse()` |

## Scenari (fase 2)

Codice: `src/scenario/*`, `src/ui/scenariowindow.*`. Documento: [scenari.md](scenari.md).

| # | Scelta | Origine | Dove si cambia |
|---|---|---|---|
| P1 | Formato JSON, come proposto nella roadmap; chiavi sconosciute rifiutate | A | `Scenario::fromJson()` |
| P2 | Tempi assoluti in ms dall'inizio dell'esecuzione; niente azioni `wait` e `loop`: le ripetizioni si chiedono nella finestra (Runs) | A | `ScenarioStep::t`, `ScenarioRunner::setRepeat()` |
| P3 | Merge e sync del ricevitore di riferimento valgono per tutto lo scenario (`receiver`), non per singolo controllo; la finestra può imporre HTP o LTP; le Preferenze vengono ripristinate alla fine | A | `Scenario::merge`, `setMergeOverride()` |
| P4 | Preroll di 2 s prima di t = 0: il listener ha sempre finito il campionamento, quindi una sorgente nuova aspetta 1,5 s lo 0xDD (S3). Risultato ripetibile, ma i primi cambi vanno messi dopo 1,5 s | A | `Scenario::prerollMs` |
| P5 | Controllo istantaneo all'istante `t`, senza tolleranza; passa se tutti gli indirizzi dell'intervallo corrispondono; `source` facoltativa; `value: null` = nessuna sorgente | A | `ScenarioRunner::evaluate()` |
| P6 | Stesso CID per sorgente in tutte le esecuzioni; alla fine di un'esecuzione le sorgenti attive si fermano con Stream_Terminated, poi 1,5 s di pausa, così ripartono come nuove | A | `ScenarioRunner::endRun()`, `m_gapMs` |
| P7 | Ogni esecuzione riparte dalla configurazione del file; livelli a 0 | A | `ScenarioRunner::beginRun()` |
| P8 | I livelli impostati prima dello `start` vengono inviati all'avvio. Il primo pacchetto può ancora portare zeri, perché la sorgente parte prima che i livelli siano scritti (come nella finestra Transmit) | A | `ScenarioRunner::execute()` |
| P9 | Runner in un thread dedicato a priorità massima, con `Qt::PreciseTimer`; passi allo stesso tempo nell'ordine del file; ritardo registrato per ogni passo | A | `ScenarioWindow`, `ScenarioRunner` |
| P10 | I cambi usano `SetUniverseDirty()` (il ciclo di trasmissione su Windows non dorme), non `SendUniverseNow()` indicato nella roadmap | A | `sACNSentUniverse` |
| P11 | I controlli leggono i listener dell'applicazione (`sACNManager`), gli stessi della Universe View | A | `ListenerReceiver` |
| P12 | Salvataggio della configurazione delle finestre Transmit come scenario: pulsante **From Transmit...** nella finestra Scenario (non un pulsante della barra principale); tutte le finestre Transmit aperte, in ordine di creazione, come sorgenti `T1`, `T2`, ... | A | `ScenarioWindow::on_btnFromTransmit_clicked()` |
| P13 | Scenario generato: `start` di tutte le sorgenti a 0 ms, un passo `levels` per ogni tratto di valori uguali diversi da 0 (fino allo Slot Count), `stop` con Stream_Terminated dopo 10 s; nessun controllo `expect` (si aggiungono a mano) | A | `Scenario::fromConfiguration()` |
| P14 | Livelli salvati = quelli delle schede Sliders e Grid; effetti e channel check non si salvano (nota nel log) | A | `transmitwindow::scenarioSource()` |
| P15 | Il CID della finestra non viene salvato: lo scenario crea i suoi, così non si duplica il CID se le finestre trasmettono ancora | A | `transmitwindow::scenarioSource()` |
| P16 | Draft e Pathway Secure salvati come E1.31 ratified; frequenze minima e massima della finestra non salvate; merge e sync del ricevitore presi dalle Preferenze | A | `transmitwindow::scenarioSource()`, `ScenarioWindow` |

## Fault injection sul sync (fase 3a)

Codice: `CStreamServer` (`src/sacn/sacnsender.*`), `src/sacn/sacnsyncmaster.*`,
`src/ui/syncfaultwindow.*`, azioni degli scenari. Documento: [fault-injection-sync.md](fault-injection-sync.md).

| # | Scelta | Origine | Dove si cambia |
|---|---|---|---|
| F1 | I guasti valgono per **indirizzo di sync** (tutte le sorgenti e le destinazioni di quell'indirizzo), non per sorgente o finestra; non vengono salvati | A | `CStreamServer::m_syncFaults` |
| F2 | "1 sync ogni N": N conta i cicli in cui il gruppo invia dati (keep-alive e ripetizioni comprese), una volta per ciclo anche con più destinazioni | A | `TickLoop`, `m_syncFireCount` |
| F3 | La frequenza propria sostituisce il sync dopo i dati (non si somma); con frequenza propria N, ritardo e "prima dei dati" non contano | A | `TickLoop` |
| F4 | Ritardo: ogni ciclo di dati programma il suo sync ritardato (nessuna fusione di sync vicini) | A | `m_delayedSync` |
| F5 | "Prima dei dati": il sync parte all'inizio del ciclo dei gruppi che inviano; il ritardo non conta | A | `TickLoop` |
| F6 | Duplicato: la seconda copia parte subito dopo la prima, stesso numero di sequenza; vale per ogni sync inviato, anche ritardato o a frequenza propria | A | `sendSynchronization()` |
| F7 | Salto di sequenza: azione singola sul prossimo sync di ogni flusso dell'indirizzo; *skip* N = numero di sequenza + N + 1 | A | `skipSyncSequence()` |
| F8 | CID della sorgente: un flusso per (indirizzo, destinazione, CID), creato al primo invio; i flussi con CID dedicato restano e riprendono la loro sequenza quando il guasto viene tolto | A | `syncKeyOf()` |
| F9 | Impostare un guasto sostituisce tutti quelli dell'indirizzo, azzera il contatore di N e scarta i sync ritardati in attesa | A | `setSyncFault()` |
| F10 | Sync master: socket e CID propri, 30 Hz predefiniti, primo pacchetto allo Start; un cambio di indirizzo, destinazione o CID apre un nuovo flusso (sequenza da capo) | A | `sACNSyncMaster` |
| F11 | Scenari: `syncFault` imposta tutti i guasti (chiavi assenti = nessun guasto); alla fine di ogni esecuzione il runner toglie solo i guasti che ha impostato e ferma i suoi sync master | A | `ScenarioRunner::resetSyncInjection()` |
| F12 | "Advanced test mode" nelle Preferenze (spenta di default) mostra la finestra Sync Faults; lo Stop (timeout) resta visibile fino alla fase 3c | A | `MDIMainWindow::applyPrefs()` |
| F13 | Finestra Sync Faults costruita nel codice (niente `.ui`) e non salvata nel layout delle finestre | A | `SyncFaultWindow` |

## Completamento PAP (fase 3b)

Codice: `CStreamServer` e `sACNSentUniverse` (`src/sacn/sacnsender.*`), `src/ui/multiuniverse.*`,
`transmitwindow::setupAdvancedPap()`, azioni degli scenari. Documento: [pap-avanzato.md](pap-avanzato.md).

| # | Scelta | Origine | Dove si cambia |
|---|---|---|---|
| K1 | La pausa di un flusso (0x00 o 0xDD) è una sospensione nel `TickLoop`, non una rimozione: niente pacchetti né keep-alive, buffer, sequenza e modifiche in attesa conservati; alla ripresa il pacchetto parte subito | A | `CStreamServer::setUniverseSuspended()` |
| K2 | Le sospensioni finiscono con lo stop della sorgente (anche i riavvii interni); ritardo dello 0x00, Slot Count e frequenza dello 0xDD restano impostati | A | `sACNSentUniverse::stopSending()` |
| K3 | Stop con un flusso sospeso: i 3 Stream_Terminated escono comunque | A | `CStreamServer::DestroyUniverse()` |
| K4 | Cambio di Slot Count dello 0xDD durante la trasmissione: lo 0xDD viene rimosso e ricreato senza Stream_Terminated | A | `sACNSentUniverse::setPapSlotCount()` |
| K5 | La frequenza dello 0xDD è quella di keep-alive (frequenza minima, predefinita 1 Hz, al massimo 100 Hz); i cambi partono comunque subito | A | `setPapRate()`, `CStreamServer::setKeepAliveRate()` |
| K6 | Ritardo dello 0x00 all'avvio fino a 10 s; una sospensione o ripresa esplicita dello 0x00 lo annulla | A | `setDmxStartDelay()` |
| K7 | Priorità per indirizzo oltre 200: negli scenari `pap` accetta 0-255; nella UI resta la preferenza esistente "Allow Priorities to exceed 200", senza un controllo dedicato | A | `kMaxPapValue`, `GetTxMaxUiPriority()` |
| K8 | Priorità 0 per indirizzo: già possibile (editor Per-Address, azione `pap`), nessuna aggiunta | A | — |
| K9 | Riquadro Advanced PAP costruito nel codice, mostrato o nascosto alla creazione della finestra Transmit secondo la modalità test avanzata | A | `transmitwindow::setupAdvancedPap()` |
| K10 | Multi Universe: editor PAP modale per riga; valori iniziali = priorità della sorgente alla creazione della riga, come nella Transmit | A | `MultiUniverse::editPerAddressPriorities()` |
| K11 | Ricevitore di riferimento: una sorgente che invia solo 0xDD non viene persa (lo 0xDD rinnova l'attesa delle priorità) e resta nel merge con gli ultimi livelli | E | `sACNListener::processDatagram()`, `checkSourceExpiration()` |

## Fault injection sulle sorgenti (fase 3c)

Codice: `CStreamServer` e `sACNSentUniverse` (`src/sacn/sacnsender.*`),
`transmitwindow::setupSourceFaults()`, azioni degli scenari. Documento: [fault-injection.md](fault-injection.md).

| # | Scelta | Origine | Dove si cambia |
|---|---|---|---|
| G1 | Pausa = sospensione a tempo dei due flussi nel `TickLoop` (come K1), con ripresa automatica controllata a inizio giro; durata 10 ms - 60 s | A | `CStreamServer::suspendFor()` |
| G2 | Pausa e Terminate & Resume sostituiscono le sospensioni di Advanced PAP: alla fine ripartono entrambi i flussi | A | `sACNSentUniverse::pause()`, `terminateAndResume()` |
| G3 | Terminate & Resume: 3 Stream_Terminated solo sullo 0x00 (come uno stop); lo 0xDD si ferma in silenzio per l'attesa più 100 ms e riparte circa 30 ms dopo lo 0x00. Stessi CID, livelli, priorità e contatore di sequenza | A | `sACNSentUniverse::terminateAndResume()` |
| G4 | Attesa di Terminate & Resume 0-60 s, contata dopo il terzo Stream_Terminated; uno stop durante l'attesa la annulla | A | `CStreamServer::terminateAndResume()`, `DestroyUniverse()` |
| G5 | Anomalie di sequenza una tantum, solo sullo 0x00; il contatore è condiviso con lo 0xDD, quindi salto, numero vecchio e ripartenza si vedono anche nello 0xDD successivo | A | `CStreamServer::injectSequenceFault()` |
| G6 | "Old": numero atteso meno N (1 = l'ultimo inviato), senza avanzare il contatore; N fino a 255, così si prova anche fuori dalla finestra di scarto | A | `TickLoop` |
| G7 | "Drop": i pacchetti non escono ma consumano il loro numero (perdita in rete, non salto) | A | `TickLoop` |
| G8 | CID manuale: campo nel riquadro, applicato con il riavvio della sorgente già usato per il cambio di CID (con Stream_Terminated); negli scenari `cid` fisso, anche uguale in più sorgenti (da R2.8 il riavvio mantiene i livelli inviati) | A | `transmitwindow::setupSourceFaults()`, `ScenarioRunner` |
| G9 | Priorità della sorgente oltre 200: nella UI la preferenza esistente; negli scenari 0-255 | A | `kMaxSourcePriority` |
| G10 | Stop (timeout) e riquadro Source faults visibili solo in modalità test avanzata, come previsto dalla roadmap | A | `transmitwindow::setupSourceFaults()` |
| G11 | Nessuna fault injection sulle sorgenti nella Multi Universe | A | — |

## Test del ricevitore (R2.5, R2.6)

Codice: `src/ui/receivertestwindow.*`, `src/scenario/testsuite.*`, passi `check` e `note` degli
scenari, `res/testsuite/`. Documento: [test-ricevitore.md](test-ricevitore.md).

| # | Scelta | Origine | Dove si cambia |
|---|---|---|---|
| V1 | Nuova sezione: finestra **Receiver Test** con un pulsante nella barra a sinistra, sempre visibile (non solo in modalità test avanzata) | A | `MDIMainWindow`, `ui/mdimainwindow.ui` |
| V2 | I test sono scenari con `category`, `requires` e i passi `check` (domanda, l'esecuzione aspetta) e `note` (indicazione); nessun motore separato | A | `Scenario::fromJson()` |
| V3 | "Modalità" = funzioni del dispositivo: HTP, LTP, PAP (0xDD), Universe Synchronization; un test che richiede una funzione non selezionata non è selezionabile | A | `TestSuite::missing()`, `kKnownRequirements` |
| V4 | Tre modi di verifica: domande + ricevitore di riferimento (predefinito), solo domande, solo ricevitore di riferimento | A | `ReceiverTestWindow::Verification` |
| V5 | Una domanda ferma la timeline dello scenario (il tempo di attesa non conta), non le sorgenti: continuano a inviare lo stato corrente | A | `ScenarioRunner::answerCheck()`, `m_pausedMs` |
| V6 | Risposte Passed / Failed / Skip con nota facoltativa; Skip non fa fallire il test; esito "not verified" se nulla è stato verificato | A | `TestSuite::outcome()` |
| V7 | Universi dei test relativi: l'universo 1 diventa First universe, tutti gli altri universi e indirizzi di sync si spostano dello stesso valore; `{uN}` nei testi | A | `Scenario::retarget()`, `Scenario::text()` |
| V8 | Destinazione multicast o unicast a un indirizzo, per tutte le sorgenti e i sync master; in unicast il ricevitore di riferimento non si usa | A | `Scenario::retarget()`, `ReceiverTestWindow::runCurrent()` |
| V9 | Con HTP e LTP entrambi selezionati, prima di un test che richiede l'altra modalità la finestra chiede di cambiare l'impostazione del dispositivo; con una sola, il dispositivo si considera già impostato | A | `ReceiverTestWindow::startNext()` |
| V10 | Libreria integrata di 41 test (risorse `:/testsuite`: 14 di base, 27 dal catalogo dei casi limite, R2.6), più scenari da una cartella; ordine per nome file | A | `res/testsuite/`, `TestSuite::load()` |
| V11 | Domande solo negli stati stabili; i comportamenti a tempo si annunciano con `note` e si chiedono dopo | A | `res/testsuite/*.json` |
| V12 | Report in Markdown (configurazione, riepilogo, non applicabili, dettagli con risposte, note e valori del ricevitore di riferimento); impostazioni salvate in `QSettings` | A | `ReceiverTestWindow::report()` |
| V13 | Nella finestra Scenario i `check` sono chiesti con una finestra di dialogo; nel runner sono disattivati per default (saltati) | A | `ScenarioWindow::onCheckRequested()`, `setManualChecks()` |
| V14 | R2.6: i casi del catalogo `sACN_receiver_casi_limite_1.xlsx` diventano test solo se riproducibili con le azioni esistenti e con esito chiaro; gli altri sono saltati con il motivo (R8, decisione aperta, N, non chiaro, non osservabile, non riproducibile, accensione, configurazione, conflitto) in [test-ricevitore-casi-limite.md](test-ricevitore-casi-limite.md) | A | `res/testsuite/15-41` |
| V15 | Dove la decisione del catalogo differisce dalla regola del ricevitore di riferimento (D18, D03, PAP-10), il punto ha solo la domanda, formulata secondo il catalogo; le regole del riferimento non cambiano. D04 e D05 differiscono solo nel transitorio: controlli dopo 2,5 s | A | test 16, 17, 18, 24, 25, 28 |
| V16 | Le 144 combinazioni di Combinazioni_Merge diventano due test (HTP, LTP) con un indirizzo per combinazione; la classe "priorità 1" è realizzata con PAP = 1; in LTP "ultimo cambio A" si ottiene con un valore provvisorio di A e un nuovo cambio dopo B | A | `40-merge-matrix-htp.json`, `41-merge-matrix-ltp.json` |
| V17 | I casi sui confini della finestra di sequenza sono provati solo come robustezza (livelli invariati), perché le anomalie di sACNView valgono per un pacchetto e quelli seguenti portano gli stessi livelli | A | `34-sequence-winning-source.json` |

## Test

| # | Scelta | Origine |
|---|---|---|
| X1 | I test del ricevitore non usano la rete: listener non avviato, datagrammi costruiti nel test e passati a `processDatagram()` | A |
| X2 | Nei test del ricevitore la perdita del sync è provata con pacchetti costruiti nel test; con il trasmettitore (sospensione del sync, R3.2) è provata dallo scenario `SyncSuspendedForceSyncZeroAndOne` | A |
| X3 | Le funzioni sono verificate solo in CI, non con un ricevitore reale | — |

## Da rivedere

Scelte arbitrarie o ereditate che possono far differire sACNView dal ricevitore in prova, in
ordine di impatto stimato:

1. **Y14 — LTP con due pacchetti tra due sync**: confronto con i livelli applicati invece che con
   il pacchetto precedente.
2. **S3 — attesa di 1,5 s dello 0xDD** per le sorgenti nuove: ritarda il momento in cui una nuova
   sorgente entra nel merge e diventa "la più recente".
3. **S5a — sorgente che passa a Preview**: esce subito invece che al timeout.
4. **Y7, Y8 — sync perso a 2,5 s e sync da qualunque CID.**
5. **M12, Y16 — un'unica impostazione per tutti gli universi.**
6. **P4 — preroll e attesa dello 0xDD negli scenari**: se il ricevitore in prova non aspetta lo
   0xDD, gli scenari possono anticipare i cambi rispetto a quanto richiede sACNView.
7. **P5 — controllo istantaneo** senza finestra di tolleranza.
8. **K11 — sorgente con il solo 0xDD**: il ricevitore di riferimento la tiene nel merge con gli
   ultimi livelli; un ricevitore che la perde dopo 2,5 s darebbe un risultato diverso.
9. **Decisioni del catalogo dei casi limite diverse dal riferimento** (R2.6): D18 (priorità di
   universo 0 = 1), D03 (riprendere un indirizzo con la PAP è un cambio LTP), D09 (al timeout del
   sync si esce sempre, anche con Force_Synchronization 0: il test 11 verifica il contrario), D11
   (0xDD sincronizzato), PAP-10 (vedi K11). Da decidere dal proprietario se allineare il
   ricevitore di riferimento o il catalogo.

## Modifiche al registro

| Data | Modifica |
|---|---|
| 2 dicembre 2026 | Prima versione (fase 1, commit `5c6c9ac`) |
| 2 dicembre 2026 | Confermata M11 (il cambio di priorità non entra nell'ordine LTP). Tolto l'hold last look (S1, S2, S4): la sorgente esce dal merge al timeout di 2,5 s o subito con Stream_Terminated. Dati Preview mai nel merge (S5, con S5a e S5b arbitrarie) |
| 2 dicembre 2026 | Fase 2: scelte degli scenari (P1-P12), tutte arbitrarie. Correzioni emerse dagli scenari: ricalcolo immediato al cambio di priorità della sorgente (S8) e Stream_Terminated immediato allo stop (T7) |
| 2 dicembre 2026 | Fase 3a: scelte della fault injection sul sync (F1-F13), tutte arbitrarie; X2 aggiornata |
| 2 dicembre 2026 | Fase 3b: scelte del completamento PAP (K1-K10 arbitrarie, K11 ereditata e aggiunta a "Da rivedere") |
| 2 dicembre 2026 | Fase 3c: scelte della fault injection sulle sorgenti (G1-G11), tutte arbitrarie |
| 2 dicembre 2026 | Salvataggio della configurazione delle finestre Transmit come scenario: P12 aggiornata, P13-P16 nuove, tutte arbitrarie |
| 8 dicembre 2026 | Test del ricevitore (R2.5): sezione nuova, V1-V13, tutte arbitrarie |
| 13 dicembre 2026 | S2 completata (R2.8): la sorgente con Stream_Terminated è persa subito, non al controllo di scadenza; applica le regole già decise (uscita immediata, nuova sorgente = cambio più recente). Confermata dal proprietario lo stesso giorno: S2 passa a C |
| 8 dicembre 2026 | Casi limite del catalogo (R2.6): V10 aggiornata, V14-V17 nuove, tutte arbitrarie; voce 9 in "Da rivedere" |

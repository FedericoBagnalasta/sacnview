# Correzioni dalla code review (R2.7)

Una code review del branch `feature/universe-sync-tx` (8 dicembre 2026) ha trovato otto problemi:
tre introdotti o peggiorati dal branch, due già presenti nell'upstream e tre minori. Sono tutti
corretti in questo commit, senza cambiare le regole del ricevitore di riferimento.

## Cosa cambia

| Problema | Correzione | File |
|---|---|---|
| **Timeout di trasmissione** ("Num seconds of sACN" nelle Preferenze): ogni `startSending()` creava un nuovo timer e `stopSending()` non fermava il vecchio; scaduto, il vecchio timer fermava la trasmissione successiva prima del suo timeout. Succedeva a ogni ripetizione di uno scenario, ai passi start/stop e ai cambi di universo, CID o numero di slot | Un solo timer per sorgente, creato al primo avvio: `startSending()` lo fa ripartire, `stopSending()` lo ferma (come gli altri timer della sorgente) | `src/sacn/sacnsender.cpp` |
| **Due test insieme**: una finestra Scenario e una Receiver Test (o due Scenario) potevano girare insieme; ognuna salva e ripristina le Preferenze di ricezione, e finendo nell'ordine sbagliato lasciavano cambiata la modalità di merge o il sync; la seconda toglieva anche i guasti del sync della prima | Un solo runner alla volta (`ScenarioRunner::s_busy`): un secondo avvio termina subito come interrotto, con il messaggio "Another scenario or receiver test is running: stop it first", senza toccare Preferenze né sorgenti. Il blocco si libera alla fine, allo stop e alla chiusura della finestra | `src/scenario/scenariorunner.*` |
| **Frequenza dello 0xDD oltre Max FPS**: impostata prima dello Start, una frequenza di keep-alive dello 0xDD (`papRate`, riquadro Advanced PAP) sopra il Max FPS della sorgente faceva ricadere il flusso a 1 Hz; impostata durante la trasmissione dava circa Max FPS | `CStreamServer::setSendFrequency()` limita la frequenza minima (keep-alive) alla massima invece di ricadere a 1 Hz, per ogni flusso; durante la trasmissione il ciclo di invio la limitava già | `src/sacn/sacnsender.cpp` |
| **Scritture oltre il buffer** (upstream): con meno di 512 slot, gli effetti barra verticale e orizzontale scrivevano fino allo slot 511; `setLevel(data, len, start)` con `start` > 0 limitava `len` al numero di slot e non ai slot rimasti | Le scritture si fermano a `m_slotCount`; `setLevel` ignora un `start` fuori dagli slot | `src/sacn/sacnsender.cpp` |
| **Casella Sync della Multi Universe**: durante la trasmissione applicava ogni cifra digitata (scrivendo 12 inviava prima l'indirizzo di sync 1) | Il valore si applica a casella completata (`setKeyboardTracking(false)`) | `src/ui/multiuniverse.cpp` |
| **Frequenza del sync master**: l'intervallo era arrotondato al millisecondo (700 Hz diventavano 1000, 300 Hz 333) | Ogni pacchetto è dovuto un periodo dopo il precedente, misurato con un `QElapsedTimer`; il timer viene armato ogni volta per il pacchetto successivo. Un timer in ritardo recupera al massimo 3 pacchetti, poi i tempi ripartono da quel momento; un cambio di frequenza vale da subito | `src/sacn/sacnsyncmaster.*` |
| **Destinazione del sync master**: un indirizzo unicast scritto male diventava multicast senza avviso | Start rifiuta, con un avviso, una destinazione non vuota che non sia un indirizzo IPv4 valido | `src/ui/syncfaultwindow.cpp` |

## Test

Nuovi test in `tests/test_sender_packets.cpp`:

| Test | Verifica |
|---|---|
| `TransmitTimeoutRestartsWithTheSource` | una sorgente fermata e riavviata trasmette per tutto il suo timeout |
| `PapRateAboveMaxFpsIsCapped` | 0xDD a 40 Hz con Max FPS 20, impostati prima dello Start: 5-13 pacchetti in 0,5 s (circa 10), non 0 o 1 |
| `LevelWritesStayInsideShortPackets` | barre e `setLevel` con `start` > 0 non scrivono oltre gli slot del pacchetto |
| `SyncMasterRateNotRoundedToMilliseconds` | sync master a 400 Hz: almeno 355 Hz (l'arrotondamento dava 333) |

Il test esistente `PrioritiesNeverMixedInOnePacket` chiede 0xDD a 50 Hz con Max FPS 44: ora lo
0xDD gira a circa 44 Hz invece di 1 Hz, e il test passa come prima. Esito della CI in
[test-automatici.md](test-automatici.md).

## Limiti

- Il blocco di un solo runner vale nel processo: due istanze di sACNView possono ancora girare
  insieme.
- Il sync master resta legato a un timer di Qt al millisecondo: la frequenza media è quella
  impostata, ma ogni pacchetto può partire fino a circa 1 ms dopo il suo tempo.
- Verificato solo in CI, non con un ricevitore reale.

## Semplificazione dopo la review (`/simplify`)

Una seconda revisione (riuso, semplicità, efficienza, livello della correzione) ha portato a:

- timer del timeout di trasmissione riusato invece di creato e distrutto a ogni avvio (tre punti di
  cancellazione in meno, nessuna cancellazione dentro il suo stesso segnale);
- frequenza dello 0xDD limitata in `CStreamServer::setSendFrequency()`, per ogni chiamante, invece
  che in un caso speciale della sorgente;
- sync master con una sola scadenza (`m_nextNs`) e un timer armato per il pacchetto successivo:
  circa un risveglio per pacchetto invece di due, e al massimo circa 1 ms di ritardo invece di
  mezzo periodo;
- blocco dei runner con un `std::atomic_bool` (bastava un flag);
- barra verticale scritta a passi di 32 fino a `m_slotCount`, controllo dell'indirizzo del sync
  master senza condizioni ridondanti;
- test più brevi (lo step dei test in CI passa da circa 585 a 583 s) e senza codice duplicato (`between()`, una
  funzione locale per l'ultimo pacchetto).

Lasciati com'erano: il controllo IPv4 ripetuto in cinque punti dell'interfaccia e degli scenari
(un aiuto comune toccherebbe codice fuori da questa modifica, e la finestra Transmit oggi accetta
anche IPv6); un aiuto comune per i due test del sync master; il ripristino della preferenza del
timeout nel `TearDown` di tutti i test.

## Seconda code review (R2.8)

Una seconda code review del branch (13 dicembre 2026) ha trovato quattro problemi, tutti nel
motore di trasmissione e nel runner delle fasi precedenti:

| Problema | Correzione | File |
|---|---|---|
| **Gruppo di sync frenato dall'universo più lento**: il gruppo aspettava ogni universo ancora dentro l'intervallo minimo, così un universo a Max FPS 1 portava a circa 1 Hz anche i cambi di un universo a 44 Hz dello stesso indirizzo di sync | Il gruppo aspetta ancora gli universi dentro l'intervallo minimo (i membri inviati insieme scadono a microsecondi di distanza), tranne quelli con un intervallo più lungo di un universo da inviare: un universo più lento si unisce al gruppo al primo invio dopo il suo intervallo | `src/sacn/sacnsender.cpp` (`TickLoop`) |
| **Sospensione annullata da un guasto a tempo**: Suspend 0x00 (o 0xDD) durante una Pause o un Terminate & Resume veniva tolta alla fine del guasto, con la casella ancora spuntata | `setUniverseSuspended()` annulla il guasto a tempo in corso; se era un Terminate & Resume, toglie il flag Stream_Terminated e il conteggio, così il flusso ripreso non manda altre terminazioni | `src/sacn/sacnsender.cpp` |
| **0xDD terminato in ritardo**: allo stop i 3 Stream_Terminated dello 0xDD seguivano il keep-alive (fino a 2 s); una sorgente riavviata nel frattempo con lo stesso CID (seconda esecuzione di uno scenario, passi stop e start ravvicinati) veniva terminata di nuovo | `DestroyUniverse()` manda i 3 pacchetti di seguito anche sullo 0xDD (`num_suppress_remaining`) | `src/sacn/sacnsender.cpp` |
| **`syncSkip` rimasto dopo lo scenario**: un salto di sequenza non ancora usato restava in attesa e colpiva il primo sync inviato dopo da una finestra Transmit | Il runner registra a parte gli indirizzi dei `syncSkip` e alla fine cancella solo il salto in attesa (`clearSyncSkip()`), senza toccare gli altri guasti dell'indirizzo impostati a mano; anche `clearSyncFault()` cancella il salto | `src/scenario/scenariorunner.cpp`, `src/sacn/sacnsender.*` |

Test nuovi in `tests/test_sender_packets.cpp`: `SyncGroupNotHeldBySlowerUniverse` (dieci cambi a
60 ms su un universo a 44 Hz in gruppo con uno a 2 Hz: almeno nove inviati),
`SuspendDuringTimedFaultStays` (sospensione durante una pausa e durante un Terminate & Resume),
`ClearSyncFaultDropsPendingSkip` (sequenza del sync continua dopo un salto cancellato); in
`StopPerAddressTerminatesBothStreams` i 3 Stream_Terminated dello 0xDD devono uscire entro 300 ms.

La code review ripetuta dopo queste correzioni ha trovato altri sei problemi, corretti nello stesso
commit:

| Problema | Correzione | File |
|---|---|---|
| **Ripetizioni rimaste su un handle riusato**: `CreateUniverse()` non azzerava `num_suppress_remaining`, così un nuovo flusso sullo stesso handle poteva partire prima di avere i dati (per esempio uno 0xDD tutto a 0) o prima della sospensione | `CreateUniverse()` lo azzera; `DestroyUniverse()` lo imposta solo per un flusso esistente | `src/sacn/sacnsender.cpp` |
| **Frequenze vicine nello stesso gruppo**: con la prima correzione un universo a 40 Hz e uno a 44 Hz si mancavano a vicenda e scendevano a circa 22 Hz | L'eccezione vale solo per un universo il cui intervallo finisce oltre un intero intervallo minimo dell'universo da inviare (`ttimer::Remaining()`): frequenze vicine si aspettano e restano alla loro frequenza | `src/sacn/sacnsender.cpp`, `src/sacn/ACNShare/tock.*` |
| **`syncSkip` cancellava i guasti impostati a mano** | Vedi sopra: alla fine solo il salto | `src/scenario/scenariorunner.*` |
| **Livelli a 0 dopo un riavvio della sorgente**: Apply CID (e i cambi di universo, Slot Count, password; la password dalla semplificazione successiva si applica senza riavvio) riavviavano la sorgente con buffer nuovi a 0, mentre la finestra mostrava ancora i fader | `restartSending()` copia i livelli inviati nel nuovo flusso | `src/sacn/sacnsender.*` |
| **Sync master riavviato**: la sequenza ripartiva da 1 con lo stesso CID, e un ricevitore scartava i primi pacchetti come vecchi | Il nuovo flusso continua la sequenza del precedente (`sACNSynchronizationTX::sequence()`), anche dopo un cambio di destinazione o di indirizzo | `src/sacn/sacnsyncmaster.*`, `src/sacn/sacnsynchronization.*` |
| **Sorgente terminata e ripartita entro 500 ms**: il ricevitore di riferimento la riattivava come la stessa sorgente, senza contarla come nuova per LTP e sync | Con Stream_Terminated la sorgente è persa subito (come al timeout); il 2° e 3° Stream_Terminated non la riattivano. Applica le regole già decise (scelta S2 in [scelte-implementative.md](scelte-implementative.md)) | `src/sacn/sacnlistener.*` |

Test nuovi: `SyncGroupCloseRatesKeepTheirRate`, `RestartKeepsLevels`,
`SyncMasterRestartKeepsSequence` (`tests/test_sender_packets.cpp`),
`ReceiverMerge.LtpTerminatedSourceReturnsAsNew` (`tests/test_receiver_merge.cpp`),
`ScenarioRun.SyncSkipOnlyKeepsManualFaults` (`tests/test_scenario.cpp`).

Una terza code review ha trovato quattro problemi del riavvio della sorgente, corretti anch'essi:

| Problema | Correzione | File |
|---|---|---|
| **Un pacchetto a 0 al riavvio**: i livelli venivano riscritti dopo che il nuovo flusso era già segnato da inviare | `startSending()` scrive i livelli salvati nel nuovo buffer prima del primo pacchetto | `src/sacn/sacnsender.*` |
| **Cambio di Slot Count o password: sorgente persa per 1,5 s** nel ricevitore di riferimento, per gli Stream_Terminated del vecchio flusso con lo stesso CID e universo | Con CID e universo invariati il vecchio flusso viene rimosso senza Stream_Terminated | `src/sacn/sacnsender.cpp` |
| **Stop e start ravvicinati con lo stesso CID**: le terminazioni ancora in corso del vecchio flusso terminavano quello nuovo | `CreateUniverse()` rimuove un flusso della stessa sorgente, universo e start code che sta ancora terminando | `src/sacn/sacnsender.cpp` |
| **Apply CID toglieva le sospensioni** (Suspend 0x00 e 0xDD) con le caselle ancora spuntate | Il riavvio mantiene le sospensioni | `src/sacn/sacnsender.cpp` |

Test: `RestartKeepsLevels` (ogni pacchetto del nuovo flusso ha i livelli, nessuno Stream_Terminated
al cambio di Slot Count, sospensione mantenuta) e `QuickRestartNotTerminatedByOldStream`.

La quarta code review ha trovato due problemi, corretti anch'essi:

| Problema | Correzione | File |
|---|---|---|
| **Sorgente terminata riattivata da uno 0xDD**: dopo lo Stream_Terminated dello 0x00 uno 0xDD ancora in arrivo (stop, Terminate & Resume, sorgenti di terzi che continuano lo 0xDD) la riportava nel merge con i livelli vecchi | Una sorgente persa per Stream_Terminated torna solo con un pacchetto 0x00 (`sACNSource::terminated`) | `src/sacn/sacnlistener.cpp`, `src/sacn/streamingacn.h` |
| **Apply CID accettava CID troncati o sbagliati**: `CID::StringToCID()` salta i caratteri non esadecimali e riempie di 0 quelli mancanti, così un CID incollato a metà diventava un CID diverso senza avvisi | Il testo deve essere un UUID completo (`QUuid`, come nel formato degli scenari) | `src/ui/transmitwindow.cpp` |

Test: `ReceiverMerge.LtpTerminatedSourceReturnsAsNew` controlla anche che uno 0xDD dopo la
terminazione non riattivi la sorgente.

## Semplificazione dopo R2.8

Stesso comportamento, meno codice e meno lavoro nel ciclo di trasmissione:

- `TickLoop`, gruppi di sync: le liste del primo passaggio (`m_syncFiring`, `m_syncInside`,
  `m_syncWaiting`) sono membri riusati a ogni giro, senza allocazioni nel ciclo che su Windows non
  dorme; una sola lettura dell'orologio per universo (`ttimer::Remaining()`, 0 = scaduto).
- Cambio della password Pathway Secure: applicata dal pacchetto successivo
  (`CStreamServer::setSecurePassword()`, ora sotto `m_writeMutex`), senza riavviare la sorgente.
- Sync master: la sequenza da continuare sta in un solo posto (`m_lastSequence`).
- Ricevitore: il controllo di Stream_Terminated calcolato una volta; il log della sorgente persa usa
  il CID come `QString`.
- Apply CID: il CID viene dall'UUID in binario (`QUuid::toRfc4122()`), senza passare dal testo.
- La copia della libreria in `Documenti\sACNView\Scenarios\Library` si aggiorna una volta per
  sessione, non a ogni finestra di scelta.
- Test: `RestartKeepsLevels` usa `dataOf()`; `TestSuiteLibrary.FilesAreValid` cerca i file nelle
  risorse compilate invece di leggere `res/testsuite.qrc` come testo.

Non fatte (cambierebbero il comportamento o richiederebbero una ristrutturazione più ampia): una
copia dei livelli dentro `sACNSentUniverse` al posto di `m_restartLevels`; azzerare i livelli di una
sorgente persa per timeout (fatto poi con la terza code review, più sotto); tenere lo stesso flusso del sync master
tra stop e start; un segnale di cambio delle Preferenze al posto di
`UniverseView::refreshMergeControls()`.

La code review dopo la semplificazione ha trovato due problemi, corretti nello stesso commit:

| Problema | Correzione | File |
|---|---|---|
| **Primo pacchetto a 0 all'avvio**: il passo `start` degli scenari e il pulsante Start della finestra Transmit avviavano la sorgente e solo dopo scrivevano i livelli; il primo pacchetto usciva tutto a 0 (in LTP per un attimo il cambio più recente su ogni indirizzo) | `startSending()` riceve i livelli del primo pacchetto e li scrive prima che esca (lo stesso meccanismo del riavvio, `m_startLevels`) | `src/sacn/sacnsender.*`, `src/scenario/scenariorunner.cpp`, `src/ui/transmitwindow.cpp` |
| **Stop in Per-Address e start in Per-Source con lo stesso CID**: lo 0xDD rimasto a terminare mandava i suoi Stream_Terminated mentre la sorgente era di nuovo attiva, e il ricevitore la perdeva | `CreateUniverse()` rimuove un flusso della stessa sorgente e universo che sta terminando, con qualsiasi start code | `src/sacn/sacnsender.cpp` |

Test: `StartWithLevelsFirstPacket` e `QuickRestartPerSourceAfterPerAddress`
(`tests/test_sender_packets.cpp`).

## Terza code review

Code review del branch del 26 dicembre 2026: nove problemi, tutti corretti. Le regole del ricevitore di
riferimento non cambiano.

| Problema | Correzione | File |
|---|---|---|
| **Livelli vecchi nel merge**: una sorgente persa (Stream_Terminated o timeout) che ripartiva contava subito come valida, ma i suoi pacchetti aspettano lo 0xDD per 1,5 s: in quel tempo un cambio di un'altra sorgente riportava nel merge i livelli della trasmissione precedente | Al ritorno la sorgente ha 0 slot: resta fuori dal merge fino al suo primo pacchetto 0x00 accettato | `src/sacn/sacnlistener.cpp` |
| **Valori inviati a ogni cifra** durante la trasmissione: priorità (scrivendo 150 uscivano 1, 15 e 150), slot e frequenza dello 0xDD, indirizzo e frequenza del sync master | Il valore si applica a casella completata (`setKeyboardTracking(false)`) | `src/ui/transmitwindow.cpp`, `src/ui/syncfaultwindow.cpp` |
| **Preferenze di ricezione negli scenari**: 0xDD ignorato, priorità fuori range unite o "solo dati sicuri" facevano fallire test corretti | Il runner imposta anche queste ai valori di riferimento (0xDD usato, fuori range scartate, dati non sicuri ammessi) e alla fine ripristina quelle dell'utente | `src/scenario/scenariorunner.*` |
| **Timeout di trasmissione negli scenari**: fermava le sorgenti a metà prova, senza avviso | Le sorgenti degli scenari lo ignorano (`setTransmitTimeoutEnabled(false)`) | `src/scenario/scenariorunner.cpp`, `src/sacn/sacnsender.*` |
| **Receiver Test, Stop e Start entro mezzo secondo** tra due test: il timer della vecchia esecuzione interrompeva la nuova | Un solo timer della finestra (`m_nextTimer`), fermato a fine esecuzione | `src/ui/receivertestwindow.*` |
| **Merge e Apply sync durante uno scenario**: la Universe View mostrava valori sbagliati e le modifiche si perdevano | Le viste mostrano le impostazioni in uso e i controlli, anche nelle Preferenze, sono disattivati fino alla fine (`ScenarioRunner::isBusy()`) | `src/ui/universeview.cpp`, `src/ui/preferencesdialog.*`, `src/ui/scenariowindow.cpp` |
| **Terminate & Resume con sACN draft**: non terminava niente ma toglieva la spunta delle sospensioni, ancora attive | In draft non fa nulla (non esiste Stream_Terminated) e il pulsante è disattivato | `src/sacn/sacnsender.cpp`, `src/ui/transmitwindow.cpp` |
| **Start da Channel Check o Effects**: il primo pacchetto poteva portare i livelli della scheda Sliders (introdotto con i livelli del primo pacchetto) | I livelli passano a `startSending()` solo dalle schede Sliders e Grid; dalle altre si parte da 0 | `src/ui/transmitwindow.cpp` |
| **Pathway Secure in Per-Address** (difetto precedente): i pacchetti 0xDD non erano firmati con la password della sorgente | Password impostata su entrambi i flussi, anche a trasmissione in corso; azzerata in `CreateUniverse()` | `src/sacn/sacnsender.cpp` |

Corretto anche un difetto vicino: nelle Preferenze la casella delle priorità fuori range non veniva
caricata, quindi ogni OK la disattivava.

Test nuovi (falliscono tutti senza le correzioni): `ReceiverMerge.ReturningSourceDoesNotBringBackOldLevels`,
`ScenarioRun.UserPreferencesDoNotChangeTheResult` (preferenze e timeout),
`SenderPackets.TerminateAndResumeIgnoredInDraft`, `SenderPackets.SecurePasswordOnBothStreams`.

Limiti:

- Le correzioni nelle finestre (caselle, Receiver Test, controlli disattivati, primo pacchetto da Channel
  Check) sono compilate ma non hanno test automatici.
- Se uno scenario parte mentre le Preferenze sono aperte, all'OK le impostazioni di ricezione cambiate in
  quella finestra non vengono applicate.

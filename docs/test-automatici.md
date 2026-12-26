# Test automatici e CI (roadmap R0, ampliati nella fase 1)

## Cosa è stato aggiunto

- **Test di pacchetti del motore di trasmissione** (`tests/test_sender_packets.cpp`): portano nel
  repository i test descritti in [universe-synchronization.md](universe-synchronization.md) e
  [priority-mode-runtime.md](priority-mode-runtime.md), finora eseguiti solo fuori dal repository.
- **Preset CMake** per compilare ed eseguire i test su Windows: build preset e test preset
  `windows-x64-debug-tests` (il configure preset esisteva già).
- **CI solo Windows**: le build Linux e macOS sono disattivate nel workflow (commentate, non
  cancellate) e c'è un nuovo job `tests` che compila ed esegue i test a ogni push.
- `tests/main.cpp` imposta un nome di organizzazione/applicazione proprio, così le preferenze
  lette e salvate dai test non toccano quelle di sACNView.
- `tests/CMakeLists.txt`: WinPcap caricato in modo ritardato come nell'applicazione
  (`/DELAYLOAD:wpcap.dll`). Prima il file copiava le DLL dai target importati, che non hanno
  una DLL associata, e senza caricamento ritardato l'eseguibile non partiva sulle macchine senza
  WinPcap/Npcap: il target dei test non era mai stato compilato su Windows.
- **Diagnostica dei crash** (`tests/main.cpp`, solo Windows): alle prime violazioni di accesso
  stampa lo stack con i simboli (DbgHelp). googletest da solo scrive soltanto
  "SEH exception with code 0xc0000005".
- **Errori come annotazioni in CI**: i log di GitHub Actions si leggono solo con un account; in
  caso di errore i job pubblicano anche le righe di errore di compilazione, i test falliti e gli
  stack dei crash come annotazioni, leggibili senza login
  (`https://api.github.com/repos/FedericoBagnalasta/sacnview/check-runs/<id job>/annotations`).

## Come funzionano i test di pacchetti

- Ogni test crea una o più sorgenti `sACNSentUniverse` in **unicast verso `127.0.0.1`** (e
  `127.0.0.2` per il test con due destinazioni) e cattura i datagrammi con normali `QUdpSocket`
  in ascolto sulla porta 5568 di quegli indirizzi.
- Il parser E1.31 dei test è **indipendente** da quello del codice: legge i campi agli offset
  dello standard (root layer, framing, DMP, pacchetto di sync).
- All'avvio della suite si seleziona l'interfaccia di loopback nelle preferenze, prima che
  `CStreamServer` crei il suo socket.
- Durante l'attesa il test elabora gli eventi Qt (serve al timer dell'handover PAP) e registra
  l'orario di arrivo di ogni pacchetto.
- Universi diversi per ogni test (3101-3802) e filtri per CID, così i pacchetti di
  Stream_Terminated di un test non disturbano il successivo.

| Test | Cosa verifica |
|---|---|
| `SyncPacketFollowsGroupData` | Pacchetti di sync da 49 byte; tra due sync dello stesso indirizzo ci sono i dati di tutti gli universi del gruppo; cambiando solo l'universo 1 il nuovo valore esce; universo non sincronizzato con indirizzo 0 |
| `SyncOffDuringTransmission` | Sync portato a Off durante la trasmissione: indirizzo 0 nei pacchetti di quell'universo, il sync del gruppo continua |
| `OneSyncStreamPerAddressAndDestination` | Un solo sync per indirizzo per ciclo (non uno per sorgente); flussi separati per indirizzo e per destinazione; un unico CID di sync diverso da quelli delle sorgenti; sequenza +1; fermando una sorgente il flusso continua con lo stesso CID e la sequenza non riparte |
| `ForceSynchronizationBit` | Bit 0x20 solo nei pacchetti 0x00 sincronizzati con Force Sync; mai negli 0xDD, nelle sorgenti senza sync o senza richiesta; segue il comando e lo stato del sync durante la trasmissione |
| `PerSourceSendsNoPriorityPackets` | Nessuno 0xDD in modalità Per-Source |
| `FirstPriorityPacketIsNotZero` | Avvio in Per-Address: anche il primo 0xDD porta le priorità richieste |
| `SwitchToPerAddressWhileSending` | Per-Source → Per-Address: 0xDD subito con i valori richiesti; nuovi valori inviati subito; nessuno Stream_Terminated; sequenza continua |
| `SwitchToPerSourceHandover` | Per-Address → Per-Source: 0xDD piatti alla priorità della sorgente, che seguono il cambio di priorità (anche nell'intestazione DMX); ultimo 0xDD dentro l'handover e nessuno dopo; nessuno Stream_Terminated; DMX continuo; sequenza continua |
| `BackToPerAddressDuringHandover` | Ritorno a Per-Address entro l'handover: 0xDD continuo con le priorità per indirizzo |
| `StopPerAddressTerminatesBothStreams` | Stop in Per-Address: 3 Stream_Terminated su 0x00 e su 0xDD, poi più nulla |
| `StopDuringHandoverDoesNotAffectNextSource` | Stop durante l'handover e nuova sorgente: il timer dell'handover non tocca la nuova sorgente |
| `StopSendingTwiceDoesNotTerminateOtherSource` | Regressione: `stopSending()` su una sorgente già ferma non manda Stream_Terminated sulla sorgente che ha riusato il suo handle |
| `StopWithoutTerminateIsSilent` | Fase 1, stop senza Stream_Terminated: dopo lo stop nessun pacchetto 0x00 né 0xDD, nessuno con Stream_Terminated ([fault-injection.md](fault-injection.md)) |
| `PreviewChangesWhileSending` | Fase 1: il bit Preview_Data cambia subito su 0x00 e 0xDD durante la trasmissione, senza riavvio |
| `StopTerminatesAtOnce` | Fase 2: lo stop normale manda i 3 Stream_Terminated su 0x00 subito, non al keep-alive successivo ([fault-injection.md](fault-injection.md)) |
| `SyncSuspendStopsSyncKeepsData`, `SyncEveryNthDataFrame`, `SyncOwnRate`, `SyncDelayAfterData`, `SyncBeforeData`, `SyncDuplicate`, `SyncSequenceJump`, `SyncWithSourceCid`, `SyncMasterStandalone` | Fase 3a, fault injection sul sync (universi 3501-3509): sospensione, frequenza, ritardo, ordine, duplicati, salto di sequenza, CID della sorgente, sync master ([fault-injection-sync.md](fault-injection-sync.md)) |
| `PapSuspendIsSilentAndKeepsDmx`, `DmxSuspendSendsOnlyPriorities`, `StopWhileDmxSuspendedTerminates`, `DmxStartDelaySendsPrioritiesFirst`, `PapSlotCountDiffersFromDmx`, `PapKeepAliveRate` | Fase 3b, PAP avanzato (universi 3601-3606): 0xDD e 0x00 sospesi, stop con 0x00 sospeso, 0xDD prima dello 0x00, Slot Count dello 0xDD, keep-alive dello 0xDD ([pap-avanzato.md](pap-avanzato.md)) |
| `SourcePauseResumesAlone`, `TerminateAndResume`, `SenderSequenceFaults.Drop`/`Jump`/`Duplicate`/`Old`/`Reset`, `SourcePriorityAbove200` | Fase 3c, fault injection sulle sorgenti (universi 3701-3708): pausa con ripresa da sola, Stream_Terminated e ripresa, anomalie di sequenza, priorità oltre 200 ([fault-injection.md](fault-injection.md)) |
| `LevelsNeverMixedInOnePacket`, `PrioritiesNeverMixedInOnePacket` | Lock sui buffer di trasmissione (universi 3801-3802): nessun pacchetto 0x00 o 0xDD con una parte di due frame mentre i valori cambiano di continuo ([lock-buffer-trasmissione.md](lock-buffer-trasmissione.md)) |

**Test del ricevitore** (fase 1, `tests/test_receiver_merge.cpp`): 25 test del merge HTP/LTP, della
comparsa e perdita delle sorgenti (Preview, Stream_Terminated, timeout), del
sync applicato in ricezione e dell'esportazione CSV. Non usano la rete: il listener non viene
avviato e riceve datagrammi costruiti nel test tramite `processDatagram()`. Elenco e dettagli in
[ricevitore-di-riferimento.md](ricevitore-di-riferimento.md).

**Test degli scenari** (fasi 2-4, `tests/test_scenario.cpp`): 9 test del formato JSON, 11 esecuzioni
su loopback (sorgenti vere in unicast verso `127.0.0.3`, listener alimentati da un socket UDP) e
2 test della libreria del test del ricevitore (R2.5, [test-ricevitore.md](test-ricevitore.md)):
`TestSuiteLibrary.ReferenceResultsHold` esegue tutti i 41 test della libreria sul ricevitore di
riferimento (circa 293 s; 87 s prima dei casi limite di R2.6, [test-ricevitore-casi-limite.md](test-ricevitore-casi-limite.md)). Le esecuzioni comprendono i criteri di accettazione di R2 (l'esempio passa in LTP 10 volte di seguito, circa 72 s,
e fallisce in HTP), di R3 (sync sospeso con Force_Sync 0 e 1), di R4.2 (stop silenzioso dello 0xDD) e di R5 (sorgente vincente in pausa e con Stream_Terminated). Il socket su `127.0.0.3:5568` può subire gli stessi furti di datagrammi dei test
di pacchetti se un altro programma riceve sACN in unicast. Dettagli in [scenari.md](scenari.md).

Le tolleranze sui tempi sono ampie (centinaia di ms) perché i runner della CI hanno tempi
irregolari. I test di pacchetti durano circa un minuto.

**Pacchetti a cavallo di un cambio.** Un pacchetto inviato un istante prima di un cambio (per
esempio il keep-alive dello 0xDD) può essere letto un istante dopo. Per i primi
`kSettleMs` = 50 ms dopo un cambio i test accettano quindi sia il contenuto vecchio sia il nuovo,
e richiedono che il contenuto nuovo arrivi entro 300 ms. Le attese tra un cambio e l'altro non
sono multipli di 1 s, per non coincidere con l'intervallo dello 0xDD. Le prime esecuzioni in CI
fallivano proprio per questo, su un solo pacchetto.

## Esito

Tutti i test passano in CI (GitHub Actions, `windows-2022`, Qt 6.8.3, MSVC 2022, Debug): 51 test
di pacchetti, 24 del ricevitore, 21 degli scenari e gli 8 dell'upstream. Lo step dei test dura
circa 610 s (585 s prima delle correzioni di R2.8, 578 s prima di quelle di R2.7, 370 s prima dei casi limite del catalogo, R2.6; 268 s prima del test del ricevitore, 263 s prima del salvataggio delle finestre
Transmit, 260 s prima del lock sui buffer,
230 s prima della fase 3c, 206 s prima della 3b, 175 s prima della 3a, 86 s prima della fase 2, 65 s
prima della fase 1): circa 72 s sono le 10 esecuzioni del criterio di accettazione di R2 e circa
293 s i 41 test della libreria del test del ricevitore.

Nella prima esecuzione dei casi limite (R2.6) cinque test non passavano sul ricevitore di
riferimento, per errori dei test: un "cambio" LTP a un valore già presente (28); i test di sync
aspettavano il rilascio subito dopo la ripresa del sync, che invece parte solo con il pacchetto
dati successivo (36, 37, 38: ora la sorgente cambia l'indirizzo 512 dopo ogni ripresa); il
riferimento accetta i livelli di una sorgente partita con il solo 0xDD solo dopo lo 0xDD seguente
(21: controllo spostato). Il test 41 (matrice LTP) è fallito in due esecuzioni su tre: con circa
100 passi `levels` allo stesso istante il runner resta indietro e l'ultimo pacchetto di A può
arrivare dopo il cambio di B, 100 ms più tardi (indirizzi 92, 94, 96 vinti da A). Ora le tre fasi
dei cambi distano 300-400 ms; nelle due matrici anche 0xDD a 10 Hz e controlli più tardi. In R2.8
è fallito ancora una volta (indirizzo 96): le fasi della matrice LTP ora distano 1 s (1800, 2800 e
3800 ms, controlli a 4300 ms). Il 13 dicembre è fallito anche il test 40 (matrice HTP, controllo
partito 170 ms in ritardo): ora i suoi controlli sono 1,5 s dopo i cambi (3300 ms).

Nelle prime esecuzioni del test del ricevitore (R2.5) fallivano i test dei segnaposto `{uN}`:
l'espressione regolare aveva perso le barre rovesciate scrivendo il file dalla shell (ora è una
stringa raw); poi `CheckPausesTimeline` si aspettava per `{u1}` l'universo 4350 in uno scenario non
spostato (corretto il test: `{u4350}`).

Nella prima esecuzione della fase 3a `SyncSequenceJump` falliva per un errore del test: il salto
cadeva sul primo sync analizzato, senza un sync precedente con cui confrontarlo. Ora il test
confronta tutti i sync catturati, a partire da quelli dell'avvio.

Allo stesso modo, nella prima esecuzione della fase 3b `PapSlotCountDiffersFromDmx` cercava il nuovo
0xDD solo 50 ms dopo il cambio di Slot Count: il primo pacchetto parte subito e il keep-alive
successivo dopo 1 s, oltre la finestra osservata. Ora il test considera ogni 0xDD dopo il cambio.

Nella prima esecuzione della fase 3c falliva `ScenarioFormat.RejectsInvalidScenarios`: si aspettava
che la priorità 201 fosse rifiutata, mentre ora gli scenari accettano fino a 255 (R5.7, scelta G9).
Il test ora controlla il rifiuto di 256.

Con il lock sui buffer di trasmissione, nella prima esecuzione il primo 0xDD di
`DmxStartDelaySendsPrioritiesFirst` è uscito dopo 120 ms invece che entro 100: su Windows il thread
di trasmissione riprendeva subito il lock e chi scriveva aspettava. Corretto con la cessione del
turno nel `TickLoop` ([lock-buffer-trasmissione.md](lock-buffer-trasmissione.md)).

## Osservazioni sul codice emerse dai test

- **Gruppi di sync incompleti su Windows (corretto).** `SyncPacketFollowsGroupData` mostrava
  pacchetti di sync preceduti dai dati di un solo universo del gruppo: i timer dell'intervallo
  minimo di universi inviati insieme scadono a microsecondi di distanza e il `TickLoop` di Windows,
  che non dorme, inviava il primo da solo. Ora il gruppo aspetta tutti i membri. Dettagli in
  [universe-synchronization.md](universe-synchronization.md).

- **Scritture dei buffer senza lock (corretto dopo la fase 3).** `sACNSentUniverse` scriveva i
  livelli e le priorità per indirizzo direttamente nel buffer del pacchetto (`setLevel()`,
  `writePriorityBuffer()`) senza `m_writeMutex`, mentre `TickLoop` poteva inviare lo stesso
  buffer: un pacchetto poteva uscire con una parte dei valori vecchi e una dei nuovi. Il
  comportamento c'era già nell'upstream per i livelli. Ora le scritture avvengono sotto lo stesso
  lock del `TickLoop` (`CStreamServer::editUniverse()`); test `LevelsNeverMixedInOnePacket` e
  `PrioritiesNeverMixedInOnePacket`. Dettagli in [lock-buffer-trasmissione.md](lock-buffer-trasmissione.md).
- **Errori trovati dalla code review (corretti, R2.7).** Timer del timeout di trasmissione non fermato allo stop, frequenza dello 0xDD oltre Max FPS ricaduta a 1 Hz, scritture oltre il buffer con meno di 512 slot, sync master arrotondato al millisecondo: test `TransmitTimeoutRestartsWithTheSource`, `PapRateAboveMaxFpsIsCapped`, `LevelWritesStayInsideShortPackets`, `SyncMasterRateNotRoundedToMilliseconds`. Dettagli in [correzioni-review.md](correzioni-review.md).
- **Overload di `setLevel()`**: `setLevel(0, 77)` chiama `setLevel(const quint8 * data, int len)`
  con `data = nullptr` (0 è una costante puntatore nullo), non `setLevel(quint16, quint8)`, e va
  in crash. Nei test si usano tipi espliciti; nel codice dell'applicazione le chiamate passano
  variabili tipizzate, quindi il problema non si presenta, ma l'API resta facile da sbagliare.
- **Cambio di priorità ignorato in ricezione (corretto, fase 2).** Lo scenario
  `PriorityPreviewAndStopActions` ha mostrato che il listener rifondeva solo gli indirizzi con
  livelli cambiati: una nuova priorità della sorgente restava ignorata fino a un cambio di livello.
  Ora il cambio di priorità rifonde tutto l'universo.
- **Stream_Terminated in ritardo (corretto, fase 2).** Lo stesso scenario ha mostrato che lo stop
  impostava solo il flag: il primo pacchetto terminato partiva al keep-alive successivo, fino a
  ~850 ms dopo. Ora parte subito (`CStreamServer::DestroyUniverse()`).

## Come si eseguono

**In CI**: job `tests` del workflow `Build`, a ogni push. Risultato nella pagina Actions del
repository.

**In locale (Windows)**, con i prerequisiti di [build-windows.md](build-windows.md), dalla
cartella del repository in un "x64 Native Tools Command Prompt for VS 2022":

```
set QT_ROOT_DIR=C:\Qt\6.8.3\msvc2022_64
cmake --preset windows-x64-debug-tests
cmake --build --preset windows-x64-debug-tests
ctest --preset windows-x64-debug-tests
```

Il configure scarica googletest (serve la rete). Con un sACNView aperto che riceve sACN, i test
possono perdere pacchetti: chiuderlo prima.

## Limiti

- Solo Windows: la CI non compila più Linux e macOS, e i test non sono mai stati eseguiti su
  quelle piattaforme.
- I test verificano il motore di trasmissione, non le finestre (Transmit, Multi Universe): la
  logica di interfaccia è ancora verificata solo a mano.
- Dipendono dai tempi reali (handover di 3 s, keep-alive, terminazioni): su una macchina molto
  carica possono fallire senza un vero errore. In quel caso rilanciarli prima di indagare.

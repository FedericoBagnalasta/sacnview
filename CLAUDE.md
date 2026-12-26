# CLAUDE.md — fork sACNView

Fork di `docsteer/sacnview`. Lavoro sul branch `feature/universe-sync-tx`. Documentazione in italiano, codice e commenti in inglese.

## Dove sta cosa
- `src/sacn/sacnsender.*`: `CStreamServer` (thread `TickLoop`, unico socket TX) e `sACNSentUniverse` (una sorgente).
- `src/sacn/sacnsynchronization.*`: pacchetti di sync TX/RX. `src/sacn/sacnsyncmaster.*`: sync master autonomo. `src/sacn/sacnlistener.*`: ricezione.
- Fault injection sul sync: `CStreamServer::SyncFault` (guasti per indirizzo di sync, applicati nel `TickLoop`), finestra `src/ui/syncfaultwindow.*` (visibile solo con "Advanced test mode" nelle Preferenze).
- `src/ui/transmitwindow.*` + `ui/transmitwindow.ui` (riquadri Advanced PAP e Source faults costruiti nel codice, `setupAdvancedPap()` e `setupSourceFaults()`, visibili solo in modalità test avanzata come Stop (timeout)), `src/ui/multiuniverse.*`.
- `src/models/mergeresultexport.*`: CSV del risultato del merge.
- `src/scenario/scenario.*` (formato JSON, passi `check`/`note`, `retarget()`, `Scenario::fromConfiguration()` per le finestre Transmit salvate come scenario) e `src/scenario/scenariorunner.*` (esecuzione, `ScenarioReceiver`); finestra `src/ui/scenariowindow.*` (pulsante From Transmit..., che legge `transmitwindow::scenarioSource()`); esempi in `docs/scenari/`.
- Test del ricevitore (R2.5): finestra `src/ui/receivertestwindow.*` (costruita nel codice), libreria `src/scenario/testsuite.*` e `res/testsuite/*.json` (ogni file va anche in `res/testsuite.qrc`, prefisso `/`: i file stanno in `:/testsuite/`; `TestSuiteLibrary.ReferenceResultsHold` li esegue tutti sul ricevitore di riferimento). I test 15-41 vengono dal catalogo `sACN_receiver_casi_limite_1.xlsx` (R2.6): mappatura caso per caso e divergenze in `docs/test-ricevitore-casi-limite.md`; `40-`/`41-merge-matrix-*.json` sono generati dal foglio Combinazioni_Merge (se il foglio cambia vanno rigenerati). Dove il catalogo contraddice una regola del ricevitore di riferimento, nei test solo la domanda, senza `expect`.
- Cartella degli scenari dell'utente: `Documenti\sACNView\Scenarios`, con la copia della libreria in `Library` (`TestSuite::scenariosFolder()`, `libraryFolder()`, `lastFolder()`): da lì partono i dialoghi Load..., From Transmit... e Add folder....
- Universe View: Merge (HTP/LTP) e Apply sync sono le impostazioni globali delle Preferenze (`UniverseView::refreshMergeControls()` allinea le viste aperte).
- `docs/`: un file per funzione + `docs/storico-commit.md`; piano di lavoro in `docs/roadmap.md`; scelte del ricevitore di riferimento (decise, confermate, arbitrarie, ereditate) in `docs/scelte-implementative.md`: aggiornarlo quando una scelta cambia o viene confermata.

## Regole da rispettare
- Sync e Force Sync solo con E1.31 ratified e start code 0x00; altrove indirizzo 0 e bit 0.
- Sync: un flusso per (indirizzo, destinazione) con `m_syncCid`, inviato dopo i dati sullo stesso socket. Eccezioni solo come guasti voluti (`SyncFault`, `docs/fault-injection-sync.md`): senza guasti il comportamento non cambia.
- Gruppi di sync: un gruppo aspetta gli universi ancora dentro l'intervallo minimo, tranne quelli a cui manca più di un intero intervallo minimo di un universo da inviare (`ttimer::Remaining()`; frequenze vicine si aspettano) (`m_syncWaiting` nel `TickLoop`): su Windows il ciclo non dorme e i timer scadono a microsecondi di distanza; un universo più lento non deve frenare gli altri.
- Mai Stream_Terminated su un flusso 0xDD a trasmissione in corso (manda in perdita dati l'intera sorgente): usa `RemoveUniverse()`. Un riavvio con stesso CID e universo (`restartSending()`) non manda Stream_Terminated; `CreateUniverse()` rimuove un flusso della stessa sorgente e universo che sta ancora terminando (qualsiasi start code). `startSending(preview, levels)` scrive i livelli prima del primo pacchetto. Allo stop i 3 Stream_Terminated escono di seguito anche sullo 0xDD (`num_suppress_remaining` in `DestroyUniverse()`). Eccezione voluta: `stopSending(false)` ("Stop (timeout)") ferma tutto senza Stream_Terminated. Anche `terminateAndResume()` (fault injection R5.2) termina solo lo 0x00 e sospende lo 0xDD.
- Ricezione (`docs/ricevitore-di-riferimento.md`): LTP = ultimo cambio di livello per indirizzo, solo tra le sorgenti alla priorità più alta; nuova sorgente = cambio più recente; un cambio di priorità non è un cambio LTP; ordine = ordine di arrivo (`m_arrivalCounter`, `ltp_stamp`). Sync: non sincronizzata fino al primo sync del suo indirizzo; sync perso dopo 2,5 s: Force_Sync 0 trattiene, Force_Sync 1 esce; ogni uscita dal sync scarta i livelli trattenuti (`leaveSyncMode()`). Sorgenti: niente hold last look (`m_ssHLL` = 0: fuori dal merge al timeout di 2,5 s o subito con Stream_Terminated), dati Preview mai nel merge. Regole decise dal proprietario: non cambiarle senza chiedere.
- Scenari: il runner vive nel suo thread (crea lì le sorgenti); `CStreamServer` va creato nel thread GUI prima (`ScenarioWindow` lo fa). Un solo runner alla volta (`ScenarioRunner::s_busy`): un secondo `start()` termina subito come interrotto. Le Preferenze di ricezione impostate da uno scenario vanno sempre ripristinate (`ScenarioRunner::finish()`) e non si modificano finché gira (`ScenarioRunner::isBusy()`), e i guasti del sync impostati dallo scenario tolti a fine esecuzione (`resetSyncInjection()`).
- Passi `check` (R2.5): fermano la timeline dello scenario (`m_pausedMs`), non le sorgenti né i timeout del dispositivo: nei test vanno posti solo in stati stabili; i comportamenti a tempo si annunciano con `note` e si chiedono dopo. Nel runner sono disattivati per default (`setManualChecks()`).
- `sACNListener::synchronize` va collegato sempre in coda (`Qt::QueuedConnection`): con indirizzo di sync = universo del listener una connessione diretta va in deadlock su `m_processMutex`.
- Gli handle di `CStreamServer` vengono riusati: non usarli dopo lo stop. Ogni stato per universo (es. `suspended`) va azzerato in `CreateUniverse()`.
- Buffer dei pacchetti (livelli, 0xDD, intestazione): scriverli solo sotto `m_writeMutex`, per i dati con `CStreamServer::editUniverse()`; la funzione passata non deve chiamare `CStreamServer` (lock non ricorsivo). Scrivere senza lock fa uscire pacchetti misti.
- Sospensione di un flusso (`setUniverseSuspended`, fault injection): va impostata prima del primo `SetUniverseDirty()`, altrimenti il `TickLoop` può inviare un pacchetto nel frattempo; `DestroyUniverse()` la toglie perché i Stream_Terminated escano. Una sospensione o ripresa esplicita annulla il guasto a tempo in corso (`suspendFor`, `terminateAndResume`).
- Finestra Transmit: durante la trasmissione `setUniverseOptsEnabled()` disattiva i figli di `frSourceOpts` uno per uno; i controlli modificabili dal vivo vanno in `liveEditable`.
- `moc`: nelle sezioni `slots` solo slot; `slots` è una macro, non usarla come nome.

## Build e verifica
- Solo Windows: non tentare build Linux o macOS. Nella CI (`.github/workflows/build.yml`) sono commentate. Unica eccezione: la build locale in WSL (`~/sacnview`, `~/sacnview-build`) con cui il proprietario usa l'app senza il blocco di Smart App Control (`docs/avvio-windows.md`), avviata da `install/wsl/avvia-sacnview.ps1` (apre l'UDP 5568 verso WSL solo mentre l'app è aperta; file solo ASCII).
- Avvio su Windows (`docs/avvio-windows.md`): le build non sono firmate e Smart App Control può bloccare una build nuova finché Microsoft non la giudica attendibile. `sACNView.exe` e l'installer hanno le informazioni di versione (`res/sacnview_version.rc.in`, `VIProductVersion` in `install/win64/install.nsi`), controllate dal job `build`; la CI pubblica anche `sACNView_<commit>_portable.zip`. Niente firma digitale (scelta del proprietario).
- Servono Qt 6 recente (la 6.4 fallisce sulle macro di traduzione) e i submodule `libs/blake2` e `themes/Qt-Frameless-Window-DarkStyle` (`tools/depot_tools` non serve).
- Verifica di riferimento: la CI, job `build` (app + installer) e job `tests` (`ctest --preset windows-x64-debug-tests`). Dettagli in `docs/test-automatici.md`.
- Ogni modifica al motore di trasmissione/ricezione va coperta da test in `tests/` (i test di pacchetti su loopback sono in `tests/test_sender_packets.cpp`; quelli del ricevitore in `tests/test_receiver_merge.cpp`, con un listener non avviato alimentato da `processDatagram()`, senza socket; quelli degli scenari in `tests/test_scenario.cpp`, con sorgenti vere in unicast verso 127.0.0.3 e `LoopbackReceiver`).
- I log della CI richiedono login: gli errori sono pubblicati come annotazioni, leggibili con `GET https://api.github.com/repos/FedericoBagnalasta/sacnview/check-runs/<id job>/annotations` (API pubblica, limite 60 richieste/ora senza token: non interrogarla più di una volta ogni 2 minuti).
- Per iterare sulla CI senza sporcare il branch: push su un branch temporaneo (`git push -f origin HEAD:refs/heads/ci/<nome>`), poi un solo commit pulito su `feature/universe-sync-tx` e cancellazione del branch temporaneo.
- Nei test: `setLevel(0, x)` sceglie l'overload con puntatore (crash); usare tipi espliciti.

### Build Windows
Comandi della CI, verificati lì (non ancora su un PC di sviluppo). Dettagli in `docs/build-windows.md`.
1. Prerequisiti: Visual Studio 2022 (C++), Qt 6.8.3+ `msvc2022_64` con Qt Multimedia, CMake, Git; NSIS + plugin SimpleFW solo per l'installer.
2. `git clone --recurse-submodules -b feature/universe-sync-tx https://github.com/FedericoBagnalasta/sacnview.git`
3. `set QT_ROOT_DIR=C:\Qt\6.8.3\msvc2022_64`, poi "x64 Native Tools Command Prompt for VS 2022" (non x86).
4. `cmake --preset windows-x64-release-installer` (oppure `windows-x64-release` / `windows-x64-debug`).
5. `cmake --build --preset windows-x64-release-installer` (non `cmake --build .`: con il generatore Visual Studio compila Debug); l'installer esce in `install\win64\sACNView_<versione>.exe` se `makensis` è nel `PATH`.
6. Test: `cmake --preset windows-x64-debug-tests`, `cmake --build --preset windows-x64-debug-tests`, `ctest --preset windows-x64-debug-tests`.

## A ogni commit
1. Aggiorna o crea `docs/<funzione>.md`: cosa cambia, come funziona, test eseguiti, limiti.
2. Aggiungi la riga in `docs/storico-commit.md`: il commit corrente è "(questo commit)", il commit successivo la sostituisce con l'hash.
3. Copia i documenti nel Project "sACN View" (`claude/*.md`, già con l'hash).
4. Aggiorna questo file se cambiano struttura, regole o procedura.
5. Commit con autore l'identità git configurata nel repository (il proprietario del fork) come **unico autore**: niente `Co-Authored-By`, niente riga `Claude-Session`, niente "Claude" come autore. Push su `feature/universe-sync-tx`.
6. Se il punto 3 non è eseguibile dalla sessione, segnalarlo: i documenti vanno copiati a mano.

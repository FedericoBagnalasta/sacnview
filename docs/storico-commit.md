# Storico dei commit — branch `feature/universe-sync-tx`

Modifiche di questo fork rispetto a sACNView upstream (`docsteer/sacnview`, ultimo commit upstream
incluso: `9eac6e0` "#390 Correct MacOS Signing"). Dal più vecchio al più recente.

| Commit | Contenuto | Documentazione |
|---|---|---|
| `6d6f5d7` | Prima implementazione della trasmissione sincronizzata (E1.31-2018 sez. 11): Synchronization Address nei pacchetti dati, gruppi di sync nel `TickLoop`, pacchetti di sync dopo i dati, UI Transmit e Multi Universe, correzioni byte order e lunghezza 49 byte. Un flusso di sync per ogni sorgente (CID). | [universe-synchronization.md](universe-synchronization.md) |
| `57bcff5` | CI: nome dell'installer Windows allineato a `install.nsi` (`sACNView_<version>.exe`). | — |
| `f22ac21` | Un solo flusso di sync per (sync address, destinazione), condiviso da tutte le sorgenti, con CID dedicato `m_syncCid`. | [universe-synchronization.md](universe-synchronization.md) |
| `e64e9de` | Bit Force_Synchronization: pulsante **Force Sync** nella finestra Transmit, modificabile anche durante la trasmissione; il bit esce solo per universi sincronizzati. | [universe-synchronization.md](universe-synchronization.md) |
| `8b21d8c` | Cambio Per-Source ↔ Per-Address durante la trasmissione, con passaggio a Per-Source senza Stream_Terminated (valori 0xDD piatti per 3 s, poi chiusura silenziosa); priorità per indirizzo e priorità della sorgente modificabili durante la trasmissione. Correzioni: `stopSending()` su sorgente ferma terminava un'altra sorgente; primo pacchetto 0xDD a zero; copia di 512 byte in un buffer 0xDD più corto. | [priority-mode-runtime.md](priority-mode-runtime.md) |
| `3c5a4e6` | Aggiunto `CLAUDE.md` (struttura, regole, verifica e procedura per le modifiche future). | [../CLAUDE.md](../CLAUDE.md) |
| `56badcd` | Guida alla build Windows (CMake + preset, Qt 6.8.3+, NSIS opzionale), **generata da Claude** da README, preset e CI e non verificata su Windows; sintesi in `CLAUDE.md`. | [build-windows.md](build-windows.md) |
| `cfe3af4` | Roadmap delle funzioni mancanti per il test di ricevitori (R0–R7: fondamenta e test, ricevitore di riferimento con sync applicato e merge HTP/LTP, sequencer di scenari, fault injection su sync/PAP/sorgenti, acquisizione dell'uscita del DUT, log e report). Nessuna modifica al codice. `CLAUDE.md`: commit con il solo autore del repository. | [roadmap.md](roadmap.md) |
| `cb2761b` | **R0 — fondamenta.** 12 test di pacchetti del motore di trasmissione su loopback (`tests/test_sender_packets.cpp`: sync, Force Sync, cambio Per-Source/Per-Address con handover, regressione `stopSending()`); preset CMake di build e test `windows-x64-debug-tests`; CI solo Windows con job `tests` ed errori pubblicati come annotazioni; diagnostica dei crash nei test; `tests/CMakeLists.txt` corretto (WinPcap a caricamento ritardato: il target dei test non si compilava). Correzione emersa dai test: i gruppi di sync aspettano che tutti gli universi abbiano superato l'intervallo minimo (su Windows il primo universo partiva da solo). Guida di build: build preset al posto di `cmake --build .` (che compila Debug). | [test-automatici.md](test-automatici.md), [universe-synchronization.md](universe-synchronization.md), [build-windows.md](build-windows.md) |
| `5c6c9ac` | **Fase 1 — ricevitore di riferimento (R1) e quick win.** Ricezione: merge HTP/LTP selezionabile nelle Preferenze (LTP "ultimo cambio", per indirizzo, solo tra le sorgenti alla priorità più alta); Universe Synchronization applicata in ricezione (opzione, spenta di default) con lettura del bit Force_Synchronization e scarto dei livelli trattenuti all'uscita dal sync; stato del sync nella colonna Sync delle sorgenti; esportazione CSV del risultato del merge. Trasmissione: pulsante "Stop (timeout)" senza Stream_Terminated, Preview modificabile durante la trasmissione (e mantenuto nei riavvii interni della sorgente), colonna Force Sync nella Multi Universe. 18 test del ricevitore (`tests/test_receiver_merge.cpp`) e 2 test di pacchetti nuovi. | [ricevitore-di-riferimento.md](ricevitore-di-riferimento.md), [fault-injection.md](fault-injection.md), [universe-synchronization.md](universe-synchronization.md), [test-automatici.md](test-automatici.md), [roadmap.md](roadmap.md) |
| `1d36526` | Registro delle scelte della fase 1 (`docs/scelte-implementative.md`): per ogni scelta l'origine (decisa, confermata, arbitraria, ereditata dall'upstream) e dove si cambia, con l'elenco di quelle da rivedere. Registrate le conferme del proprietario su timeout della sorgente, definizione del cambio LTP e sorgente che torna. Nessuna modifica al codice. | [scelte-implementative.md](scelte-implementative.md), [ricevitore-di-riferimento.md](ricevitore-di-riferimento.md) |
| *(questo commit)* | **Sorgenti come nel ricevitore in prova.** Niente hold last look: una sorgente esce dal merge al timeout di 2,5 s o subito con Stream_Terminated (`m_ssHLL` = 0, merge immediato sul pacchetto terminato, controllo di scadenza prima del merge). Dati Preview mai nel merge, sorgente visibile con l'opzione "Show Blind/Visualizer sources (never merged)"; uscendo da Preview è nuova per l'LTP. Confermato che il cambio di priorità non entra nell'ordine LTP. 4 test del ricevitore nuovi (22 in tutto). | [scelte-implementative.md](scelte-implementative.md), [ricevitore-di-riferimento.md](ricevitore-di-riferimento.md), [test-automatici.md](test-automatici.md) |

## Stato attuale (riepilogo)

- **Trasmissione sincronizzata**: Sync Universe e Force Sync nelle finestre Transmit e Multi
  Universe; un flusso di sync per indirizzo e destinazione, con CID dedicato.
- **Priorità**: modalità Per-Source / Per-Address, priorità per indirizzo e priorità della sorgente
  modificabili durante la trasmissione nella finestra Transmit.
- **Ricevitore di riferimento**: merge HTP o LTP, Universe Synchronization applicata in ricezione
  (opzionale), esportazione CSV del merge.
- **Fault injection**: stop senza Stream_Terminated, Preview modificabile durante la trasmissione.
- **Build Windows**: comandi verificati dalla CI in `docs/build-windows.md` (non ancora su un PC di sviluppo).
- **Prossimi passi**: piano di lavoro in `docs/roadmap.md` (fasi 0 e 1 completate; la fase 2 è il
  sequencer di scenari).
- **Verifica**: CI GitHub Actions solo Windows: job `build` (applicazione e installer) e job
  `tests` (test di pacchetti, test del ricevitore e test dell'upstream), vedi
  `docs/test-automatici.md`. La logica delle finestre è ancora verificata solo a mano. Linux e
  macOS non vengono compilati.

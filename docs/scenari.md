# Scenari di test (roadmap R2, fase 2)

Un test si descrive in un file JSON e si riesegue identico: più sorgenti, azioni a tempi precisi e
risultati attesi, verificati sul ricevitore di riferimento di sACNView (R1,
[ricevitore-di-riferimento.md](ricevitore-di-riferimento.md)).

## Cosa è stato aggiunto

- **Finestra Scenario** (pulsante "Scenario" nella barra a sinistra):
  - **From Transmit...** salva come scenario la configurazione delle finestre Transmit aperte e lo
    carica ([scenario-da-transmit.md](scenario-da-transmit.md));
  - **Load...** e **Reload** caricano un file `.json`; gli errori indicano il passo e la chiave.
    **Load...** parte dall'ultima cartella usata; la prima volta da
    `Documenti\sACNView\Scenarios\Library`, la copia dei test della libreria integrata (vedi
    [test-ricevitore.md](test-ricevitore.md)). **From Transmit...** propone di salvare in
    `Documenti\sACNView\Scenarios`;
  - **Runs**: quante esecuzioni consecutive;
  - **Reference receiver merge**: la modalità dello scenario, oppure HTP o LTP al suo posto (per
    esempio, per vedere che uno scenario LTP fallisce in HTP);
  - **Start** e **Stop**; la tabella mostra per ogni passo il ritardo e, per i controlli, l'esito
    e il valore letto; sotto, il log;
  - **Save Report...** salva in CSV ogni passo eseguito: esecuzione, passo, tempo previsto ed
    effettivo, ritardo, azione, esito, dettaglio.
- **Codice**: `src/scenario/scenario.*` (formato, lettura e scrittura JSON),
  `src/scenario/scenariorunner.*` (esecuzione e verifica), `src/ui/scenariowindow.*` e
  `ui/scenariowindow.ui`.
- **Esempio**: [scenari/ltp-due-sorgenti.json](scenari/ltp-due-sorgenti.json).

## Formato

```json
{
  "name": "LTP - due sorgenti alla stessa priorità",
  "description": "testo libero",
  "receiver": { "merge": "ltp", "sync": false, "preroll": 2000 },
  "sources": {
    "A": { "universe": 1, "priority": 100, "name": "Scenario A" },
    "B": { "universe": 1, "priority": 100, "name": "Scenario B" }
  },
  "steps": [
    { "t": 0,    "do": "start", "source": ["A", "B"] },
    { "t": 1800, "do": "levels", "source": "A", "range": [1, 10], "value": 200 },
    { "t": 2000, "do": "levels", "source": "B", "range": [1, 10], "value": 50 },
    { "t": 2300, "expect": { "universe": 1, "range": [1, 10], "value": 50, "source": "B" } },
    { "t": 2400, "do": "stop", "source": "B", "terminate": false },
    { "t": 5600, "expect": { "universe": 1, "range": [1, 10], "value": 200, "source": "A" } }
  ]
}
```

Le chiavi sconosciute sono un errore, per non perdere un refuso.

**`receiver`** (facoltativo): il ricevitore di riferimento durante lo scenario.

| Chiave | Valori | Default |
|---|---|---|
| `merge` | `"htp"`, `"ltp"` | `"htp"` |
| `sync` | Universe Synchronization applicata in ricezione | `false` |
| `preroll` | ms di ascolto prima di t = 0 (0-60000) | 2000 |

Le Preferenze di ricezione vengono impostate all'avvio e ripristinate alla fine: modalità di merge e sync dallo
scenario, 0xDD usato, priorità fuori range scartate, dati non sicuri ammessi. Finché lo scenario gira non si possono
modificare. Il timeout di trasmissione delle Preferenze non ferma le sorgenti dello scenario.

**`sources`**: una voce per sorgente; la chiave è l'identificativo usato nei passi.

| Chiave | Valori | Default |
|---|---|---|
| `universe` | 1-63999 | obbligatoria |
| `name` | nome sulla rete | l'identificativo |
| `priority` | 0-255 (201-255 non valide in E1.31, ammesse per i test) | 100 |
| `priorityMode` | `"perSource"`, `"perAddress"` (0xDD) | `"perSource"` |
| `pap` | priorità per indirizzo: un numero (tutti gli indirizzi) o una lista di `{ "range": [da, a] \| "address": n, "value": 0-255 }` (201-255 non valide in E1.31, ammesse per i test) | `priority` su tutti |
| `sync` | indirizzo di sync, 0 = nessuno | 0 |
| `forceSync` | bit Force_Synchronization | `false` |
| `slotCount` | 1-512 | 512 |
| `unicast` | indirizzo IPv4; assente = multicast | multicast |
| `preview` | bit Preview_Data all'avvio | `false` |
| `dmxStartDelay` | ms di attesa dello 0x00 all'avvio (lo 0xDD parte prima) | 0 |
| `papSlotCount` | Slot Count dello 0xDD (0 = come `slotCount`) | 0 |
| `papRate` | keep-alive dello 0xDD in Hz (0 = predefinito, 1 Hz; non oltre la frequenza massima della sorgente) | 0 |
| `cid` | CID fisso (UUID, con o senza graffe), anche uguale in più sorgenti ([fault-injection.md](fault-injection.md)) | uno nuovo per sorgente, lo stesso in tutte le esecuzioni |

**`steps`**: ogni passo ha `t`, in ms dall'inizio dell'esecuzione, e `do` (azione) oppure `expect`
(controllo). I passi vengono ordinati per tempo; a parità di tempo vale l'ordine nel file.
`source` è un identificativo o una lista. Gli indirizzi sono 1-512: `"range": [da, a]` oppure
`"address": n`; senza nessuno dei due, tutti.

| Azione | Chiavi | Effetto |
|---|---|---|
| `start` | `source` | avvia la trasmissione con i livelli impostati fin lì |
| `stop` | `source`, `terminate` (default `true`) | ferma; con `false` senza Stream_Terminated (il ricevitore perde la sorgente al timeout) |
| `levels` | `source`, `range`/`address`, `value` 0-255 | imposta i livelli |
| `priority` | `source`, `value` 0-255 | priorità della sorgente (201-255 non valide in E1.31) |
| `pap` | `source`, `range`/`address`, `value` 0-255 | priorità per indirizzo (inviate in `perAddress`; 201-255 non valide in E1.31, ammesse per i test) |
| `priorityMode` | `source`, `mode` | `"perSource"` / `"perAddress"`, con il passaggio senza interruzioni già esistente |
| `sync` | `source`, `address` | indirizzo di sync (0 = nessuno) |
| `forceSync` | `source`, `value` | bit Force_Synchronization |
| `preview` | `source`, `value` | bit Preview_Data |
| `papSuspend` | `source`, `value` | sospende (`true`) o riprende lo 0xDD, senza passaggio a valori piatti (fase 3b, [pap-avanzato.md](pap-avanzato.md)) |
| `dmxSuspend` | `source`, `value` | sospende o riprende lo 0x00: la sorgente invia solo lo 0xDD |
| `pause` | `source`, `ms` 10-60000 | 0x00 e 0xDD fermi senza Stream_Terminated, poi ripartono da soli (fase 3c, [fault-injection.md](fault-injection.md)) |
| `terminateResume` | `source`, `gap` 0-60000 | 3 Stream_Terminated sullo 0x00, poi la stessa sorgente riprende dopo `gap` ms |
| `sequence` | `source`, `fault` (`drop`, `jump`, `duplicate`, `old`, `reset`), `value` 1-255 (predefinito 1) | anomalia di sequenza una tantum sullo 0x00 |
| `syncFault` | `address`, `suspended`, `everyN`, `rate`, `delay`, `beforeData`, `duplicate`, `sourceCid` (senza `source`) | guasti del sync trasmesso per l'indirizzo; le chiavi assenti valgono "nessun guasto" (fase 3a, [fault-injection-sync.md](fault-injection-sync.md)) |
| `syncSkip` | `address`, `value` 1-255 | salto di sequenza del prossimo sync dell'indirizzo |
| `syncMaster` | `address`, `rate` (Hz, 0 = stop), `unicast` | sync master autonomo dello scenario |

**`expect`**: `universe`, `range`/`address`, `value` (0-255, oppure `null` = nessuna sorgente) e,
facoltativo, `source`: la sorgente che deve vincere. Il controllo legge il risultato del merge
all'istante `t` e passa se **tutti** gli indirizzi corrispondono.

**`check`** e **`note`** (R2.5, [test-ricevitore.md](test-ricevitore.md)): `{ "t": ..., "check":
"testo" }` è una domanda all'operatore sul dispositivo in prova: l'esecuzione si ferma (la timeline
non avanza, le sorgenti continuano a trasmettere) fino alla risposta Passed / Failed / Skip. `{
"t": ..., "note": "testo" }` è un'indicazione, l'esecuzione prosegue. Nei testi `{uN}` sta per
l'universo N del file. Alla radice, `category` e `requires` (`htp`, `ltp`, `pap`, `sync`) servono
alla finestra Receiver Test; nella finestra Scenario le domande compaiono in una finestra di dialogo.

## Come funziona

- **Esecuzione**: `ScenarioRunner` gira in un thread dedicato (priorità massima), con un
  `QElapsedTimer` come orologio e un `QTimer` preciso fino al passo successivo. Per ogni passo
  registra il tempo previsto e quello effettivo.
- **Sorgenti**: un `sACNSentUniverse` per sorgente, le stesse API della finestra Transmit. Un
  cambio di livelli segna l'universo da inviare: su Windows il ciclo di trasmissione non dorme,
  quindi parte subito. Ogni sorgente ha lo stesso CID in tutte le esecuzioni.
- **Ricevitore di riferimento**: i listener dell'applicazione (`sACNManager`), gli stessi della
  Universe View, per gli universi dei controlli.
  - **Preroll** (default 2 s): ascolto prima di t = 0, così il listener ha sempre finito i primi
    1,5 s di campionamento.
  - Di conseguenza una sorgente nuova entra nel merge solo dopo 1,5 s (se non invia 0xDD, vedi S3
    in [scelte-implementative.md](scelte-implementative.md)): i primi cambi da verificare vanno
    messi almeno 1,5 s dopo lo `start`, come nell'esempio.
- **Più esecuzioni**: ogni esecuzione riparte dalla configurazione del file (priorità, PAP,
  modalità, sync, preview; livelli a 0). Alla fine di ognuna le sorgenti ancora attive si fermano
  con Stream_Terminated, poi una pausa di 1,5 s. Così il ricevitore le perde e all'esecuzione
  successiva tornano come nuove.
- **Esito**: un'esecuzione passa se passano tutti i suoi controlli; lo scenario passa se passano
  tutte le esecuzioni.

## Test

`tests/test_scenario.cpp`:

- le sorgenti sono vere (`sACNSentUniverse`) e inviano in unicast a `127.0.0.3`;
- un socket UDP legato lì passa ogni datagramma al listener del suo universo con
  `processDatagram()`;
- i listener non sono avviati: un timer fa quello che fa il timer di background (scadenza delle
  sorgenti, merge, perdita del sync), e il campionamento viene chiuso subito, come dopo il preroll.

| Test | Cosa verifica |
|---|---|
| `ScenarioFormat.ParsesSourcesReceiverAndSteps` | tutte le chiavi di sorgenti, ricevitore e passi; ordinamento per tempo |
| `ScenarioFormat.RejectsInvalidScenarios` | errori di JSON, chiavi sconosciute, sorgenti e azioni inesistenti, valori fuori intervallo, con il numero del passo |
| `ScenarioFormat.JsonRoundTrip` | scrittura e rilettura danno lo stesso scenario |
| `ScenarioRun.LtpExamplePassesTenRuns` | criterio di accettazione di R2: l'esempio passa in LTP 10 volte di seguito; ritardo di ogni passo sotto i 100 ms |
| `ScenarioRun.LtpExampleFailsInHtp` | lo stesso scenario fallisce in HTP sul primo controllo (vince A con 200); Preferenze ripristinate |
| `ScenarioRun.PriorityPreviewAndStopActions` | priorità, preview e stop arrivano al ricevitore e cambiano il vincitore |
| `ScenarioFormat.SyncFaultActions` | fase 3a: lettura, scrittura ed errori di `syncFault`, `syncSkip`, `syncMaster` |
| `ScenarioRun.SyncSuspendedForceSyncZeroAndOne` | fase 3a, criterio di accettazione di R3: sync sospeso, Force_Sync 1 esce dal sync alla perdita, Force_Sync 0 trattiene fino al ritorno del sync; guasti tolti alla fine |
| `ScenarioFormat.AdvancedPapKeysAndActions` | fase 3b: chiavi PAP delle sorgenti, `papSuspend`, `dmxSuspend`, `pap` fino a 255 |
| `ScenarioRun.PapSilentStopFallsBackToSourcePriority` | fase 3b, criterio di accettazione di R4.2: con lo 0xDD sospeso il ricevitore torna alla priorità della sorgente dopo il timeout, e allo 0xDD ripreso torna ai valori per indirizzo |
| `ScenarioFormat.SourceFaultKeysAndActions` | fase 3c: `pause`, `terminateResume`, `sequence`, `cid` delle sorgenti, priorità fino a 255 |
| `ScenarioRun.WinningSourcePausedAndTerminated` | fase 3c, criterio di accettazione di R5: la sorgente vincente va in pausa oltre il timeout, poi manda gli Stream_Terminated e riprende; ogni volta vince l'altra sorgente e poi di nuovo la prima |
| `ScenarioFormat.FromConfiguration` | R2.4: passi e sorgenti generati dalla configurazione delle finestre Transmit, file valido che si rilegge uguale |
| `ScenarioRun.FromConfigurationRuns` | R2.4: lo scenario generato si esegue e le sorgenti arrivano al ricevitore di riferimento con i loro livelli |
| `ScenarioFormat.CheckNoteCategoryRequires`, `Retarget`, `ScenarioRun.CheckPausesTimeline`, `ChecksAndReferenceCanBeSwitchedOff`, `TestSuiteLibrary.*` | R2.5: passi `check` e `note`, spostamento degli universi, pausa della timeline sulle domande, libreria di test (vedi [test-ricevitore.md](test-ricevitore.md)) |

## Limiti

- Il controllo è istantaneo, senza finestra di tolleranza: va messo a qualche centinaio di ms dal
  cambio che verifica. Nell'applicazione il merge di background gira ogni 500 ms: una perdita per
  timeout può arrivare fino a 500 ms dopo i 2,5 s.
- Gira un solo scenario o test del ricevitore alla volta: un secondo avvio termina subito come
  interrotto (R2.7, [correzioni-review.md](correzioni-review.md)).
- Modalità di merge e sync del ricevitore di riferimento valgono per tutto lo scenario e sono le
  Preferenze globali: durante lo scenario anche le Universe View aperte le usano.
- La configurazione delle finestre Transmit si salva come scenario con il pulsante **From Transmit...**, senza controlli `expect` ([scenario-da-transmit.md](scenario-da-transmit.md)); non c'è il percorso inverso.
- I test usano l'unicast su loopback. Con il multicast sulla stessa macchina conta l'interfaccia
  scelta nelle Preferenze, come per la Universe View.
- Alla fine di ogni esecuzione il runner toglie i guasti del sync che ha impostato e ferma i suoi sync master. Ogni esecuzione riparte senza sospensioni dei flussi; una pausa o un `terminateResume` ancora in corso a fine esecuzione finisce con lo stop delle sorgenti.
- Le scelte arbitrarie sono in [scelte-implementative.md](scelte-implementative.md), sezione
  "Scenari".

# Fault injection sulle sorgenti (roadmap R5)

Funzioni per provare come un ricevitore reagisce a una sorgente che si comporta in modo diverso
dal normale, in particolare quando la sorgente vincente sparisce. R5.1 e R5.4 sono della fase 1,
le altre voci della fase 3c. Le scelte sono registrate in
[scelte-implementative.md](scelte-implementative.md), sezione "Fault injection sulle sorgenti"
(G1-G11).

## Finestra Transmit

Riquadro **Source faults (test, not E1.31 compliant)** e pulsante **Stop (timeout)**, visibili solo
con **Advanced test mode** nelle Preferenze (la finestra va riaperta dopo aver cambiato l'opzione).
I pulsanti del riquadro agiscono solo durante la trasmissione.

| Controllo | Effetto | Cosa prova nel ricevitore |
|---|---|---|
| **Stop (timeout)** (R5.1) | Ferma la sorgente senza i 3 Stream_Terminated, su 0x00 e su 0xDD | perdita della sorgente dopo il timeout (2,5 s) |
| **Pause** (R5.3), 10 ms - 60 s | 0x00 e 0xDD si fermano senza Stream_Terminated, poi ripartono da soli; le modifiche fatte nel frattempo escono alla ripresa | pausa più breve del timeout (la sorgente resta) o più lunga (la sorgente viene persa e poi torna come nuova) |
| **Terminate & Resume** (R5.2), attesa 0-60 s | 3 Stream_Terminated sullo 0x00, poi dopo l'attesa la sorgente riparte con lo stesso CID, gli stessi livelli e le stesse priorità. Lo 0xDD non riceve Stream_Terminated: si ferma in silenzio e riparte circa 30 ms dopo lo 0x00 | uscita immediata dal merge e ritorno della stessa sorgente |
| **Sequence** (R5.5) | Un'anomalia una tantum sui prossimi pacchetti 0x00 (vedi sotto) | scarto dei pacchetti fuori sequenza |
| **CID** e **Apply CID** (R5.6) | Il CID della sorgente: si può incollare quello di un'altra finestra. Durante la trasmissione la sorgente riparte (con Stream_Terminated), come per gli altri cambi che la riavviano | CID duplicato |
| Priorità oltre 200 (R5.7) | Nessun controllo nuovo: con "Allow Priorities to exceed 200" nelle Preferenze la priorità della sorgente arriva a 255 | priorità non valide nell'intestazione |
| **Blind-mode data** (R5.4, fase 1) | Il bit Preview_Data cambia durante la trasmissione (solo E1.31 ratified) | dati Preview esclusi dal merge |

Anomalie di sequenza (il valore N accanto al tipo):

| Tipo | Effetto | Comportamento atteso del ricevitore (E1.31 6.7.2) |
|---|---|---|
| Drop packets | i prossimi N pacchetti non escono, i loro numeri di sequenza vengono consumati | li perde: salto di N+1 |
| Jump | il prossimo pacchetto salta N numeri | lo accetta (salto in avanti) |
| Duplicate packet | il prossimo pacchetto esce due volte con lo stesso numero | scarta la copia |
| Old sequence number | il prossimo pacchetto porta il numero atteso meno N (1 = l'ultimo inviato), poi la sequenza riprende | lo scarta se N ≤ 20 (finestra -20..0), altrimenti lo accetta |
| Restart from 0 | la sequenza riparte da 0, come dopo il riavvio di una sorgente | dipende dal numero precedente: scarto se cade nella finestra -20..0 |

Il contatore di sequenza è uno per CID e universo, condiviso tra 0x00 e 0xDD: Jump, Old e Restart
spostano anche la sequenza dello 0xDD successivo.

Pause e Terminate & Resume sostituiscono le sospensioni del riquadro Advanced PAP
([pap-avanzato.md](pap-avanzato.md)): alla fine ripartono entrambi i flussi. Vale anche il
contrario: una sospensione (o una ripresa) chiesta mentre una pausa o un Terminate & Resume è in
corso li sostituisce, e la fine del guasto non cambia più lo stato del flusso; un Terminate &
Resume interrotto così non manda altri Stream_Terminated (da R2.8; prima la fine della pausa
faceva ripartire un flusso appena sospeso).

## Azioni e chiavi degli scenari

| Dove | Chiave o azione | Effetto |
|---|---|---|
| azione | `stop` con `"terminate": false` | stop senza Stream_Terminated (fase 2) |
| azione | `pause` (`source`, `ms` 10-60000) | pausa di 0x00 e 0xDD |
| azione | `terminateResume` (`source`, `gap` 0-60000) | 3 Stream_Terminated, ripresa dopo `gap` ms |
| azione | `sequence` (`source`, `fault`: `drop`, `jump`, `duplicate`, `old`, `reset`; `value` 1-255, predefinito 1) | anomalia di sequenza |
| azione | `preview` | bit Preview_Data (fase 2) |
| sorgente | `cid` (UUID, con o senza graffe) | CID fisso, anche uguale in più sorgenti |
| sorgente e azione `priority` | valori fino a 255 | priorità della sorgente non valide |

## Come funziona

- `CStreamServer::suspendFor(handle, ms)`: sospensione con ripresa automatica, controllata
  all'inizio di ogni giro del `TickLoop` (prima del calcolo dei gruppi di sync); alla ripresa
  l'universo viene marcato dirty.
- `CStreamServer::terminateAndResume(handle, gapMs)`: imposta il bit Stream_Terminated e marca
  l'universo dirty (i 3 pacchetti escono subito, con le ripetizioni rapide dello 0x00). Al posto
  della distruzione, dopo il terzo pacchetto il bit viene tolto e l'universo sospeso per `gapMs`.
  `DestroyUniverse()` (uno stop vero) annulla la ripresa.
- `CStreamServer::injectSequenceFault(handle, fault, value)`: applicata nel `TickLoop` al momento
  di scrivere il numero di sequenza (`SequenceFault`: `Drop`, `Jump`, `Duplicate`, `Old`, `Reset`).
- `sACNSentUniverse::pause()`, `terminateAndResume()`, `injectSequenceFault()`: agiscono solo
  durante la trasmissione; `terminateAndResume()` sospende lo 0xDD per l'attesa più 100 ms.
- `sACNSentUniverse::stopSending(false)` (Stop timeout): `RemoveUniverse()` al posto di
  `DestroyUniverse()` per 0x00 e 0xDD. `setPreview()`: scrive il bit con `OptionsPreviewData()`.
- Finestra Transmit: `transmitwindow::setupSourceFaults()` costruisce il riquadro e decide la
  visibilità di Stop (timeout).

## Test

In `tests/test_sender_packets.cpp`:

| Test | Cosa verifica |
|---|---|
| `StopWithoutTerminateIsSilent` | dopo lo stop nessun pacchetto 0x00 né 0xDD, e nessun Stream_Terminated |
| `StopTerminatesAtOnce` | stop normale: i 3 Stream_Terminated su 0x00 escono entro 300 ms, il primo entro 100 ms |
| `PreviewChangesWhileSending` | il bit Preview_Data cambia su 0x00 e 0xDD subito, senza Stream_Terminated e con sequenza continua |
| `SourcePauseResumesAlone` (universo 3701) | pausa di 1 s: nessun pacchetto, ripresa di 0x00 e 0xDD entro 150 ms dalla fine con la modifica fatta nel frattempo, nessuno Stream_Terminated, sequenza continua |
| `TerminateAndResume` (3702) | 3 Stream_Terminated sullo 0x00 entro 200 ms, nessuno sullo 0xDD; 0x00 di nuovo 750-1000 ms dopo l'ultimo con un'attesa di 800 ms; 0xDD fermo durante l'attesa e poi di nuovo presente |
| `SenderSequenceFaults.Drop`, `Jump`, `Duplicate`, `Old`, `Reset` (3703-3707) | una sola anomalia nella sequenza dello 0x00, della forma attesa |
| `SourcePriorityAbove200` (3708) | priorità 250 nell'intestazione |

In `tests/test_scenario.cpp`: `ScenarioFormat.SourceFaultKeysAndActions` e
`ScenarioRun.WinningSourcePausedAndTerminated` (criterio di accettazione: la sorgente vincente A
va in pausa per 4 s, B vince dopo il timeout e A rivince al ritorno; poi A manda gli
Stream_Terminated e riprende dopo 2 s: B vince subito, A di nuovo dopo l'attesa).

## Limiti

- La finestra Multi Universe non ha la fault injection sulle sorgenti.
- Tutte le sorgenti di sACNView escono dallo stesso indirizzo IP: il CID duplicato "su più IP"
  della roadmap richiede due PC. Due sorgenti con lo stesso CID sullo stesso universo condividono
  anche il contatore di sequenza.
- La sequenza di una sorgente non riparte da 0 neanche dopo uno stop e un nuovo Start nella stessa
  esecuzione di sACNView (comportamento dell'upstream): per una ripartenza da 0 serve "Restart
  from 0".
- Verificato solo in CI, non con un ricevitore reale.

# Completamento PAP (roadmap R4)

Due parti: la priorità per indirizzo (PAP, start code 0xDD) anche nella finestra Multi Universe
(R4.1) e i casi limite dello 0xDD, provocabili dalla finestra Transmit e dagli scenari (R4.2). Le
scelte sono registrate in [scelte-implementative.md](scelte-implementative.md), sezione
"Completamento PAP" (K1-K11).

## Multi Universe (R4.1)

Due colonne nuove dopo **Priority**:

- **Priority Mode**: Per-Source / Per-Address. Si cambia anche durante la trasmissione, con lo
  stesso passaggio della finestra Transmit: verso Per-Address lo 0xDD parte subito; verso
  Per-Source i valori 0xDD diventano tutti uguali alla priorità della sorgente per 3 s, poi lo
  0xDD si ferma senza Stream_Terminated ([priority-mode-runtime.md](priority-mode-runtime.md)).
- **Per-Address Priorities**: pulsante **Edit...** che apre lo stesso editor della Transmit. I
  valori partono subito in Per-Address e restano memorizzati in Per-Source. All'inizio valgono la
  priorità della sorgente al momento della creazione della riga.

La colonna Force Sync c'era già (fase 1).

## PAP avanzato (R4.2)

Riquadro **Advanced PAP (test, not E1.31 compliant)** nella finestra Transmit, visibile solo con
**Advanced test mode** nelle Preferenze (la finestra va riaperta dopo aver cambiato l'opzione). I
controlli valgono anche durante la trasmissione.

| Controllo | Effetto | Cosa prova nel ricevitore |
|---|---|---|
| **Suspend 0x00 data** | Il flusso dei livelli si ferma (niente pacchetti né keep-alive, niente Stream_Terminated); lo 0xDD continua. Ripreso, il pacchetto parte subito, con le modifiche fatte nel frattempo | sorgente che dichiara priorità ma non invia dati |
| **Suspend 0xDD priorities** | Lo 0xDD si ferma in silenzio, senza il passaggio a valori piatti; i livelli continuano. Ripreso, parte subito | ritorno alla priorità della sorgente dopo il timeout dello 0xDD (2,5 s) |
| **0x00 start delay** | Allo Start i livelli aspettano il tempo indicato (fino a 10 s): lo 0xDD esce per primo | attesa dello 0xDD (1,5 s nel ricevitore di riferimento) |
| **0xDD slot count** | Lo 0xDD ha uno Slot Count diverso dai livelli (0 = uguale). Cambiato durante la trasmissione, il flusso 0xDD riparte senza Stream_Terminated | indirizzi senza priorità o senza livelli |
| **0xDD keep-alive rate** | Frequenza di ripetizione dello 0xDD senza cambi (predefinita 1 Hz, fino a 100 Hz, comunque non oltre il Max FPS della sorgente); i cambi partono comunque subito | ricevitori sensibili alla frequenza dello 0xDD |

Gli altri due casi della roadmap c'erano già:

- **Priorità 0 su alcuni indirizzi** ("indirizzo non usato da questa sorgente"): si imposta
  nell'editor Per-Address e con l'azione `pap` degli scenari.
- **Priorità oltre 200** (non valide in E1.31): nell'editor servono le Preferenze "Allow
  Priorities to exceed 200"; negli scenari `pap` accetta ora 0-255. La priorità della sorgente
  oltre 200 è R5.7 (fase 3c).

Le sospensioni finiscono con lo stop della sorgente (anche con i riavvii interni, per esempio il
cambio di universo); ritardo, Slot Count e frequenza dello 0xDD restano impostati. Uno stop con i
livelli sospesi manda comunque i 3 Stream_Terminated. I 3 Stream_Terminated dello 0xDD escono di
seguito, come quelli dello 0x00 (da R2.8; prima seguivano il keep-alive dello 0xDD e duravano fino
a 2 s, e una sorgente riavviata nel frattempo con lo stesso CID veniva terminata di nuovo).

## Azioni e chiavi degli scenari

| Dove | Chiave | Effetto |
|---|---|---|
| sorgente | `dmxStartDelay` (ms, 0-10000) | ritardo dello 0x00 all'avvio |
| sorgente | `papSlotCount` (0-512, 0 = come `slotCount`) | Slot Count dello 0xDD |
| sorgente | `papRate` (Hz, 0-100, 0 = predefinita; non oltre Max FPS) | keep-alive dello 0xDD |
| sorgente e azione `pap` | `value` fino a 255 | priorità per indirizzo non valide |
| azione | `papSuspend` (`source`, `value`) | sospende o riprende lo 0xDD |
| azione | `dmxSuspend` (`source`, `value`) | sospende o riprende lo 0x00 |

Ogni esecuzione riparte senza sospensioni.

## Come funziona

- `CStreamServer::setUniverseSuspended(handle, bool)`: un universo sospeso è saltato dal
  `TickLoop` (anche nei gruppi di sync e nei flussi di sync a frequenza propria) e conserva buffer,
  sequenza e modifiche in attesa. `DestroyUniverse()` toglie la sospensione, così i
  Stream_Terminated escono; `CreateUniverse()` la azzera (gli handle vengono riusati).
- `CStreamServer::setKeepAliveRate(handle, hz)`: cambia solo la frequenza minima.
- `sACNSentUniverse`: `setDmxSuspended()`, `setPapSuspended()`, `setDmxStartDelay()` (timer
  preciso; la sospensione è impostata prima del primo pacchetto), `setPapSlotCount()`,
  `setPapRate()`, `perChannelPriorities()`.
- Finestre: `MultiUniverse` (colonne `COL_PRIOMODE`, `COL_PAP`), `transmitwindow::setupAdvancedPap()`.

## Test

In `tests/test_sender_packets.cpp` (universi 3601-3606):

| Test | Cosa verifica |
|---|---|
| `PapSuspendIsSilentAndKeepsDmx` | 0xDD sospeso: nessuno 0xDD, livelli che continuano, nessuno Stream_Terminated, ripresa entro 100 ms con gli stessi valori, sequenza continua |
| `DmxSuspendSendsOnlyPriorities` | 0x00 sospeso: lo 0xDD continua; ripresa entro 100 ms con la modifica fatta durante la sospensione |
| `StopWhileDmxSuspendedTerminates` | stop con 0x00 sospeso: 3 Stream_Terminated; la sospensione finisce |
| `DmxStartDelaySendsPrioritiesFirst` | ritardo di 500 ms: 0xDD entro 100 ms dallo Start, primo 0x00 tra 400 e 700 ms |
| `PapSlotCountDiffersFromDmx` | 0xDD da 100 slot con 0x00 da 512; portato a 200 durante la trasmissione, senza Stream_Terminated |
| `PapKeepAliveRate` | a 10 Hz 15-25 pacchetti 0xDD in 2 s senza cambi |

In `tests/test_scenario.cpp`: `ScenarioFormat.AdvancedPapKeysAndActions` e
`ScenarioRun.PapSilentStopFallsBackToSourcePriority` (criterio di accettazione: A vince con PAP
150 su B a priorità 120; con lo 0xDD di A sospeso, dopo il timeout vince B; ripreso lo 0xDD,
torna A).

## Osservazione sul ricevitore di riferimento

Con il solo 0xDD (0x00 sospeso) il ricevitore di riferimento **non perde la sorgente**: ogni
pacchetto 0xDD rinnova il suo timer di attesa delle priorità, e la sorgente scade solo quando
scadono sia i dati sia lo 0xDD. Resta quindi nel merge con gli ultimi livelli ricevuti. È il
comportamento dell'upstream (scelta K11, ereditata): da confrontare con il ricevitore in prova, non
modificata perché le regole del ricevitore si cambiano solo su decisione del proprietario.

## Limiti

- Il riquadro Advanced PAP non c'è nella Multi Universe.
- La frequenza dello 0xDD non supera il Max FPS della sorgente (fino a R2.7, impostata prima dello Start oltre Max FPS, ricadeva a 1 Hz: [correzioni-review.md](correzioni-review.md)).
- La finestra Multi Universe non salva Priority Mode né priorità per indirizzo (come le altre
  colonne).
- Verificato solo in CI, non con un ricevitore reale.

# Fault injection sul sync (roadmap R3)

Strumenti per provare come un ricevitore reagisce a un Universe Synchronization assente,
irregolare o diverso dal previsto: guasti del sync inviato dalle sorgenti di sACNView, per
indirizzo di sync, e un sync master autonomo. Sono disponibili nella finestra **Sync Faults** e
come azioni degli scenari ([scenari.md](scenari.md)). Le scelte sono registrate in
[scelte-implementative.md](scelte-implementative.md), sezione "Fault injection sul sync" (F1-F13).

I pacchetti prodotti non sono conformi a E1.31: da non usare in uno spettacolo.

## Modalità test avanzata

Preferenze → Transmit → **Advanced test mode (fault injection tools)** (spenta di default,
chiave `AdvancedTestMode`). Accesa, compare il pulsante **Sync Faults** nella barra degli strumenti
della finestra principale. Lo stop senza Stream_Terminated (R5.1) resta visibile anche a modalità spenta:
passerà sotto questa opzione con la fase 3c.

## Guasti del sync trasmesso (R3.2-R3.6)

Un guasto vale per un **indirizzo di sync**, cioè per tutte le sorgenti di sACNView con quel Sync
Universe, in tutte le finestre e negli scenari, e per tutte le destinazioni (multicast e unicast).
Resta attivo finché non viene tolto (Reset Address / Reset All) e non viene salvato: alla
riapertura del programma non ci sono guasti.

| Guasto | Effetto | Voce |
|---|---|---|
| **Suspend** | Nessun pacchetto di sync; i dati continuano (con il loro Synchronization Address e il bit Force_Synchronization). Al ripristino il sync riparte con il primo dato del gruppo | R3.2 |
| **1 sync every N data frames** | Un sync ogni N cicli in cui il gruppo invia dati (keep-alive e ripetizioni comprese) | R3.3 |
| **Own rate** | Sync a frequenza propria (Hz), indipendente dai dati; il sync dopo i dati non viene più inviato. 0 = normale | R3.3 |
| **Delay after the data** | Ogni sync parte il ritardo indicato (ms) dopo i dati del suo ciclo | R3.4 |
| **Send the sync before the data** | Il sync parte all'inizio del ciclo, prima dei dati del gruppo | R3.5 |
| **Duplicate** | Ogni pacchetto di sync parte due volte, con lo stesso numero di sequenza | R3.5 |
| **Sequence Jump** | Pulsante: il prossimo sync di ogni flusso dell'indirizzo salta *skip* numeri di sequenza (azione singola, non un guasto permanente) | R3.5 |
| **Use the CID of each source** | Un flusso di sync per sorgente, con il CID della sorgente, invece del flusso con CID dedicato | R3.6 |

I guasti si combinano. Precedenze: **Suspend** blocca tutto; con **Own rate** non contano N,
ritardo e "prima dei dati"; con "prima dei dati" il ritardo non conta; il duplicato e il salto di
sequenza valgono per qualunque sync che parte.

La tabella in basso elenca gli indirizzi con guasti attivi; un clic su una riga la carica nei
controlli. **Apply** sostituisce tutti i guasti dell'indirizzo con quelli dei controlli.

## Sync master (R3.1)

Invia solo pacchetti di sync, senza dati, con **CID e socket propri**: indirizzo di sync,
frequenza (0,1-1000 Hz, predefinita 30), destinazione unicast (vuota = multicast dell'indirizzo) e
CID (New CID ne genera un altro). Una destinazione non vuota che non sia un indirizzo IPv4 valido
viene rifiutata con un avviso. Il primo pacchetto parte allo Start; la frequenza media è quella
impostata anche quando il periodo non è un numero intero di millisecondi (da R2.7, [correzioni-review.md](correzioni-review.md)). Indirizzo e frequenza si
cambiano anche durante l'invio; un cambio di indirizzo o di CID apre un nuovo flusso (sequenza da
capo). Lo stato mostra i pacchetti inviati. Serve, insieme a **Suspend**, a provare un ricevitore
che riceve il sync da un dispositivo diverso dalla sorgente dei dati, o un sync senza dati.

## Azioni degli scenari

| Azione | Chiavi | Effetto |
|---|---|---|
| `syncFault` | `address` (obbligatoria), `suspended`, `everyN`, `rate`, `delay`, `beforeData`, `duplicate`, `sourceCid` | Imposta **tutti** i guasti dell'indirizzo: le chiavi assenti valgono "nessun guasto". `{ "do": "syncFault", "address": 7 }` toglie i guasti |
| `syncSkip` | `address`, `value` (1-255) | Salto di sequenza del prossimo sync |
| `syncMaster` | `address`, `rate` (Hz; 0 = stop), `unicast` (facoltativa) | Avvia, modifica o ferma un sync master dello scenario (uno per indirizzo) |

Queste azioni non hanno `source`. Alla fine di ogni esecuzione il runner toglie i guasti degli
indirizzi che ha impostato e cancella un `syncSkip` che nessun sync ha ancora usato, senza toccare
gli altri guasti dell'indirizzo impostati a mano (da R2.8), e
ferma i suoi sync master. Anche il pulsante della finestra Sync Faults che toglie i guasti di un
indirizzo cancella un salto di sequenza in attesa.

Esempio (criterio di accettazione di R3, test `ScenarioRun.SyncSuspendedForceSyncZeroAndOne`):
due sorgenti con sync 1510 (Force_Sync 0) e 1511 (Force_Sync 1), sync applicato in ricezione.
Sospeso il sync su entrambi, i nuovi livelli restano trattenuti; perso il sync (2,5 s) la sorgente
con Force_Sync 1 esce dal sync e mostra i livelli, quella con Force_Sync 0 continua a trattenerli
finché il sync non torna.

```json
{ "t": 2200, "do": "syncFault", "address": 1510, "suspended": true },
{ "t": 6100, "do": "syncFault", "address": 1510 }
```

## Come funziona

- `CStreamServer::SyncFault` e `setSyncFault()` / `syncFault()` / `syncFaults()` /
  `clearSyncFault()` / `clearSyncFaults()` / `skipSyncSequence()` (`src/sacn/sacnsender.*`), sotto
  `m_writeMutex`. Impostare un guasto azzera i contatori dell'indirizzo e scarta i sync ritardati
  in attesa.
- La chiave dei flussi di sync è ora (indirizzo, destinazione unicast o vuota, CID della sorgente
  o vuoto): con **Use the CID of each source** ogni sorgente ha il suo flusso, creato al primo
  invio.
- `TickLoop`: all'inizio del ciclo i sync "prima dei dati" dei gruppi che partono; dopo i dati i
  sync normali (filtrati da sospensione, N e ritardo), poi quelli ritardati scaduti, poi quelli a
  frequenza propria. I ritardati sono in una coda con un timer ciascuno.
- `sACNSynchronizationTX::sendSynchronizationPacket(bool newSequence)` (con `false` ripete il
  numero di sequenza: duplicato) e `skipSequence()`.
- `sACNSyncMaster` (`src/sacn/sacnsyncmaster.*`): `QTimer` preciso e `sACNSynchronizationTX` con
  socket proprio.
- Finestra `SyncFaultWindow` (`src/ui/syncfaultwindow.*`), costruita nel codice.

## Test

In `tests/test_sender_packets.cpp` (universi 3501-3509, indirizzi di sync 1501-1509):

| Test | Cosa verifica |
|---|---|
| `SyncSuspendStopsSyncKeepsData` | sospeso: nessun sync, i dati continuano; ripristinato: il sync riparte |
| `SyncEveryNthDataFrame` | con N = 3 i sync sono circa un terzo dei pacchetti dati |
| `SyncOwnRate` | a 20 Hz 30-45 sync in 2 s, con i soli dati di keep-alive |
| `SyncDelayAfterData` | ogni sync arriva 150-300 ms dopo un dato (ritardo 200 ms), nessuno subito dopo |
| `SyncBeforeData` | nell'ordine di arrivo ogni pacchetto dati è preceduto dal suo sync |
| `SyncDuplicate` | i sync arrivano a coppie con lo stesso numero di sequenza |
| `SyncSequenceJump` | un solo salto di 10 (skip 9), il resto +1 |
| `SyncWithSourceCid` | due sorgenti, due flussi di sync con i rispettivi CID, nessun altro CID |
| `SyncMasterStandalone` | 20 Hz per 2 s: 35-45 sync con il CID del master, sequenza continua, niente dopo lo stop |

In `tests/test_scenario.cpp`: `ScenarioFormat.SyncFaultActions` (lettura, scrittura ed errori
delle tre azioni) e `ScenarioRun.SyncSuspendedForceSyncZeroAndOne` (criterio di accettazione;
alla fine nessun guasto rimasto e Preferenze ripristinate).

## Limiti

- I guasti valgono per indirizzo di sync, non per singola sorgente o destinazione.
- Il ritardo e la frequenza propria dipendono dal ciclo di trasmissione: su Windows il ciclo non
  dorme e la precisione è sotto il millisecondo; altrove dipende dall'intervallo del ciclo.
- Il sync master usa l'interfaccia di rete delle Preferenze al momento dello Start.
- La finestra non è salvata nel layout delle finestre.
- Verificato solo in CI, non con un ricevitore reale.

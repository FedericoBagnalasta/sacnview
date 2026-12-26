# Ricevitore di riferimento: merge HTP/LTP e sync in ricezione (roadmap R1)

In ricezione sACNView calcola ora il risultato che un ricevitore dovrebbe produrre con la modalità
di merge scelta (HTP o LTP) e, se richiesto, applicando la Universe Synchronization. Il risultato
si legge nella Universe View e si esporta in CSV per confrontarlo con l'uscita del ricevitore in
prova (DUT).

## Cosa è stato aggiunto

**Preferenze → Receive**
- **Merge of sources at the same priority**: `HTP (highest level)` (default, comportamento di
  sempre) oppure `LTP (latest change)`. Vale per tutti gli universi in ricezione; cambiarla
  rifonde tutti gli indirizzi al merge successivo.
- **Apply Universe Synchronization in reception**: spenta di default. Spenta, i pacchetti di
  sync sono solo riconosciuti e contati, come prima.
- **Show Blind/Visualizer sources (never merged)** (prima "Display Blind/Visualizer Data", attiva
  di default): mostra le sorgenti con il bit Preview, che non entrano mai nel merge; spenta, i loro
  pacchetti vengono scartati all'ingresso.

**Universe View**
- **Merge** (HTP / LTP) e **Apply sync** (dal 13 dicembre 2026): le stesse due impostazioni
  delle Preferenze, direttamente nella pagina, per confrontare dal vivo il risultato del merge con
  l'uscita del dispositivo. Sono globali: cambiarle in una Universe View le cambia per tutti gli
  universi e nelle altre Universe View aperte; il merge si ricalcola al pacchetto successivo. Uno
  scenario o un test del ricevitore in corso le cambia per la sua durata e poi le ripristina.
- Colonna **Sync** delle sorgenti: indirizzo di sync, `Force` se il bit Force_Synchronization è
  a 1 e, con il sync applicato in ricezione, lo stato della sorgente: `not synced`, `synced`,
  `holding, sync lost`.
- Pulsante **Export Merge Result...**: salva in CSV, per gli indirizzi 1-512, livello, priorità
  vincente, sorgente vincente e il suo CID, le altre sorgenti che inviano l'indirizzo, la
  modalità di merge e se il sync è applicato.

## Regole

Decise dal proprietario del fork il 2 dicembre 2026.

### Merge LTP

Il merge resta in due passaggi, indirizzo per indirizzo:

1. si trovano le sorgenti con la **priorità più alta** per quell'indirizzo (priorità della
   sorgente o, con 0xDD, priorità per indirizzo, come prima);
2. tra queste vince, in HTP, il livello più alto; in **LTP la sorgente che ha cambiato il livello
   più di recente**.

- Una **nuova sorgente** conta come il cambio più recente su tutti gli indirizzi che invia, ma
  vale solo se è alla priorità più alta.
- Un pacchetto che ripete gli stessi valori non è un cambio.
- Se **sparisce la sorgente vincente** si applicano le stesse regole alle sorgenti rimaste:
  priorità più alta, poi cambio più recente.

### Sync in ricezione

- **Prima di un pacchetto di sync** la sorgente è non sincronizzata: i livelli si applicano
  appena arrivano, anche se i pacchetti dati portano un indirizzo di sync.
- La sorgente diventa **sincronizzata** quando arriva un pacchetto di sync per l'indirizzo che i
  suoi dati portano. Da quel momento i livelli vengono trattenuti e applicati dal pacchetto di sync
  successivo (se ne arrivano più di uno vale l'ultimo).
- **Sync perso** (nessun pacchetto di sync per quell'indirizzo da 2,5 s):
  - **Force_Synchronization 0**: la sorgente resta sincronizzata e trattiene i livelli finché
    arriva un nuovo sync oppure finché la sorgente va in timeout (perdita dati della sorgente);
  - **Force_Synchronization 1**: la sorgente torna non sincronizzata.
- A **ogni passaggio da sincronizzata a non sincronizzata** i livelli non ancora applicati vengono
  scartati.

### Comparsa e perdita delle sorgenti

Decise il 2 dicembre 2026, come nel ricevitore in prova.

- **Niente "hold last look"**: una sorgente esce dal merge al timeout di 2,5 s senza dati, oppure
  subito quando arriva Stream_Terminated (upstream la teneva ancora 1 s). Viene cancellata dalla
  lista quando sono scaduti i dati e, se li inviava, gli 0xDD. Con Stream_Terminated risulta persa
  subito (da R2.8): se riparte con lo stesso CID è una sorgente nuova (in LTP il cambio più
  recente, non sincronizzata fino al primo sync), anche dopo pochi millisecondi. Torna solo con un
  pacchetto 0x00: uno 0xDD arrivato dopo la terminazione non la riporta nel merge.
  Una sorgente che torna entra nel merge solo dal primo pacchetto 0x00 accettato (dopo l'attesa dello
  0xDD, 1,5 s): i livelli della trasmissione precedente non rientrano mai.
- **I dati Preview non entrano mai nel merge.** La sorgente resta visibile nella lista se è attiva
  "Show Blind/Visualizer sources (never merged)" nelle Preferenze; una sorgente che esce da
  Preview è nuova per l'LTP.
- Un cambio di priorità provoca subito il ricalcolo dell'uscita (anche la priorità della sorgente:
  upstream ricalcolava solo gli indirizzi con livelli cambiati) ma non entra nell'ordine LTP, che
  considera solo i cambi dei dati.

## Scelte e interpretazioni

Tutte le scelte, con l'origine (decisa, confermata, arbitraria, ereditata dall'upstream) e il punto
del codice dove cambiarle, sono in [scelte-implementative.md](scelte-implementative.md). Restano
da confermare le scelte arbitrarie elencate in fondo a quel documento.

## Come funziona

- **`sACNSource`** (`streamingacn.h`):
  - per il sync: `sync_mode`, `sync_mode_address`, il buffer trattenuto (`pending_levels`,
    `pending_slot_count`, `pending_stamp`, `has_pending`), `force_sync`, lo stato `sync_state`
    mostrato nell'interfaccia e il contatore `sync_discarded`;
  - per l'LTP: `ltp_stamp`, per indirizzo l'ordine di arrivo del pacchetto che ha cambiato il
    livello, e `ltp_new`. `storeReceivedLevels()` riceve l'ordine di arrivo e lo registra sugli
    indirizzi cambiati (anche quelli che la sorgente prima non inviava); con `ltp_new` lo registra
    su tutti.
- **`sACNListener`** (`sacnlistener.*`):
  - `processDatagram()` assegna a ogni pacchetto 0x00 un numero d'ordine (`m_arrivalCounter`),
    legge il bit Force_Synchronization e decide se applicare i livelli o trattenerli;
  - `synchronize()` è collegato a `sACNSynchronizationRX::synchronize` con una connessione
    sempre accodata: il pacchetto di sync può essere elaborato dallo stesso listener (indirizzo
    di sync = suo universo) mentre tiene `m_processMutex`. Prima di applicare legge i datagrammi
    ancora in coda sui propri socket, perché i dati inviati prima del sync possono arrivare su un
    altro socket rispetto al sync;
  - `m_lastSync` registra l'ultimo sync per indirizzo; `checkSyncLoss()`, chiamato dal timer di
    background (500 ms), fa uscire dal sync le sorgenti con Force_Synchronization 1;
  - `performMerge()`: con LTP, tra le sorgenti alla priorità più alta vince il `ltp_stamp` più
    alto. Cambiare modalità forza un merge completo. L'ottimizzazione sugli indirizzi "dirty"
    resta valida, perché il vincitore cambia solo quando cambia un livello, una priorità o
    l'insieme delle sorgenti;
  - le callback dirette (scope, ecc.) vengono chiamate quando i livelli vengono applicati: con il
    sync, all'arrivo del pacchetto di sync.
  - Un listener senza socket (quello dei test) non apre più un listener sull'universo di sync.
- **`Preferences`**: `RxMergeMode` (`Rx/MergeMode`) e `RxApplySync` (`Rx/ApplySync`).
- **Esportazione**: `src/models/mergeresultexport.*` (`MergeResultToCsv()`,
  `SaveMergeResultCsv()`).

## Test

`tests/test_receiver_merge.cpp`: il listener non viene avviato e riceve datagrammi costruiti nel
test tramite `processDatagram()`; i pacchetti di sync passano da `sACNSynchronizationRX` come in
ricezione reale. Il risultato si legge con `mergedLevelsOnly()` e `mergedLevel()`.

| Test | Cosa verifica |
|---|---|
| `ReceiverMerge.HtpHighestLevelWins` | HTP invariato |
| `ReceiverMerge.LtpLatestChangeWins` | vince l'ultimo cambio, anche verso un valore più basso; pacchetti uguali non sono cambi |
| `ReceiverMerge.LtpNewSourceIsLatest` | una nuova sorgente vince su tutti gli indirizzi che invia |
| `ReceiverMerge.LtpHigherPriorityStillWins` | la priorità prevale sull'LTP |
| `ReceiverMerge.LtpPerAddress` | LTP valutato indirizzo per indirizzo |
| `ReceiverMerge.LtpWinnerLostFallsBackToLatestChangeAtHighestPriority` | persa la sorgente vincente (Stream_Terminated, uscita immediata), vince il cambio più recente tra quelle alla priorità più alta, non una sorgente a priorità minore con un cambio più recente |
| `ReceiverMerge.ModeChangeRemerges` | il cambio di modalità rifonde tutti gli indirizzi |
| `ReceiverMerge.MergeResultCsv` | formato del CSV esportato |
| `ReceiverSync.NotSynchronizedBeforeFirstSyncPacket` | prima del sync i livelli si applicano all'arrivo |
| `ReceiverSync.LevelsHeldUntilSyncPacket` | dopo il sync i livelli si applicano al sync successivo, vale l'ultimo pacchetto |
| `ReceiverSync.SourcesAppliedTogether` | più sorgenti dello stesso indirizzo applicate dallo stesso sync |
| `ReceiverSync.SyncLostForceSyncOffKeepsHolding` | sync perso con Force_Synchronization 0: livelli fermi, stato `holding`, ripresa con l'ultimo pacchetto |
| `ReceiverSync.SyncLostForceSyncOnRevertsAndDiscardsHeld` | sync perso con Force_Synchronization 1: livelli all'arrivo, livelli trattenuti scartati, poi di nuovo sincronizzata |
| `ReceiverSync.SyncLossCheckDiscardsHeldLevels` | la perdita è rilevata anche senza nuovi dati e i livelli scartati non tornano con il sync successivo |
| `ReceiverSync.SourceStopsSynchronizing` | dati senza indirizzo di sync: uscita dal sync e scarto |
| `ReceiverSync.SyncAddressChange` | nuovo indirizzo di sync: non sincronizzata fino al sync del nuovo indirizzo |
| `ReceiverSync.PreferenceOffIgnoresSync` | opzione spenta: comportamento di prima |
| `ReceiverSync.LtpUsesArrivalOrderOfHeldPackets` | LTP con sync: decide l'ordine di arrivo dei pacchetti trattenuti |
| `ReceiverMerge.PreviewDataNotMerged` | dati Preview visibili ma mai nel merge; la sorgente entra uscendo da Preview ed esce tornandoci |
| `ReceiverMerge.LtpSourceLeavingPreviewIsNew` | LTP: una sorgente che esce da Preview è il cambio più recente |
| `ReceiverMerge.TerminatedSourceLeavesAtOnce` | Stream_Terminated: la sorgente esce dal merge subito |
| `ReceiverMerge.LtpTerminatedSourceReturnsAsNew` | dopo Stream_Terminated la sorgente è persa subito; se torna con lo stesso CID è il cambio più recente (R2.8) |
| `ReceiverMerge.SourceLostAtDataLossTimeout` | sorgente ancora valida a 2 s, persa e fuori dal merge a 2,7 s |
| `ReceiverMerge.PriorityChangeRemergesButIsNotLtpChange` | cambio di priorità della sorgente applicato subito (LTP e HTP); tornata alla stessa priorità vince di nuovo l'ultimo cambio di livello |

## Limiti

- Modalità di merge e sync valgono per tutti gli universi, non per singolo universo.
- La Universe View non mostra il motivo della vittoria per indirizzo (priorità, livello, ultimo
  cambio).
- I test non usano il trasmettitore del fork per la perdita del sync: serve la sospensione del sync
  (R3.2). La rilevazione della perdita con Force_Synchronization 1 senza nuovi dati ha la
  risoluzione del timer di background (500 ms).
- Con il sync su un universo diverso, l'ordine tra dati e sync arrivati su socket diversi è
  ricostruito leggendo i socket dei dati prima di applicare: dati che arrivano dopo il sync (per
  esempio inoltrati in unicast da un altro listener) vengono applicati al sync successivo.
- Una sorgente che passa a Preview esce dal merge subito, non al timeout come in un ricevitore che
  ignora i Preview (vedi S5a in [scelte-implementative.md](scelte-implementative.md)).
- La logica è verificata dai test in CI, non ancora con un ricevitore reale.

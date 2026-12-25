# Lock sui buffer di trasmissione

Correzione di un difetto emerso nella fase 0 (R0) e rimasto tra le questioni aperte della roadmap:
i livelli e le priorità per indirizzo venivano scritti nel buffer del pacchetto senza
sincronizzarsi con il thread che lo invia.

## A cosa serve

sACNView tiene un buffer per ogni flusso (0x00 e 0xDD) che contiene il pacchetto pronto da
inviare: le finestre, gli effetti e gli scenari scrivono i valori lì dentro, e il thread di
trasmissione (`CStreamServer::TickLoop`) lo spedisce quando è il momento. Prima di questa
modifica le due cose non erano coordinate: se il thread spediva mentre una scrittura era a metà,
usciva **un pacchetto con una parte dei valori vecchi e una dei nuovi**. Il pacchetto successivo,
inviato subito, era corretto.

Per un uso normale l'effetto è invisibile (un frame su molti, corretto entro ~23 ms). Per chi
prova un ricevitore invece conta:

- un pacchetto misto è un frame che **nessuna sorgente ha mai voluto inviare**: se il dispositivo
  in prova lo applica, sembra un suo errore (un flash di livelli sbagliati, un indirizzo che salta
  da una sorgente all'altra in LTP) e invece è un errore del trasmettitore;
- con le priorità per indirizzo (0xDD) un pacchetto misto può assegnare per un istante alcuni
  indirizzi a una sorgente e altri a un'altra, proprio nelle prove di merge per priorità;
- con la Universe Synchronization il ricevitore applica il frame al sync successivo: un frame
  misto resta in uscita per un intero ciclo di sync;
- gli scenari e i controlli `expect` presuppongono che ciò che sACNView invia sia esattamente ciò
  che lo scenario ha impostato.

Ora ogni pacchetto contiene un frame completo: o tutto il vecchio o tutto il nuovo.

## Cosa cambia

- `CStreamServer::editUniverse(handle, slots, edit)`: nuova funzione che esegue la scrittura
  `edit` tenendo `m_writeMutex`, lo stesso lock che il `TickLoop` tiene per tutto un giro di
  invio, e se `edit` restituisce `true` marca l'universo dirty (inviato subito). Il controllo "è
  cambiato?" e la scrittura avvengono insieme, sotto lo stesso lock.
- Usano `editUniverse()`: tutti i `setLevel()` di `sACNSentUniverse`, `setLevelRange()`,
  `setVerticalBar()`, `setHorizontalBar()` (effetti) e `writePriorityBuffer()` (priorità per
  indirizzo e valori piatti dell'handover PAP).
- Le scritture nell'intestazione del pacchetto, che prima non prendevano il lock, ora lo prendono
  e controllano che l'handle esista: `setUniversePriority()` (priorità della sorgente),
  `setUniverseName()` (nome della sorgente), `OptionsStreamTerminated()`. Gli altri campi
  (Preview, sync, sospensioni) lo prendevano già.
- Sicurezza in più: `editUniverse()` scrive solo se il buffer appartiene ancora a quell'universo.
  Gli handle di `CStreamServer` vengono riusati dopo uno stop; una scrittura tardiva con un
  puntatore vecchio (per esempio un effetto ancora in coda) viene ignorata invece di finire nella
  memoria di un altro universo o in memoria liberata.
- `setLevel(const QByteArray &)` limita ora la lunghezza allo Slot Count della sorgente, come gli
  altri `setLevel()` (prima un array più lungo poteva scrivere oltre il buffer).

**Costo e cessione del turno.** Ogni `setLevel()` prendeva già `m_writeMutex` per marcare
l'universo dirty (`SetUniverseDirty()`); ora la scrittura avviene dentro lo stesso lock invece che
subito prima, e il lock dura il tempo di copiare al massimo 512 byte. Su Windows però il
`TickLoop` gira senza pause: rilascia il lock e lo riprende subito, e un thread che aspetta per
scrivere può restare fermo a lungo. Nella prima esecuzione in CI di questa modifica il primo 0xDD
di `DmxStartDelaySendsPrioritiesFirst` è uscito dopo 120 ms invece che entro 100. Ora su Windows il
`TickLoop` cede il turno (`QThread::yieldCurrentThread()`) prima di riprendere il lock: torna
subito se nessun altro thread è pronto, quindi non rallenta l'invio, ma lascia entrare chi aspetta.
Su Linux e macOS il ciclo dormiva già 1 ms (poi ridotto a 0,1 ms, vedi [avvio-windows.md](avvio-windows.md)).

**Regola.** La funzione passata a `editUniverse()` non deve chiamare altre funzioni di
`CStreamServer`: il lock non è ricorsivo e andrebbe in deadlock.

## Test

In `tests/test_sender_packets.cpp`:

| Test | Cosa verifica |
|---|---|
| `LevelsNeverMixedInOnePacket` (universo 3801) | per 2 s i 512 livelli passano di continuo da tutti 0 a tutti 255 mentre la sorgente trasmette: ogni pacchetto 0x00 catturato è tutto 0 o tutto 255 |
| `PrioritiesNeverMixedInOnePacket` (3802) | lo stesso con le priorità per indirizzo (tutte 50 / tutte 150), con lo 0xDD a 50 Hz: ogni pacchetto 0xDD è uniforme |

Il difetto era una corsa tra thread: senza il lock i due test non fallivano a ogni esecuzione (la
finestra in cui un pacchetto esce misto è breve), quindi servono come garanzia di regressione più
che come riproduzione del difetto. Tutti gli altri test continuano a passare.

## Limiti

- `copyLevels()` legge il buffer senza lock: la lettura avviene nello stesso thread che scrive i
  livelli, e il `TickLoop` non li modifica, quindi non può leggere un valore a metà.
- Le sospensioni, i guasti e i timer della sorgente erano già sotto lock; il comportamento verso
  il ricevitore non cambia se non per l'assenza di pacchetti misti.

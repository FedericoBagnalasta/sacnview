# Fault injection in trasmissione (roadmap R5)

Funzioni della finestra Transmit per provare come un ricevitore reagisce a una sorgente che si
comporta in modo diverso dal normale. Nella fase 1 ci sono le prime due voci di R5; le altre sono
in [roadmap.md](roadmap.md).

## Cosa è stato aggiunto

**Stop senza Stream_Terminated (R5.1).** Pulsante **Stop (timeout)** accanto a Start, attivo solo
durante la trasmissione. Ferma la sorgente senza i 3 pacchetti di Stream_Terminated, su 0x00 e
su 0xDD: il ricevitore se ne accorge solo dopo il suo timeout di perdita dati (2,5 s). Serve a
provare la perdita della sorgente vincente in HTP/LTP e con PAP. Non è conforme a E1.31, quindi
non va usato come stop normale. Lo stop normale invece manda ora i 3 pacchetti di Stream_Terminated
subito (prima il primo partiva al keep-alive successivo, fino a ~850 ms dopo; test
`StopTerminatesAtOnce`).

**Preview modificabile durante la trasmissione (R5.4).** La casella **Blind-mode data** resta
attiva durante la trasmissione (solo E1.31 ratified): il bit Preview_Data cambia nei pacchetti
successivi, sia 0x00 sia 0xDD, senza fermare la sorgente.

## Come funziona

- `sACNSentUniverse::stopSending(bool terminate = true)`: con `terminate = false` chiama
  `CStreamServer::RemoveUniverse()` (rimozione immediata, la stessa usata dall'handover PAP) al
  posto di `DestroyUniverse()` per l'universo 0x00 e, se esiste, per lo 0xDD. Gli altri
  chiamanti non cambiano.
- `sACNSentUniverse::setPreview(bool)` / `isPreview()`: durante la trasmissione scrive il bit con
  `CStreamServer::OptionsPreviewData()` su entrambi gli universi e li marca dirty, così il nuovo
  valore esce subito. `OptionsPreviewData()` ora prende `m_writeMutex` e controlla che l'universo
  esista.
- Correzione: i riavvii interni della sorgente (cambio di universo, CID, slot count, password)
  usavano `startSending()` senza argomento e perdevano il bit Preview; ora lo mantengono.
- Finestra Transmit: `on_btnStopTimeout_pressed()` e `on_cbBlind_toggled()`; in
  `setUniverseOptsEnabled()` la casella Blind dipende solo dal protocollo e il pulsante Stop
  (timeout) è attivo solo durante la trasmissione.

## Test

In `tests/test_sender_packets.cpp`:

| Test | Cosa verifica |
|---|---|
| `StopWithoutTerminateIsSilent` | dopo lo stop nessun pacchetto 0x00 né 0xDD, e nessun pacchetto con Stream_Terminated |
| `StopTerminatesAtOnce` | stop normale: i 3 Stream_Terminated su 0x00 escono entro 300 ms dallo stop, il primo entro 100 ms |
| `PreviewChangesWhileSending` | il bit Preview_Data compare e scompare su 0x00 e 0xDD subito dopo il comando, senza Stream_Terminated e con sequenza continua |

## Limiti

- Il pulsante Stop (timeout) è sempre visibile: l'opzione "Modalità test avanzata" prevista per R5
  non c'è ancora.
- La finestra Multi Universe non ha né lo stop senza Stream_Terminated né il Preview.

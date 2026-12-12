# Correzioni dalla code review (R2.7)

Una code review del branch `feature/universe-sync-tx` (8 dicembre 2026) ha trovato otto problemi:
tre introdotti o peggiorati dal branch, due già presenti nell'upstream e tre minori. Sono tutti
corretti in questo commit, senza cambiare le regole del ricevitore di riferimento.

## Cosa cambia

| Problema | Correzione | File |
|---|---|---|
| **Timeout di trasmissione** ("Num seconds of sACN" nelle Preferenze): ogni `startSending()` creava un nuovo timer e `stopSending()` non fermava il vecchio; scaduto, il vecchio timer fermava la trasmissione successiva prima del suo timeout. Succedeva a ogni ripetizione di uno scenario, ai passi start/stop e ai cambi di universo, CID o numero di slot | Un solo timer per sorgente, creato al primo avvio: `startSending()` lo fa ripartire, `stopSending()` lo ferma (come gli altri timer della sorgente) | `src/sacn/sacnsender.cpp` |
| **Due test insieme**: una finestra Scenario e una Receiver Test (o due Scenario) potevano girare insieme; ognuna salva e ripristina le Preferenze di ricezione, e finendo nell'ordine sbagliato lasciavano cambiata la modalità di merge o il sync; la seconda toglieva anche i guasti del sync della prima | Un solo runner alla volta (`ScenarioRunner::s_busy`): un secondo avvio termina subito come interrotto, con il messaggio "Another scenario or receiver test is running: stop it first", senza toccare Preferenze né sorgenti. Il blocco si libera alla fine, allo stop e alla chiusura della finestra | `src/scenario/scenariorunner.*` |
| **Frequenza dello 0xDD oltre Max FPS**: impostata prima dello Start, una frequenza di keep-alive dello 0xDD (`papRate`, riquadro Advanced PAP) sopra il Max FPS della sorgente faceva ricadere il flusso a 1 Hz; impostata durante la trasmissione dava circa Max FPS | `CStreamServer::setSendFrequency()` limita la frequenza minima (keep-alive) alla massima invece di ricadere a 1 Hz, per ogni flusso; durante la trasmissione il ciclo di invio la limitava già | `src/sacn/sacnsender.cpp` |
| **Scritture oltre il buffer** (upstream): con meno di 512 slot, gli effetti barra verticale e orizzontale scrivevano fino allo slot 511; `setLevel(data, len, start)` con `start` > 0 limitava `len` al numero di slot e non ai slot rimasti | Le scritture si fermano a `m_slotCount`; `setLevel` ignora un `start` fuori dagli slot | `src/sacn/sacnsender.cpp` |
| **Casella Sync della Multi Universe**: durante la trasmissione applicava ogni cifra digitata (scrivendo 12 inviava prima l'indirizzo di sync 1) | Il valore si applica a casella completata (`setKeyboardTracking(false)`) | `src/ui/multiuniverse.cpp` |
| **Frequenza del sync master**: l'intervallo era arrotondato al millisecondo (700 Hz diventavano 1000, 300 Hz 333) | Ogni pacchetto è dovuto un periodo dopo il precedente, misurato con un `QElapsedTimer`; il timer viene armato ogni volta per il pacchetto successivo. Un timer in ritardo recupera al massimo 3 pacchetti, poi i tempi ripartono da quel momento; un cambio di frequenza vale da subito | `src/sacn/sacnsyncmaster.*` |
| **Destinazione del sync master**: un indirizzo unicast scritto male diventava multicast senza avviso | Start rifiuta, con un avviso, una destinazione non vuota che non sia un indirizzo IPv4 valido | `src/ui/syncfaultwindow.cpp` |

## Test

Nuovi test in `tests/test_sender_packets.cpp`:

| Test | Verifica |
|---|---|
| `TransmitTimeoutRestartsWithTheSource` | una sorgente fermata e riavviata trasmette per tutto il suo timeout |
| `PapRateAboveMaxFpsIsCapped` | 0xDD a 40 Hz con Max FPS 20, impostati prima dello Start: 5-13 pacchetti in 0,5 s (circa 10), non 0 o 1 |
| `LevelWritesStayInsideShortPackets` | barre e `setLevel` con `start` > 0 non scrivono oltre gli slot del pacchetto |
| `SyncMasterRateNotRoundedToMilliseconds` | sync master a 400 Hz: almeno 355 Hz (l'arrotondamento dava 333) |

Il test esistente `PrioritiesNeverMixedInOnePacket` chiede 0xDD a 50 Hz con Max FPS 44: ora lo
0xDD gira a circa 44 Hz invece di 1 Hz, e il test passa come prima. Esito della CI in
[test-automatici.md](test-automatici.md).

## Limiti

- Il blocco di un solo runner vale nel processo: due istanze di sACNView possono ancora girare
  insieme.
- Il sync master resta legato a un timer di Qt al millisecondo: la frequenza media è quella
  impostata, ma ogni pacchetto può partire fino a circa 1 ms dopo il suo tempo.
- Verificato solo in CI, non con un ricevitore reale.

## Semplificazione dopo la review (`/simplify`)

Una seconda revisione (riuso, semplicità, efficienza, livello della correzione) ha portato a:

- timer del timeout di trasmissione riusato invece di creato e distrutto a ogni avvio (tre punti di
  cancellazione in meno, nessuna cancellazione dentro il suo stesso segnale);
- frequenza dello 0xDD limitata in `CStreamServer::setSendFrequency()`, per ogni chiamante, invece
  che in un caso speciale della sorgente;
- sync master con una sola scadenza (`m_nextNs`) e un timer armato per il pacchetto successivo:
  circa un risveglio per pacchetto invece di due, e al massimo circa 1 ms di ritardo invece di
  mezzo periodo;
- blocco dei runner con un `std::atomic_bool` (bastava un flag);
- barra verticale scritta a passi di 32 fino a `m_slotCount`, controllo dell'indirizzo del sync
  master senza condizioni ridondanti;
- test più brevi (lo step dei test in CI passa da circa 585 a 583 s) e senza codice duplicato (`between()`, una
  funzione locale per l'ultimo pacchetto).

Lasciati com'erano: il controllo IPv4 ripetuto in cinque punti dell'interfaccia e degli scenari
(un aiuto comune toccherebbe codice fuori da questa modifica, e la finestra Transmit oggi accetta
anche IPv6); un aiuto comune per i due test del sync master; il ripristino della preferenza del
timeout nel `TearDown` di tutti i test.

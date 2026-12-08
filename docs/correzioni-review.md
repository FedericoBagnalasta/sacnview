# Correzioni dalla code review (R2.7)

Una code review del branch `feature/universe-sync-tx` (8 dicembre 2026) ha trovato otto problemi:
tre introdotti o peggiorati dal branch, due già presenti nell'upstream e tre minori. Sono tutti
corretti in questo commit, senza cambiare le regole del ricevitore di riferimento.

## Cosa cambia

| Problema | Correzione | File |
|---|---|---|
| **Timeout di trasmissione** ("Num seconds of sACN" nelle Preferenze): ogni `startSending()` creava un nuovo timer e `stopSending()` non fermava il vecchio; scaduto, il vecchio timer fermava la trasmissione successiva prima del suo timeout. Succedeva a ogni ripetizione di uno scenario, ai passi start/stop e ai cambi di universo, CID o numero di slot | `stopSending()` ferma ed elimina il timer della trasmissione | `src/sacn/sacnsender.cpp` |
| **Due test insieme**: una finestra Scenario e una Receiver Test (o due Scenario) potevano girare insieme; ognuna salva e ripristina le Preferenze di ricezione, e finendo nell'ordine sbagliato lasciavano cambiata la modalità di merge o il sync; la seconda toglieva anche i guasti del sync della prima | Un solo runner alla volta (`ScenarioRunner::s_active`): un secondo avvio termina subito come interrotto, con il messaggio "Another scenario or receiver test is running: stop it first", senza toccare Preferenze né sorgenti. Il blocco si libera alla fine, allo stop e alla chiusura della finestra | `src/scenario/scenariorunner.*` |
| **Frequenza dello 0xDD oltre Max FPS**: impostata prima dello Start, una frequenza di keep-alive dello 0xDD (`papRate`, riquadro Advanced PAP) sopra il Max FPS della sorgente faceva ricadere il flusso a 1 Hz; impostata durante la trasmissione dava circa Max FPS | La frequenza è limitata a Max FPS in entrambi i casi (`effectivePapRate()`) | `src/sacn/sacnsender.*` |
| **Scritture oltre il buffer** (upstream): con meno di 512 slot, gli effetti barra verticale e orizzontale scrivevano fino allo slot 511; `setLevel(data, len, start)` con `start` > 0 limitava `len` al numero di slot e non ai slot rimasti | Le scritture si fermano a `m_slotCount`; `setLevel` ignora un `start` fuori dagli slot | `src/sacn/sacnsender.cpp` |
| **Casella Sync della Multi Universe**: durante la trasmissione applicava ogni cifra digitata (scrivendo 12 inviava prima l'indirizzo di sync 1) | Il valore si applica a casella completata (`setKeyboardTracking(false)`) | `src/ui/multiuniverse.cpp` |
| **Frequenza del sync master**: l'intervallo era arrotondato al millisecondo (700 Hz diventavano 1000, 300 Hz 333) | Il tempo è misurato con un `QElapsedTimer`: il timer controlla a frequenza doppia (almeno ogni ms) e invia i pacchetti dovuti, al massimo 3 per controllo, poi il periodo riparte. Un cambio di frequenza fa ripartire il periodo | `src/sacn/sacnsyncmaster.*` |
| **Destinazione del sync master**: un indirizzo unicast scritto male diventava multicast senza avviso | Start rifiuta, con un avviso, una destinazione non vuota che non sia un indirizzo IPv4 valido | `src/ui/syncfaultwindow.cpp` |

## Test

Nuovi test in `tests/test_sender_packets.cpp`:

| Test | Verifica |
|---|---|
| `TransmitTimeoutRestartsWithTheSource` | una sorgente fermata e riavviata trasmette per tutto il suo timeout |
| `PapRateAboveMaxFpsIsCapped` | 0xDD a 40 Hz con Max FPS 20, impostati prima dello Start: circa 20 pacchetti al secondo (12-24), non 1 |
| `LevelWritesStayInsideShortPackets` | barre e `setLevel` con `start` > 0 non scrivono oltre gli slot del pacchetto |
| `SyncMasterRateNotRoundedToMilliseconds` | sync master a 400 Hz: almeno 355 Hz (l'arrotondamento dava 333) |

Il test esistente `PrioritiesNeverMixedInOnePacket` chiede 0xDD a 50 Hz con Max FPS 44: ora lo
0xDD gira a circa 44 Hz invece di 1 Hz, e il test passa come prima. Esito della CI in
[test-automatici.md](test-automatici.md).

## Limiti

- Il blocco di un solo runner vale nel processo: due istanze di sACNView possono ancora girare
  insieme.
- Il sync master resta legato a un timer di Qt: oltre qualche centinaio di Hz la frequenza media
  è corretta, ma i pacchetti escono a gruppi di 1-3 a ogni millisecondo.
- Verificato solo in CI, non con un ricevitore reale.

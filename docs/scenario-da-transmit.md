# Configurazione delle finestre Transmit come scenario (roadmap R2.4)

Le finestre Transmit non si salvano: chiuso sACNView, una prova montata a mano con più sorgenti
(universo, priorità, priorità per indirizzo, sync, unicast, livelli) va rifatta da capo. Ora si
salva come scenario e si riesegue identica dalla finestra Scenario, anche dopo averla modificata
o completata con i controlli `expect`. Le scelte sono in
[scelte-implementative.md](scelte-implementative.md), P12-P16.

## Come si usa

1. Aprire e configurare le finestre Transmit (anche senza avviarle).
2. Nella finestra **Scenario**, pulsante **From Transmit...**: si sceglie il file `.json`.
3. Lo scenario viene salvato e caricato subito nella finestra. Il log riporta cosa non è stato
   possibile salvare (vedi sotto), con un riepilogo in una finestra di dialogo.
4. Prima di avviarlo, fermare le finestre Transmit: altrimenti trasmettono anche loro sugli stessi
   universi.

## Cosa contiene lo scenario

- Una sorgente per ogni finestra Transmit aperta, in ordine di creazione: `T1`, `T2`, ... con
  nome, universo, priorità, Priority Mode, priorità per indirizzo, Slot Count, Sync Universe e
  Force Sync (solo con E1.31 ratified e sync attivo), indirizzo unicast, Preview (Blind-mode),
  e le impostazioni Advanced PAP (`dmxStartDelay`, `papSlotCount`, `papRate`).
- I passi: `start` di tutte le sorgenti a 0 ms; un passo `levels` per ogni tratto di indirizzi
  consecutivi con lo stesso livello diverso da 0, fino allo Slot Count; `stop` di tutte le
  sorgenti dopo 10 s (con Stream_Terminated). I tempi e la durata si cambiano nel file.
- Il ricevitore di riferimento: merge HTP/LTP e sync in ricezione come sono nelle Preferenze.

Esempio (due finestre sullo stesso universo):

```json
{
  "name": "Transmit windows",
  "description": "Saved from 2 Transmit window(s) on 2026-12-02T18:00:00: start at 0 ms, stop at 10000 ms.",
  "receiver": { "merge": "htp", "preroll": 2000, "sync": false },
  "sources": {
    "T1": { "name": "Desk", "universe": 1, "priority": 120 },
    "T2": { "name": "Backup", "universe": 1 }
  },
  "steps": [
    { "t": 0, "do": "start", "source": ["T1", "T2"] },
    { "t": 0, "do": "levels", "source": "T1", "range": [1, 4], "value": 255 },
    { "t": 0, "do": "levels", "source": "T2", "range": [1, 20], "value": 80 },
    { "t": 10000, "do": "stop", "source": ["T1", "T2"] }
  ]
}
```

## Cosa non viene salvato

Ogni caso è riportato nel log della finestra Scenario come nota:

- **Effetti e channel check**: si salvano i livelli delle schede Sliders e Grid; se la finestra è
  sulla scheda Effects o Channel Check, lo scenario contiene i livelli degli slider.
- **Protocollo**: Draft e Pathway Secure diventano E1.31 ratified (gli scenari usano solo quello).
- **Indirizzo unicast non valido**: diventa multicast.

Senza nota:

- il CID della finestra (lo scenario ne crea uno per sorgente: due sorgenti con lo stesso CID se
  le finestre trasmettono ancora darebbero un CID duplicato non voluto); per un CID fisso si
  aggiunge la chiave `cid` a mano;
- le frequenze minima e massima di invio (lo scenario usa quelle predefinite);
- i guasti in corso (Source faults, sospensioni Advanced PAP, Sync Faults): sono azioni, non
  configurazione, e si aggiungono come passi.

## Come funziona

- `transmitwindow::scenarioSource(id, notes)`: legge la configurazione dai controlli della
  finestra, che stia trasmettendo o no, e aggiunge a `notes` ciò che non si può salvare.
  `transmitwindow::levels()`: i livelli delle schede Sliders e Grid.
- `Scenario::fromConfiguration(sources, levels, holdMs)`: costruisce i passi (funzione pura, senza
  finestre, coperta dai test).
- `ScenarioWindow::on_btnFromTransmit_clicked()`: trova le finestre Transmit nella stessa area
  MDI, compone lo scenario, lo salva con `Scenario::save()` e lo carica.

## Test

In `tests/test_scenario.cpp`:

| Test | Cosa verifica |
|---|---|
| `ScenarioFormat.FromConfiguration` | passi generati (start, tratti di livelli, livelli oltre lo Slot Count esclusi, stop a 10 s) e file valido che si rilegge uguale, con priorità per indirizzo, sync, Force Sync e unicast |
| `ScenarioRun.FromConfigurationRuns` (universi 4340-4341) | lo scenario generato, passato dal formato JSON e con due controlli aggiunti, si esegue: ognuna delle due sorgenti arriva al ricevitore di riferimento con i suoi livelli |

La lettura dei controlli della finestra Transmit e il pulsante non hanno test automatici (le
finestre si verificano a mano).

## Limiti

- Solo le finestre Transmit: la Multi Universe non viene salvata.
- Non c'è il percorso inverso (aprire finestre Transmit da uno scenario): lo scenario si esegue
  dalla finestra Scenario.
- Verificato in CI per la parte senza finestre; il pulsante non è stato provato a mano.

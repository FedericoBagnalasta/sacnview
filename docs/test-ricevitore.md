# Test del ricevitore (modalità Receiver Test, roadmap R2.5)

Una sezione dell'applicazione per provare un ricevitore reale (il dispositivo in prova, per
esempio lo STM32F429) con una batteria di test ripetibile, senza strumenti di acquisizione (R6,
rimandata): sACNView invia le sorgenti, a ogni punto di verifica chiede all'operatore cosa mostra
il dispositivo e scrive un report. È il sostituto economico di R6: la verifica sul dispositivo è
manuale, ma guidata e registrata. Le scelte sono in
[scelte-implementative.md](scelte-implementative.md), sezione "Test del ricevitore (R2.5)" (V1-V13).

## Come si usa

Pulsante **Receiver Test** nella barra a sinistra (accanto a Scenario). La finestra ha tre parti.

**Device under test** (il dispositivo in prova):

| Controllo | Significato |
|---|---|
| **Destination** | Multicast, oppure unicast all'indirizzo IPv4 del dispositivo |
| **First universe** | Universo su cui ascolta il dispositivo: l'universo 1 dei test diventa questo, il 2 il successivo, e così via (anche gli indirizzi di sync) |
| **Modes and functions** | Cosa sa fare il dispositivo: **HTP merge**, **LTP merge**, **Per-address priority** (0xDD), **Universe synchronization**. I test che richiedono una funzione non selezionata non sono selezionabili e il report li elenca come non applicabili |
| **Verification** | **Checks on the device + sACNView receiver**: domande all'operatore e controlli automatici sul ricevitore di riferimento; **Checks on the device only**: solo le domande; **sACNView receiver only**: nessuna domanda, solo il ricevitore di riferimento (prova della batteria senza dispositivo, solo multicast) |

**Tests**: albero con le categorie e i test, con le caselle per scegliere cosa eseguire (la casella
di una categoria seleziona tutti i suoi test). Colonna **Needs**: le funzioni richieste; colonna
**Result**: l'esito dell'ultima esecuzione. Selezionando un test compaiono la descrizione, il
numero di domande e la durata. **Add folder...** aggiunge gli scenari `.json` di una cartella
(vedi "Scrivere un test"); la finestra di scelta parte da `Documenti\sACNView\Scenarios`.

Fino al 13 dicembre 2026 l'app mostrava "0 test": in `res/testsuite.qrc` il prefisso `/testsuite`
si sommava al percorso `testsuite/...` e i file finivano in `:/testsuite/testsuite/`. I test
automatici leggevano i file dal disco e non se ne accorgevano; ora il prefisso Ã¨ `/` e
`TestSuiteLibrary.FilesAreValid` carica anche la libreria compilata nelle risorse.

**Esecuzione**: **Start** esegue i test selezionati in ordine, **Stop** interrompe (le sorgenti si
fermano con Stream_Terminated), **Save report...** salva il report in Markdown.

Durante l'esecuzione:

- il riquadro **Check on the device** mostra in azzurro le indicazioni (passi `note`, per esempio
  "Watch the device: the source stops now") e in grassetto la domanda del passo `check`;
- a ogni domanda il test si ferma: le sorgenti continuano a trasmettere lo stato corrente e il
  tempo dello scenario riparte dopo la risposta. Si risponde con **Passed**, **Failed** o **Skip**,
  con una nota facoltativa per il report;
- se il dispositivo deve cambiare modalità di merge (test HTP e test LTP, con entrambe le funzioni
  selezionate) la finestra chiede di impostarla prima del test (**Continue** o **Skip this test**);
- tra un test e l'altro c'è una pausa di 0,5 s più i 2 s di preroll del test successivo.

Le impostazioni del dispositivo e la selezione dei test restano salvate tra una sessione e l'altra.

**Esito di un test**: *passed* se tutte le domande con risposta e tutti i controlli del ricevitore
di riferimento sono passati, *FAILED* se almeno uno è fallito, *not verified* se non è stato
verificato nulla (tutto saltato), *stopped* se interrotto.

**Unicast**: il ricevitore di riferimento di sACNView non vede il traffico unicast diretto al
dispositivo, quindi con l'unicast contano solo le domande (la verifica "sACNView receiver only" non
è ammessa).

## Libreria di test

In `res/testsuite/` (compilata nelle risorse, `:/testsuite`), 41 test in ordine di nome file: i 14
di base (01-14) e 27 sui casi limite e sulle combinazioni del catalogo `sACN_receiver_casi_limite_1.xlsx`
(15-41, R2.6), descritti con la mappatura caso per caso in
[test-ricevitore-casi-limite.md](test-ricevitore-casi-limite.md). Ogni
test ha controlli `expect` per il ricevitore di riferimento e domande `check` per il dispositivo.

| Categoria | Test | Richiede | Cosa verifica sul dispositivo |
|---|---|---|---|
| Basics | Single source: levels | — | ricezione e cambi di livello di una sorgente |
| Basics | Stream_Terminated: source lost at once | — | reazione immediata ai 3 Stream_Terminated (E1.31 6.2.6) |
| Basics | Source timeout: lost after 2.5 s | — | sorgente tenuta 2,5 s dopo l'ultimo pacchetto, poi persa (E1.31 6.7.1) |
| Priority | Priority: the highest source wins | — | vince la priorità più alta; la più bassa subentra allo stop |
| Priority | Priority: change while sending | — | cambio di priorità a trasmissione in corso, in su e in giù |
| Merge | HTP: highest level wins at equal priority | HTP | massimo per indirizzo tra due sorgenti alla stessa priorità |
| Merge | LTP: latest change wins at equal priority | LTP | vince l'ultimo cambio, anche se più basso |
| Per-address priority | Per-address priority: winner per address | PAP | vincitore diverso per indirizzo con lo 0xDD; cambio dello 0xDD |
| Per-address priority | Per-address priority 0: address not sourced | PAP | priorità 0 = indirizzo senza sorgente |
| Per-address priority | Per-address priority lost: back to the source priority | PAP | perdita dello 0xDD: dopo 2,5 s vale la priorità della sorgente |
| Synchronization | Synchronization: levels wait for the sync | Sync | Force_Synchronization 0: senza sync i nuovi livelli non si applicano, neanche dopo la perdita; si applicano al ritorno del sync |
| Synchronization | Synchronization lost with Force_Synchronization 1 | Sync | Force_Synchronization 1: i livelli si applicano dopo la perdita del sync (2,5 s) |
| Sequence | Sequence anomalies do not disturb a steady source | — | pacchetto duplicato, salto, numero vecchio e pacchetti persi non disturbano l'uscita (E1.31 6.7.2) |
| Options | Preview data is not output | — | i dati Preview non vanno in uscita (E1.31 6.2.6) |
| Priority | 15-17, 30, 33 | — (16: HTP) | priorità di universo 0, 0 contro 1 (D18), 200 e oltre 200, priorità che cambia ogni 50 ms, una sorgente su due universi con priorità diverse |
| Per-address priority | 18-26 | PAP (18: + HTP) | PAP contro priorità di universo, tre classi di priorità, 0xDD con meno valori, 0xDD prima dei livelli, buchi e ripiego, rilascio e ripresa di un indirizzo, valori oltre 200, livelli fermi con 0xDD attivo, perdite a cascata |
| Basics | 20 | PAP | pacchetti con meno di 512 slot |
| Merge | 27-29, 40, 41 | LTP o HTP (28, 40, 41: + PAP) | sequenze di cambi LTP, LTP per indirizzo con PAP, HTP con tre sorgenti con lo stesso nome; matrici delle 144 combinazioni a due sorgenti |
| Source loss | 31, 32 | — | presa di controllo e perdita di una sorgente prioritaria, perdite simultanee, ripartenza dopo Stream_Terminated, silenzio e ritorno |
| Sequence | 34 | — | anomalie di sequenza sulla sorgente vincente |
| Synchronization | 35-39 | Sync (36, 37: + HTP) | indirizzo di sync uguale all'universo, indirizzo 0, indirizzo mai visto, primo sync, sorgenti sincronizzate e no insieme, due indirizzi sullo stesso universo, dati trattenuti di una sorgente persa |

I test usano gli universi 1 e 2 (e gli indirizzi di sync 1, 3, 4, 5), spostati con **First universe**. Le
domande indicano gli universi con il segnaposto `{u1}`, sostituito con l'universo effettivo.

**Domande senza controllo automatico.** Nei test 16, 18, 25 e 28 il catalogo prevede per il
dispositivo un esito diverso da quello del ricevitore di riferimento (decisioni D18, D03, caso
PAP-10): in quei punti c'è solo la domanda, formulata secondo il catalogo. Il test 11 verifica
invece la regola del riferimento per Force_Synchronization 0, opposta alla decisione D09 del
catalogo. Dettagli in [test-ricevitore-casi-limite.md](test-ricevitore-casi-limite.md).

**Domande e tempi.** Una domanda ferma il tempo dello scenario ma non il dispositivo: i timeout
(2,5 s della sorgente, dello 0xDD e del sync) scorrono mentre l'operatore risponde. Per questo le
domande sono poste negli stati stabili, e i comportamenti che dipendono dal tempo si osservano
dopo un passo `note` ("Watch the device: ...") e si chiedono a cose fatte ("Did the device keep
... for about 2.5 s?").

## Scrivere un test

Un test è uno scenario ([scenari.md](scenari.md)) con alcune chiavi in più:

| Dove | Chiave | Significato |
|---|---|---|
| radice | `category` | categoria nell'albero (senza: il nome della cartella aggiunta) |
| radice | `requires` | funzioni richieste al dispositivo: `htp`, `ltp`, `pap`, `sync` |
| passo | `"check": "testo"` | domanda all'operatore; l'esecuzione aspetta la risposta |
| passo | `"note": "testo"` | indicazione all'operatore; l'esecuzione prosegue |
| testo | `{uN}` | universo N del file, dopo lo spostamento di First universe |

```json
{
  "name": "Single source: levels",
  "description": "One source at priority 100 sends levels on addresses 1-8.",
  "category": "Basics",
  "sources": { "A": { "universe": 1, "priority": 100, "name": "Receiver test A" } },
  "steps": [
    { "t": 0,    "do": "start", "source": "A" },
    { "t": 1800, "do": "levels", "source": "A", "range": [1, 4], "value": 50 },
    { "t": 2100, "expect": { "universe": 1, "range": [1, 4], "value": 50, "source": "A" } },
    { "t": 2200, "check": "Universe {u1}: do addresses 1-4 show 50?" },
    { "t": 2800, "do": "stop", "source": "A" }
  ]
}
```

Gli stessi file si eseguono anche nella finestra **Scenario**: lì le domande compaiono in una
finestra di dialogo e le note nel log. Per aggiungere un test alla libreria integrata si aggiunge
il file in `res/testsuite/` e in `res/testsuite.qrc` (un test in CI verifica che ci siano entrambi).

Una copia della libreria si trova in `Documenti\sACNView\Scenarios\Library`: la crea l'app la prima
volta che si apre una finestra di scelta degli scenari, e ricopia i file mancanti (quelli
modificati restano come sono). Gli scenari propri vanno in `Documenti\sACNView\Scenarios`.

## Report

Markdown con: data, configurazione del dispositivo (destinazione, primo universo, funzioni,
verifica); riepilogo dei test con l'esito; elenco dei test non applicabili; per ogni test eseguito
la tabella delle verifiche (domande con risposta e nota, controlli del ricevitore di riferimento
con il valore letto).

## Come funziona

- **Formato** (`src/scenario/scenario.*`): passi `ScenarioStep::Type::Check` e `Note` con il testo
  in `text`; `Scenario::category` e `requirements` (chiave `requires`); `Scenario::retarget(base,
  unicast)` sposta universi, indirizzi di sync (sorgenti e azioni `sync`, `syncFault`, `syncSkip`,
  `syncMaster`) e controlli, e imposta la destinazione di sorgenti e sync master;
  `Scenario::text(step)` sostituisce `{uN}`.
- **Esecuzione** (`src/scenario/scenariorunner.*`): `setManualChecks(true)` fa fermare il runner a
  ogni `check` (fase `WaitingCheck`, segnale `checkRequested`) fino a `answerCheck(verdict, note)`;
  il tempo di attesa viene tolto dalla timeline (`m_pausedMs`). Senza, i `check` sono registrati
  come saltati. `setReferenceEnabled(false)` registra gli `expect` come saltati senza usare il
  ricevitore di riferimento. I risultati hanno `check` e `skipped`; nel CSV l'esito `skipped`.
- **Libreria** (`src/scenario/testsuite.*`): `TestSuite::load()` legge i `.json` di una cartella
  (anche `:/testsuite`), `missing()` le funzioni mancanti, `outcome()` l'esito di un test.
- **Finestra** (`src/ui/receivertestwindow.*`, costruita nel codice): un `ScenarioRunner` per test
  nel thread dedicato, come la finestra Scenario; impostazioni in `QSettings`, gruppo
  `ReceiverTest`.
- **Finestra Scenario**: risponde ai `check` con una finestra di dialogo e mostra gli esiti
  `skipped`.

## Test

In `tests/test_scenario.cpp`:

| Test | Cosa verifica |
|---|---|
| `ScenarioFormat.CheckNoteCategoryRequires` | lettura e scrittura di `check`, `note`, `category`, `requires`; segnaposto; errori (testo vuoto, chiavi in più, funzione sconosciuta) |
| `ScenarioFormat.Retarget` | spostamento di universi, sync delle sorgenti e delle azioni, controlli, destinazione unicast e ritorno al multicast; rifiuto fuori da 1-63999 senza modifiche |
| `ScenarioRun.CheckPausesTimeline` (universo 4350) | il runner si ferma al `check`, la risposta arriva dopo 1,5 s con una nota; il controllo successivo esce 300 ms dopo il `check` sulla timeline, non 1,5 s in ritardo; esito e nota nei risultati |
| `ScenarioRun.ChecksAndReferenceCanBeSwitchedOff` (4351-4352) | senza domande il `check` è saltato e il test passa; senza ricevitore di riferimento un `expect` sbagliato è saltato; esiti `TestSuite::outcome()` |
| `TestSuiteLibrary.FilesAreValid` | i 41 file della libreria si leggono, sono tutti in `res/testsuite.qrc`, hanno categoria, descrizione, domande e controlli |
| `TestSuiteLibrary.ReferenceResultsHold` (4400-4810) | ogni test della libreria, spostato su altri universi come fa la finestra, passa sul ricevitore di riferimento: i controlli automatici della libreria sono coerenti con le regole del ricevitore |

La finestra non ha test automatici e non è stata provata a mano; l'ultimo test garantisce che le
sequenze della libreria producano il comportamento atteso da un ricevitore conforme alle regole
del ricevitore di riferimento.

## Limiti

- Non si avvia mentre gira uno scenario nella finestra Scenario (e viceversa): entrambi cambiano
  le Preferenze di ricezione (R2.7, [correzioni-review.md](correzioni-review.md)).
- La verifica sul dispositivo è manuale: la precisione dei tempi osservati (per esempio "entro
  circa 1 s", "dopo circa 2,5 s") dipende dall'operatore.
- Una domanda ferma lo scenario, non i timeout del dispositivo: un test che pone domande in uno
  stato non stabile darebbe risultati diversi a seconda del tempo di risposta.
- Il ricevitore di riferimento non vede l'unicast: con il dispositivo in unicast contano solo le
  domande.
- Il comportamento alla perdita dei dati del dispositivo (hold last look, rilascio) è suo: le
  domande lo accettano entrambi, salvo dove E1.31 impone un tempo.
- Non ci sono ancora test di pacchetti malformati, carico o condizioni di rete (proposte R8-R10
  della roadmap).

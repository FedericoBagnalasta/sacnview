# Test del ricevitore: casi limite dal catalogo (R2.6)

Ampliamento della libreria integrata del [test del ricevitore](test-ricevitore.md) a partire dal
catalogo `sACN_receiver_casi_limite_1.xlsx` (versione v2 del 2026-12-02: 157 casi nel foglio Casi,
i fogli Combinazioni_Merge, Combinazioni_Stato e Combinazioni_Sync, le decisioni D01-D23). La
libreria passa da 14 a 41 test: 25 scritti a mano sui casi limite e sulle combinazioni difficili da
riprodurre con una console, più 2 "matrici" generate dal foglio Combinazioni_Merge (144
combinazioni, un indirizzo per combinazione).

Questo documento dice, caso per caso, che cosa è diventato un test, che cosa era già coperto e che
cosa è stato saltato, con il motivo.

## Criteri

- **Implementato**: il caso si può riprodurre con le azioni degli scenari (sorgenti, priorità,
  PAP, sospensioni dei flussi, pause, Terminate & Resume, anomalie di sequenza, guasti del sync,
  CID fissi, Slot Count ridotti) e l'esito atteso è chiaro e osservabile sull'uscita del dispositivo.
- **Verifica**: ogni test ha domande per l'operatore (`check`) e controlli sul ricevitore di
  riferimento di sACNView (`expect`). Dove la decisione del catalogo è diversa dalla regola del
  ricevitore di riferimento (scelte del proprietario, non modificate), il punto divergente ha
  **solo la domanda**, formulata secondo il catalogo; il test di CI `ReferenceResultsHold`
  controlla le altre parti. Elenco in [Divergenze](#divergenze-tra-catalogo-e-ricevitore-di-riferimento).
- **Saltato**, con uno di questi motivi:

| Motivo | Significato |
|---|---|
| R8 | Serve un pacchetto costruito o malformato (campi errati, lunghezze, start code alternativi, numeri di sequenza scelti, universo 0 o oltre 63999). Il trasmettitore di sACNView invia solo pacchetti validi: rimandato a R8 (generatore di pacchetti malformati, [roadmap](roadmap.md)) |
| Aperto | L'esito dipende da una decisione ancora aperta nel catalogo (D12, D20, D21, D22, D23) |
| N | L'esito dipende da N, il numero massimo di sorgenti per universo del dispositivo: nel foglio Parametri vale 2 ma è segnato come segnaposto |
| Non chiaro | L'esito atteso non è definito o contraddice un altro caso |
| Non osservabile | Il caso riguarda stato interno, CPU, rete (IGMP) o un dettaglio che l'uscita non mostra |
| Non riproducibile | sACNView non sa generare la condizione (più interfacce di rete, priorità nell'intestazione dello 0xDD, 0xDD sincronizzati) |
| Accensione | Richiede di accendere il dispositivo durante il test; l'esito ammesso ("transitori possibili") non è verificabile |
| Configurazione | Dipende da come è configurato il dispositivo (universi in ascolto, cambio di modalità di merge), che il test non controlla |
| Conflitto | Decisione del catalogo opposta a una regola del ricevitore di riferimento che il test esistente verifica: non aggiunto, segnalato |

## Riepilogo

Foglio Casi (157): 61 implementati nei nuovi test (5 con una parte verificata solo dall'operatore),
12 già coperti dai test 01-14, 12 impliciti o coperti in parte, 72 saltati (R8 33, N 15, Aperto 5,
Non osservabile 5, Non riproducibile 5, Non chiaro 3, Accensione 3, Configurazione 2, Conflitto 1).

Fogli delle combinazioni: Combinazioni_Merge tutte e 144 (test 40 e 41); Combinazioni_Stato: 16
stati raggiungibili su 24 (8 impossibili o non applicabili), 15 coperti e ST-06 non osservabile;
Combinazioni_Sync, 30 righe: 14 coperte (10 da test nuovi), 8 senza effetto atteso, 6 R8, 2 in
conflitto (SY-13 e SY-15, Force_Synchronization 0).

## I nuovi test

Tutti nella cartella `res/testsuite/`, in inglese come gli altri. Il riferimento ai casi è anche
nella descrizione di ogni test. "Domanda" = punti verificati solo dall'operatore.

| File | Categoria | Richiede | Casi del catalogo | Note |
|---|---|---|---|---|
| 15-priority-zero | Priority | - | PRI-01, PRI-07 | |
| 16-priority-zero-vs-one | Priority | htp | PRI-08 | Domanda sulla parte con D18 |
| 17-priority-out-of-range | Priority | - | PRI-10, VAL-16 | Esito finale uguale; il transitorio differisce (D04) |
| 18-pap-vs-universe-priority | Per-address priority | pap, htp | PAP-20, PAP-16, PAP-11 | Domanda sull'indirizzo 3 (D18) |
| 19-three-priority-classes | Per-address priority | pap | MRG-16 | Più la caduta alla priorità successiva |
| 20-short-packets | Basics | pap | VAL-24, PAP-03 | Due universi |
| 21-pap-before-levels | Per-address priority | pap | PAP-05, PAP-06, PAP-07; ST-03, ST-04, ST-07, ST-08 | Livelli già impostati all'avvio; il ritardo di A rispetto al catalogo si verifica solo a occhio (vedi Divergenze) |
| 22-pap-refresh-fallback | Per-address priority | pap | PAP-19, PAP-09, PAP-15, PAP-08; ST-12 | 0xDD a 10 Hz per avere buchi precisi |
| 23-pap-release-takeover | Per-address priority | pap | PAP-17, PAP-14, PAP-13 | |
| 24-pap-out-of-range | Per-address priority | pap | PAP-12 | Esito finale uguale; il transitorio differisce (D05) |
| 25-pap-levels-stop | Per-address priority | pap | PAP-10; ST-16 | Domanda sulla perdita (K11) |
| 26-pap-loss-cascade | Per-address priority | pap | INT-12; ST-22 | |
| 27-ltp-change-sequence | Merge | ltp | MRG-07, MRG-08, MRG-12, MRG-11 | |
| 28-ltp-per-address-pap | Merge | ltp, pap | MRG-13, MRG-14 | Domanda su MRG-14 (D03) |
| 29-htp-three-sources | Merge | htp | MRG-03, MRG-04, MRG-05, MRG-06, SRC-10 | Tre sorgenti con lo stesso nome |
| 30-priority-oscillation | Priority | - | PRI-06 | Cambi ogni 0,5 s e ogni 50 ms |
| 31-priority-takeover-loss | Source loss | - | PRI-11, TMO-08 | Domanda sul "flash" di TMO-08 |
| 32-terminate-restart-pause | Source loss | - | TMO-06, TMO-01, SEQ-15; ST-20 | |
| 33-two-universes-shared-cid | Priority | - | SRC-11, MRG-17, TMO-10, SEQ-10 | Stesso CID su due universi |
| 34-sequence-winning-source | Sequence | - | SEQ-16, SEQ-04, SEQ-05, SEQ-07 | Solo robustezza (livelli invariati) |
| 35-sync-addresses | Synchronization | sync | SYN-16, SYN-04, SYN-11, SYN-01; SY-01, SY-04, SY-25, SY-27 | |
| 36-sync-mixed-sources | Synchronization | sync, htp | INT-04, INT-08, SYN-07, SYN-17 (in parte); SY-11 | |
| 37-sync-two-addresses | Synchronization | sync, htp | INT-06, INT-05, SYN-14 (2 indirizzi) | |
| 38-sync-never-seen | Synchronization | sync | SYN-12, SYN-03, SYN-24, SYN-08; SY-07, SY-08, SY-19, SY-20 | |
| 39-sync-pending-lost | Synchronization | sync | SYN-21, SYN-20 | |
| 40-merge-matrix-htp | Merge | pap, htp | MC-001 ... MC-048 | Generato dal foglio |
| 41-merge-matrix-ltp | Merge | pap, ltp | MC-049 ... MC-144 | Generato dal foglio |

### Le matrici di merge (40, 41)

Ogni riga di Combinazioni_Merge è un indirizzo: l'indirizzo n del test 40 è MC-0nn, l'indirizzo n
del test 41 è MC-(n+48). Le due sorgenti inviano priorità per indirizzo con i valori delle classi
del foglio (0, 1, 100, 200; la classe "priorità 1" è realizzata con PAP = 1, la variante "priorità
di universo 0 → 1" è nei test 16 e 18), i livelli della riga (A 50, 100 o 200; B 100) e, nel test
41, l'ordine dei cambi: sugli indirizzi dove "Ultimo cambio" è A, A imposta prima un valore
provvisorio e cambia di nuovo dopo B. Gli esiti attesi sono quelli calcolati dalle formule del
foglio (vincitore e livello; "NESSUNO" = nessuna sorgente). La domanda all'operatore elenca i
livelli attesi per gruppi di indirizzi.

I file sono stati generati con uno script PowerShell dal foglio (non fa parte del repository): se il
foglio cambia, i due file vanno rigenerati o corretti a mano.

### Ritorno del sync nei test 36-38

sACNView invia il pacchetto di sync dopo i dati dell'indirizzo: quando un guasto `syncFault` viene
tolto, il primo sync parte solo con il pacchetto dati successivo (un cambio o il keep-alive). Per
avere un rilascio immediato e tempi ripetibili, dopo ogni ritorno del sync la sorgente cambia
l'indirizzo 512 (valori 1, 2), che nessuna domanda e nessun controllo considerano.

## Divergenze tra catalogo e ricevitore di riferimento

Le regole del ricevitore di riferimento sono decise dal proprietario e non sono state cambiate. Dove
il catalogo (le decisioni per il dispositivo in prova) dice altro:

| Caso / decisione | Catalogo | Ricevitore di riferimento | Nei test |
|---|---|---|---|
| D18 (PRI-08, PAP-11) | Priorità di universo 0 vale 1 | 0 < 1, come E1.31 (scelta ereditata) | 16 e 18: solo domanda nel punto divergente |
| D03 (MRG-14) | Riprendere un indirizzo (PAP 0 → >0) è un cambio LTP | Un cambio di priorità non è un cambio LTP (M11) | 28: solo domanda |
| PAP-10, D23 | Senza livelli per 2,5 s la sorgente è persa anche se lo 0xDD continua | La sorgente che invia solo 0xDD resta con gli ultimi livelli (K11) | 25: solo domanda |
| D04 (VAL-16) | Pacchetto con priorità > 200 scartato: la sorgente si perde al timeout | Sorgente esclusa subito (S6) | 17: controlli solo dopo 2,5 s, dove gli esiti coincidono |
| D05 (PAP-12) | 0xDD con valori > 200 scartato: la PAP precedente vale fino al timeout | Sorgente esclusa subito | 24: controlli solo dopo 2,5 s |
| D09 (SYN-10, SY-13, SY-15) | Al timeout del sync si esce sempre dalla modalità sincrona, anche con Force_Synchronization 0 | Con Force_Synchronization 0 continua a trattenere (Y3) | Non aggiunto. **Il test esistente 11-sync-hold verifica la regola del riferimento: un dispositivo costruito secondo D09 lo fallisce** |
| D11 (SYN-18, SYN-19, INT-03) | Anche lo 0xDD è trattenuto dal sync | Lo 0xDD si applica all'arrivo (Y13); sACNView non mette l'indirizzo di sync nello 0xDD (regola del progetto) | Non riproducibile |
| PAP-07 | Se lo 0xDD è arrivato prima, i livelli si applicano dal primo pacchetto 0x00 | Il primo 0x00 di una sorgente che finora inviava solo 0xDD viene scartato: la sorgente è accettata al pacchetto 0xDD successivo e i livelli dal pacchetto dati seguente (logica ereditata, `waited_for_dd`) | 21: 0xDD a 10 Hz e controllo 1,5 s dopo i primi livelli, dove gli esiti coincidono |
| D02 | Nessun campionamento all'avvio | Campionamento di 1,5 s all'apertura del listener | Nessun effetto: il preroll di 2 s lo esaurisce prima di ogni test |
| D07 (VAL-18) | Una sorgente Preview non rinfresca il timer: passando a Preview esce al timeout | Esce subito (S5a) | 14: il controllo è dopo il timeout, gli esiti coincidono |

Nei test con divergenza la descrizione lo dice, e le domande sono formulate secondo il catalogo:
nella modalità "domande + ricevitore di riferimento" il report mostra il ricevitore di riferimento
solo per i controlli dove i due concordano.

## Mappatura caso per caso

Legenda: **Nuovo NN** = test nuovo; **Coperto NN** = test già presente (01-14); **Implicito** = verificato
da molti test senza un test dedicato; **Parziale** = coperta solo una parte; **Saltato (motivo)**.

### Validazione pacchetto (VAL)

| Caso | Esito | Dove / motivo |
|---|---|---|
| VAL-01 ... VAL-09 | Saltato (R8) | Preamble, post-amble, identificatore ACN, vector, DMP, first property address, address increment errati |
| VAL-10 | Saltato (R8) | Property value count incoerente |
| VAL-11 | Saltato (R8) | Flags/length errati, datagramma troncato |
| VAL-12, VAL-13 | Saltato (R8) | Universo 0 o oltre 63999: gli scenari accettano solo 1-63999 |
| VAL-14 | Saltato (Configurazione) | Serve un dispositivo che non ascolta l'universo usato; si prova a mano con una finestra Transmit |
| VAL-15 | Saltato (R8) | Campo universo diverso dal gruppo multicast |
| VAL-16 | Nuovo 17 | Priorità 201 e 255 |
| VAL-17 | Saltato (R8) | Bit riservati delle opzioni |
| VAL-18 | Coperto 14 | Preview mai nel merge; "non occupa slot, non rinfresca il timer" non è osservabile |
| VAL-19, VAL-20 | Saltato (R8) | Start code alternativi: sACNView non li invia |
| VAL-21 | Saltato (Non chiaro) | (a) CID nullo: esito "normale o scartato, da documentare"; (b) due dispositivi con lo stesso CID: l'uscita dipende dall'intreccio dei pacchetti |
| VAL-22 | Saltato (Non riproducibile) | Due interfacce di rete |
| VAL-23 | Saltato (R8) | Nome non terminato o UTF-8 non valido |
| VAL-24 | Nuovo 20 | |
| VAL-25, VAL-26 | Saltato (R8) | 0xDD malformato; pacchetto non valido con sequenza avanti |

### Numeri di sequenza (SEQ)

Le anomalie di sequenza di sACNView valgono per un solo pacchetto e i pacchetti seguenti (le 3
ripetizioni e i keep-alive) portano gli stessi livelli con numeri validi: lo scarto di un singolo
pacchetto non si vede sull'uscita. Per questo i casi sui confini della finestra si verificano solo come
robustezza (uscita stabile, nessun cambio di sorgente).

| Caso | Esito | Dove / motivo |
|---|---|---|
| SEQ-01 | Implicito | Ogni test: il primo numero di una sorgente nuova è qualsiasi |
| SEQ-02 | Saltato (R8) | Serve partire da un numero preciso (254) |
| SEQ-03 | Parziale: Coperto 13, Nuovo 34 | Duplicato con livelli invariati; con livelli diversi serve R8 |
| SEQ-04 | Parziale: Nuovo 34 | Numero vecchio a distanza 1 e 19, livelli invariati |
| SEQ-05 | Parziale: Nuovo 34 | Distanza 19 (scartato) e 20 (nuovo stream), livelli invariati |
| SEQ-06 | Saltato (R8) | Pacchetto in ritardo dopo il wrap |
| SEQ-07 | Parziale: Coperto 13, Nuovo 34 | Salto di 150 |
| SEQ-08 | Saltato (R8) | La ripartenza da 0 o 110 dipende dal numero corrente, che non si sceglie; con numeri vicini l'esito è una "cecità" di circa 10 pacchetti, non prevedibile nei tempi |
| SEQ-09 | Implicito | Tutti i test con più sorgenti |
| SEQ-10 | Nuovo 33 | Contatori separati per universo con lo stesso CID |
| SEQ-11 | Implicito / R8 | sACNView usa un contatore unico per 0x00 e 0xDD (tutti i test PAP); la variante con contatori separati richiede R8 |
| SEQ-12 | Saltato (Aperto D22) | |
| SEQ-13 | Saltato (R8) | Sync duplicati o vecchi con dati in attesa |
| SEQ-14 | Saltato (R8) | Solo duplicati per 3 s |
| SEQ-15 | Nuovo 32 | Silenzio di 4 s e ritorno come sorgente nuova |
| SEQ-16 | Nuovo 34 | |
| SEQ-17 | Saltato (N) | |
| SEQ-18 | Saltato (R8) | Il pacchetto scartato dovrebbe portare un valore diverso |

### Priorità di universo (PRI)

| Caso | Esito | Dove / motivo |
|---|---|---|
| PRI-01 | Nuovo 15 | |
| PRI-02 | Coperto 04 | |
| PRI-03 | Coperto 06, 07 | |
| PRI-04, PRI-05 | Coperto 05 | |
| PRI-06 | Nuovo 30 | Ogni 50 ms, non a ogni frame |
| PRI-07 | Nuovo 15 | Esito uguale in HTP e LTP (B è anche la sorgente più recente) |
| PRI-08 | Nuovo 16 | Solo domanda nella parte con D18 |
| PRI-09 | Saltato (Non riproducibile) | Il campo priorità dello 0xDD non è impostabile a parte |
| PRI-10 | Nuovo 17 | |
| PRI-11 | Nuovo 31 | |

### Priorità per indirizzo (PAP)

| Caso | Esito | Dove / motivo |
|---|---|---|
| PAP-01 | Coperto 09 | |
| PAP-02 | Coperto 08; Nuovo 19 | |
| PAP-03 | Nuovo 20 | 0xDD con 50 valori |
| PAP-04 | Saltato (R8) | 0xDD senza valori |
| PAP-05 | Nuovo 21 | |
| PAP-06 | Nuovo 21, 36 | |
| PAP-07 | Nuovo 21 | "Subito" verificato solo dall'operatore: il riferimento accetta i livelli un po' dopo |
| PAP-08 | Coperto 10; Nuovo 22 | |
| PAP-09 | Nuovo 22 | Anche in 10 |
| PAP-10 | Nuovo 25 | Solo domanda sulla perdita |
| PAP-11 | Nuovo 18 | Solo domanda |
| PAP-12 | Nuovo 24 | |
| PAP-13 | Nuovo 23 | Anche in 09 |
| PAP-14 | Nuovo 23 | "Nessun transitorio" non verificabile a occhio |
| PAP-15 | Nuovo 22 | |
| PAP-16 | Nuovo 18 | |
| PAP-17 | Nuovo 23 | |
| PAP-18 | Saltato (Aperto D20) | |
| PAP-19 | Nuovo 22 | Buchi di 1,5 s e 3,5 s con 0xDD a 10 Hz |
| PAP-20 | Nuovo 18 | |
| PAP-21 | Saltato (N, Aperto D23) | |

### Merge HTP / LTP (MRG)

| Caso | Esito | Dove / motivo |
|---|---|---|
| MRG-01 | Coperto 01 | |
| MRG-02 | Coperto 06 | |
| MRG-03 ... MRG-06 | Nuovo 29 | |
| MRG-07, MRG-08 | Nuovo 27 | |
| MRG-09 | Saltato (Accensione) | E in LTP l'esito dipende dall'ordine di arrivo dopo l'accensione |
| MRG-10 | Saltato (Non chiaro) | L'ordine di due pacchetti nello stesso ciclo non è controllabile, quindi l'esito non è prevedibile |
| MRG-11, MRG-12 | Nuovo 27 | MRG-12 con una sorgente a priorità minore che cambia per ultima |
| MRG-13 | Nuovo 28 | |
| MRG-14 | Nuovo 28 | Solo domanda (D03) |
| MRG-15 | Saltato (Configurazione) | La modalità del dispositivo si cambia a mano |
| MRG-16 | Nuovo 19 | |
| MRG-17 | Nuovo 33 | |

### Timeout, terminazione, perdita (TMO)

| Caso | Esito | Dove / motivo |
|---|---|---|
| TMO-01 | Nuovo 32 | Controlli a 1,9 s e 3,3 s di silenzio; il confine esatto non è verificabile a occhio |
| TMO-02 | Coperto 02 | |
| TMO-03, TMO-04 | Saltato (R8) | Livelli diversi nel pacchetto di terminazione; un solo pacchetto di terminazione |
| TMO-05 | Coperto 03 | |
| TMO-06 | Nuovo 32 | Terminate & Resume con 1 s di attesa |
| TMO-07 | Coperto 03 | "U2 non toccato" non provato |
| TMO-08 | Nuovo 31 | Il "flash" è solo una domanda: il ricevitore di riferimento non ha l'algoritmo di assestamento ETC |
| TMO-09 | Saltato (Non chiaro) | Dice che con PAP l'attesa di 1,5 s si riapplica anche se la sorgente invia lo 0xDD; PAP-07 dice il contrario |
| TMO-10 | Nuovo 33 | |
| TMO-11 | Saltato (Aperto D22) | |

### Limite sorgenti e avvio (SRC)

| Caso | Esito | Dove / motivo |
|---|---|---|
| SRC-01 ... SRC-07 | Saltato (N) | |
| SRC-08 | Saltato (N, Aperto D23) | |
| SRC-09 | Saltato (Accensione) | |
| SRC-10 | Nuovo 29 | |
| SRC-11 | Nuovo 33 | |
| SRC-12, SRC-13 | Saltato (N) | |

### Sync (SYN)

| Caso | Esito | Dove / motivo |
|---|---|---|
| SYN-01 | Nuovo 35 | |
| SYN-02 | Coperto 11, 12 | |
| SYN-03 | Nuovo 38 | Due universi sullo stesso indirizzo di sync |
| SYN-04 | Nuovo 35 | |
| SYN-05 | Saltato (Non osservabile) | |
| SYN-06 | Saltato (R8) | |
| SYN-07 | Nuovo 36 | |
| SYN-08 | Parziale: Nuovo 38 | Passaggio a un indirizzo mai usato; verso un indirizzo già attivo non provato |
| SYN-09 | Implicito | sACNView invia i sync con un CID proprio, diverso da quello delle sorgenti |
| SYN-10 | Saltato (Conflitto D09) | Vedi Divergenze |
| SYN-11 | Nuovo 35; Coperto 12 | |
| SYN-12 | Nuovo 38 | |
| SYN-13 | Saltato (R8) | |
| SYN-14 | Parziale: Nuovo 37 | Due indirizzi su un universo; 2N dipende da N |
| SYN-15 | Saltato (N, Non osservabile) | |
| SYN-16 | Nuovo 35 | |
| SYN-17 | Parziale: Nuovo 36, 37 | Più sorgenti con buffer propri; lo stesso indirizzo per due sorgenti dello stesso universo non è provato |
| SYN-18, SYN-19 | Saltato (Non riproducibile) | 0xDD sincronizzati (D11) |
| SYN-20, SYN-21 | Nuovo 39 | |
| SYN-22 | Saltato (R8) | |
| SYN-23 | Saltato (Non osservabile) | Con i sync continui la differenza è di millisecondi |
| SYN-24 | Nuovo 38 | |
| SYN-25 | Saltato (Non osservabile) | Iscrizioni IGMP |
| SYN-26 | Saltato (R8) | |
| SYN-27 | Saltato (N, Non osservabile) | |

### Interazioni multiple (INT)

| Caso | Esito | Dove / motivo |
|---|---|---|
| INT-01 | Parziale: Coperto 10, Nuovo 22 | Ripiego sulla priorità di universo con priorità diverse, non in HTP a pari priorità |
| INT-03 | Saltato (Non riproducibile) | D11 |
| INT-04 | Nuovo 36 | |
| INT-05, INT-06 | Nuovo 37 | |
| INT-07 | Saltato (Aperto D12) | |
| INT-08 | Nuovo 36 | |
| INT-09 | Saltato (Non osservabile) | |
| INT-10 | Saltato (Non osservabile) | Come TMO-08 ma con dati in attesa: richiede l'algoritmo di assestamento; la parte senza sync è in 31 |
| INT-11 | Saltato (N, Aperto D23) | |
| INT-12 | Nuovo 26 | |
| INT-13 | Saltato (Accensione) | |
| INT-14 | Saltato (Aperto D21) | |

### Combinazioni_Stato

| Stati | Esito |
|---|---|
| ST-01, ST-02 | Non applicabili (nessun pacchetto) |
| ST-05, ST-11, ST-13, ST-15, ST-17, ST-23 | Impossibili (segnati così nel foglio) |
| ST-03, ST-04, ST-07, ST-08 | Nuovo 21 |
| ST-06 | Non osservabile (solo 0xDD scaduto, nessun livello mai ricevuto) |
| ST-09, ST-10 | Coperto 08, 09; Nuovo 18, 19 |
| ST-12 | Coperto 10; Nuovo 22 |
| ST-14, ST-18 | Coperto 03 (ST-18 per analogia: stesso esito) |
| ST-16 | Nuovo 25 (solo domanda) |
| ST-19, ST-20 | Coperto 02; Nuovo 32 |
| ST-21, ST-22, ST-24 | Nuovo 26 (A termina con lo 0xDD attivo) |

### Combinazioni_Sync

| Righe | Esito |
|---|---|
| SY-01, SY-04 | Nuovo 35 |
| SY-02, SY-03, SY-05, SY-06, SY-09, SY-17, SY-21, SY-29 | Nessun effetto atteso: implicito nei test di sync |
| SY-07, SY-08, SY-19, SY-20 | Nuovo 38 |
| SY-11, SY-23 | Nuovo 36, 37 |
| SY-12, SY-24 | Implicito (tutti i test di sync) |
| SY-13, SY-15 | Saltato (Conflitto D09, Force_Synchronization 0) |
| SY-16, SY-28 | Coperto 11 (ritorno del sync con Force 0); con Force 1 non osservabile |
| SY-25, SY-27 | Nuovo 35 |
| SY-10, SY-14, SY-18, SY-22, SY-26, SY-30 | Saltato (R8: sync con sequenza non valida) |

### Foglio Fonti e Matrice_Interazioni

Non contengono casi propri. Le coppie di funzioni del foglio Matrice_Interazioni che restano
senza test guidati sono quelle con Validazione (R8) e con Limite sorgenti (N), più Sequence con
LTP, HTP e Sync (servono pacchetti scartati con livelli diversi: R8).

## Test eseguiti

- `TestSuiteLibrary.FilesAreValid`: ora si aspetta 41 test, tutti nella risorsa `res/testsuite.qrc`.
- `TestSuiteLibrary.ReferenceResultsHold`: esegue tutti i 41 test sul ricevitore di riferimento
  (CI, job `tests`).

## Limiti

- Le domande dei test con divergenza seguono il catalogo: su un dispositivo che segue E1.31 alla
  lettera (o le scelte di sACNView) la risposta giusta è "Failed", come dicono le domande.
- I casi con N vanno ripresi quando N sarà fissato: servono N+1 sorgenti, che gli scenari già
  permettono.
- Le anomalie di sequenza provano solo la robustezza; i confini della finestra con livelli diversi
  aspettano R8.
- Il catalogo non è stato eseguito su un ricevitore reale; anche questi test sono verificati solo
  sul ricevitore di riferimento in CI.

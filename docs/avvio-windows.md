# Avvio su Windows: blocco di Smart App Control

## Problema

Il 14 dicembre 2026 l'installer della build `d859153`, scaricato dalla CI (`Windows (1).zip`),
installava sACNView, ma all'apertura Windows lo bloccava con un avviso sul server di pubblicazione
che non si poteva verificare. Le versioni precedenti, scaricate e installate allo stesso modo sullo
stesso PC, si erano aperte senza problemi.

## Indagine

Fatti ricavati dal PC (registro eventi `Microsoft-Windows-CodeIntegrity/Operational`, voci di
registro di Explorer e del driver NVIDIA, che annota ogni avvio di un programma con interfaccia):

| Build | Installata | Esito |
|---|---|---|
| `57bcff5`, `56badcd` | 18 novembre 2026 | avviata |
| `775cd72` | 2 dicembre 2026 | avviata |
| `dc42746` | 13 dicembre 2026, 21:14 | avviata |
| `d859153` | 14 dicembre 2026, dalle 22:28 | bloccata a ogni tentativo (5 volte), bloccato anche il disinstallatore |
| `d859153`, stesso file (stesso hash SHA-256) | 21 dicembre 2026 | **avviata** |

- Chi blocca: **Smart App Control** (criterio `VerifiedAndReputableDesktop`, eventi 3077 e 3118).
  È attivo dal 20 agosto 2026 e il suo stato non è cambiato da allora.
- Il blocco non è un virus: nessun rilevamento di Microsoft Defender, nessun nome di minaccia.
- L'eseguibile non è firmato e non ha informazioni di versione (proprietà del file vuote: nome,
  produttore, descrizione, versione 0.0.0.0). Così sono anche tutte le build precedenti e
  l'upstream senza firma.
- Tra le versioni la build e l'installer non sono cambiati: dalla prima build del fork le
  modifiche alla CI e a CMake riguardano solo i test (CI solo Windows, preset dei test, nuovi
  file sorgente). Lo script dell'installer è quello dell'upstream.

## Causa

Smart App Control chiede al servizio cloud di Microsoft un giudizio su ogni programma da avviare.
Se il giudizio è incerto e il file non ha una firma valida, lo blocca
([FAQ di Microsoft](https://support.microsoft.com/windows/smart-app-control-faq-285ea03d-fa88-4d56-882e-6698afdb7003)).
Un file non firmato riparte da zero a ogni nuova versione
([reputazione SmartScreen](https://learn.microsoft.com/windows/apps/package-and-deploy/smartscreen-reputation)):
ogni build della CI è un file nuovo, e il giudizio può essere diverso da una build all'altra.

Per `d859153` il giudizio è stato negativo il 14 dicembre e positivo una settimana dopo, sullo
stesso file: il PC invia a Microsoft i file sconosciuti da analizzare, e il giudizio si aggiorna.
Microsoft non pubblica i criteri, quindi non si può sapere perché `d859153` sia stata bloccata e
`dc42746` no.

## Soluzione (senza firma digitale)

Non esiste un modo garantito per evitare il blocco senza firma, a parte disattivare Smart App
Control (non fatto: per riattivarlo può servire reinstallare Windows). Le misure adottate rendono
il blocco meno probabile e, se capita, senza conseguenze:

1. **Informazioni di versione** in `sACNView.exe` e nell'installer: nome, produttore, descrizione,
   nome originale del file, copyright, versione `0.0.1.<numero di commit>` con l'hash del commit.
   Un eseguibile con le proprietà vuote è tipico dei programmi sospetti; con le informazioni il
   file si identifica come tutti i programmi normali. Non è documentato quanto pesi sul giudizio
   di Microsoft: è una misura utile, non una garanzia.
   - `res/sacnview_version.rc.in`, generato da CMake (`configure_file`) in `sacnview_version.rc`.
   - `install/win64/install.nsi`: `VIProductVersion` e `VIAddVersionKey`, con la versione passata
     da `install/install.cmake` (`PRODUCT_VERSION_NUM`).
2. **Versione portatile**: la CI pubblica, accanto all'installer, `sACNView_<commit>_portable.zip`
   con gli stessi file installati. Si estrae in una cartella qualsiasi e si apre `sACNView.exe`.
   Una build nuova si prova senza disinstallare quella che funziona: se Windows la blocca, la
   versione precedente resta utilizzabile (il 14 dicembre era stato bloccato anche il
   disinstallatore). Se mancano le librerie di Visual C++, nella cartella c'è `vc_redist.x64.exe`.
3. **Controllo nella CI**: il job `build` fallisce se `sACNView.exe` o l'installer non hanno le
   informazioni di versione.

## Se una build viene bloccata

- Usare la build precedente (versione portatile o installata) e riprovare la nuova dopo qualche
  giorno: per `d859153` è bastata una settimana.
- Per accelerare, si può inviare il file a Microsoft come falso positivo dal portale di invio file
  di Microsoft Security Intelligence (account Microsoft richiesto; vale per quel file soltanto).
- Le prove sui dispositivi si possono fare anche su un PC senza Smart App Control.

## Verifiche eseguite

- 21 dicembre 2026: avvio di `C:\Program Files\sACNView\sACNView.exe` (`d859153`, SHA-256
  `FAE5DD9E…4FB6`, lo stesso bloccato il 14 dicembre): in esecuzione, nessun nuovo evento di
  blocco.
- CI: build con le informazioni di versione controllate e ZIP portatile negli artefatti.

## Limiti

- Ogni nuova build può ancora essere bloccata finché Microsoft non la giudica attendibile.
- La firma digitale (esclusa per scelta) resta l'unico modo per non dipendere dal giudizio.

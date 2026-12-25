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
| `cfaafdf` (installer e versione portatile) | 21 dicembre 2026, 23:02 | bloccata |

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

## Soluzione: sACNView in WSL

Il 21 dicembre 2026 Smart App Control ha bloccato anche la build `cfaafdf`, che aveva già le
informazioni di versione: prima l'installer (23:02), poi la versione portatile (23:03). Le misure
su Windows descritte più sotto quindi **non bastano**.

Smart App Control controlla i programmi Windows, non quelli Linux eseguiti in WSL. sACNView si
compila in Ubuntu (WSL2) sullo stesso PC e la finestra compare sul desktop di Windows (WSLg).
Non serve la firma e Smart App Control resta attivo.

Preparazione (una volta sola; Ubuntu 26.04, Qt 6.10.2, GCC 15.2):

```
wsl -d Ubuntu -u root -- bash -lc "apt-get update && apt-get install -y build-essential cmake ninja-build qt6-base-dev qt6-multimedia-dev libqt6opengl6-dev qt6-tools-dev qt6-tools-dev-tools qt6-l10n-tools qt6-wayland libgl1-mesa-dev libpcap-dev zlib1g-dev"
wsl -d Ubuntu -- bash -lc "git clone --recurse-submodules -b feature/universe-sync-tx https://github.com/FedericoBagnalasta/sacnview.git ~/sacnview"
wsl -d Ubuntu -- bash -lc "cmake -S ~/sacnview -B ~/sacnview-build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build ~/sacnview-build"
```

Avvio (il terminale resta occupato finché l'app è aperta):

```
wsl -d Ubuntu -- bash -lc "~/sacnview-build/sACNView"
```

Aggiornamento all'ultima versione del branch:

```
wsl -d Ubuntu -- bash -lc "cd ~/sacnview && git pull --ff-only && cmake -S . -B ~/sacnview-build && cmake --build ~/sacnview-build"
```

### Rete verso i dispositivi (da completare)

Con la rete predefinita di WSL (`nat`) l'app è dietro una rete virtuale: i pacchetti sACN multicast
non arrivano ai dispositivi e viceversa. Serve la rete `mirrored`, in `C:\Users\<utente>\.wslconfig`:

```
[wsl2]
networkingMode=mirrored
```

poi `wsl --shutdown`, che ferma tutto ciò che gira in WSL, container Docker compresi. Può servire
anche una regola del firewall Hyper-V per l'UDP 5568 in ingresso. Non ancora applicato né provato.

## Misure sulla build Windows (non sufficienti)

Non esiste un modo garantito per evitare il blocco su Windows senza firma, a parte disattivare Smart
App Control (non fatto). Queste misure restano utili, ma non hanno evitato il blocco di `cfaafdf`:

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

- Usare sACNView in WSL (vedi sopra), oppure la build Windows precedente, e riprovare la nuova dopo qualche
  giorno: per `d859153` è bastata una settimana.
- Per accelerare, si può inviare il file a Microsoft come falso positivo dal portale di invio file
  di Microsoft Security Intelligence (account Microsoft richiesto; vale per quel file soltanto).
- Le prove sui dispositivi si possono fare anche su un PC senza Smart App Control.

## Verifiche eseguite

- 21 dicembre 2026: avvio di `C:\Program Files\sACNView\sACNView.exe` (`d859153`, SHA-256
  `FAE5DD9E…4FB6`, lo stesso bloccato il 14 dicembre): in esecuzione, nessun nuovo evento di
  blocco.
- CI: build con le informazioni di versione controllate e ZIP portatile negli artefatti.
- 21 dicembre 2026: installer e versione portatile di `cfaafdf` bloccati (eventi 3077).
- 25 dicembre 2026: `cfaafdf` compilata in WSL (88 passi, nessun errore), app avviata, finestra
  "sACNView (Ubuntu)" sul desktop di Windows, nessun blocco. Provati i comandi di avvio e aggiornamento.

## Limiti

- Ogni nuova build Windows può ancora essere bloccata finché Microsoft non la giudica attendibile.
- In WSL non sono ancora verificati la rete verso i dispositivi e i tempi di trasmissione; i test
  automatici girano solo nella CI Windows (GoogleTest viene scaricato solo lì).

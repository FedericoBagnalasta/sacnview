# Build per Windows

> **Stato della verifica.** La build Windows è verificata dalla **CI** (GitHub Actions,
> `windows-2022`, Visual Studio 2022, Qt 6.8.3): il job `build` compila l'applicazione e
> l'installer, il job `tests` compila ed esegue i test (vedi [test-automatici.md](test-automatici.md)).
> I comandi qui sotto sono quelli della CI; su un PC di sviluppo non sono ancora stati eseguiti.
> Linux e macOS non vengono compilati in questo fork.

## Prerequisiti
- Visual Studio 2022 (anche Community o Build Tools) con il carico di lavoro C++.
- Qt 6.8.3 o successivo, kit `msvc2022_64`, con il modulo Qt Multimedia (la CI usa 6.8.3).
- CMake (3.25 o successivo, per i preset versione 6) e Git.
- Solo per l'installer: NSIS e il plugin SimpleFW (Simple Firewall Plugin, versione Unicode).
  Se `makensis` è nel `PATH`, l'installer viene creato dalla build.

## Passi
1. Clonare con i submodule:
   ```
   git clone --recurse-submodules -b feature/universe-sync-tx https://github.com/FedericoBagnalasta/sacnview.git
   cd sacnview
   ```
   Già clonato senza submodule: `git submodule update --init libs/blake2 themes/Qt-Frameless-Window-DarkStyle`
   (`tools/depot_tools` non serve).
2. Impostare la cartella di Qt: `set QT_ROOT_DIR=C:\Qt\6.8.3\msvc2022_64`
3. Aprire **x64 Native Tools Command Prompt for VS 2022** (non la versione x86 o senza etichetta:
   Qt non verrebbe trovato).
4. Configurare con un preset: `cmake --preset windows-x64-release-installer`
   (alternative: `windows-x64-release`, `windows-x64-debug`).
5. Compilare, dalla cartella del repository:
   ```
   cmake --build --preset windows-x64-release-installer
   ```
   Il generatore Visual Studio è multi-configurazione: `cmake --build .` senza `--config Release`
   (come indicato nel README dell'upstream) compila la configurazione **Debug**. Il build preset
   imposta già Release.

   Installer: `install\win64\sACNView_<versione>.exe` (solo con NSIS nel `PATH`).

## Test
```
cmake --preset windows-x64-debug-tests
cmake --build --preset windows-x64-debug-tests
ctest --preset windows-x64-debug-tests
```
Dettagli in [test-automatici.md](test-automatici.md).

## Problemi frequenti
- "Qt non trovato": `QT_ROOT_DIR` errata o prompt x86.
- Non tentare la build macOS (regola del progetto).

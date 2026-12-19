# Szalagfelvevő

Saját macOS felvevőprogram az Elgato Video Capture (EM2860 / CX23102) USB eszközhöz:
közvetlenül olvassa az eszközt (libusb + `driver/` emcap meghajtó), és ffmpeg-gel kódol.
Apple Silicon, macOS 13+.

## Fordítás

```bash
cd app
./build.sh              # fordítás + telepítés a /Applications mappába
./build.sh --no-install # csak fordítás: app/build/Szalagfelvevő.app
```

Kell hozzá: Xcode Command Line Tools, Homebrew, `libusb` és `ffmpeg` (a szkript telepíti).

## Könyvtárak

- `app/Sources/` – SwiftUI program (`main.swift`), frissítő (`Updater.swift`)
- `app/Resources/` – ikon (`AppIcon.icns`, `make_icon.py`)
- `driver/` – emcap meghajtó (`emcap.c/h`), `cx/` – cx231xx/cx25840 Linux-forrás kernel-shimmel, `cx/fw/` firmware
- `TELEPITES.txt` – telepítési útmutató a felhasználónak

## Kiadás (beépített frissítő)

A program indításkor (legfeljebb 6 óránként) és a „Frissítések keresése…” menüpontból
lekérdezi a `https://api.github.com/repos/SomosMedia/szalagfelvevo/releases/latest` címet.

1. Verzió emelése az `app/build.sh` Info.plist részében (`CFBundleShortVersionString`, `CFBundleVersion`).
2. `./build.sh --no-install`
3. `ditto -c -k --keepParent "app/build/Szalagfelvevő.app" dist/Szalagfelvevo-X.Y.zip`
4. GitHub kiadás `vX.Y` címkével, csatolmány: `Szalagfelvevo-X.Y.zip`; a leírás jelenik meg a frissítési ablakban.

A frissítő ellenőrzi a bundle azonosítót (`local.szalagfelvevo`), hogy a verzió újabb-e,
és a `codesign -v --deep` eredményt; a régi verziót a
`~/Library/Application Support/Szalagfelvevo/elozo_verzio/` mappába teszi.
Napló: `~/Library/Logs/Szalagfelvevo/szalagfelvevo.log`.

## Licenc

A `driver/cx/src/` alatti cx231xx/cx25840 forrás a Linux kernelből származik (GPL-2.0),
ezért a teljes projekt GPL-2.0 alatt használható. A `driver/cx/fw/` firmware a linux-firmware
csomagból származik, annak licence szerint terjeszthető.

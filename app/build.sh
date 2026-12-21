#!/bin/bash
# Szalagfelvevő – fordítás (univerzális: Apple Silicon + Intel) és telepítés
#   ./build.sh                 fordítás + telepítés a Programok mappába
#   ./build.sh --no-install    csak fordítás: app/build/Szalagfelvevő.app
# Környezeti változók:
#   ARCHS="arm64 x86_64"       mely architektúrákra (alap: mindkettő)
#   FFMPEG_BIN=/út/ffmpeg      ha meg van adva, a programba csomagolja (pendrive-os telepítőhöz)
set -e
cd "$(dirname "$0")"
DRV="../driver"
LU="../third_party/libusb"
ARCHS="${ARCHS:-arm64 x86_64}"
MINOS=13.0

echo "== 1/3 Fejlesztői eszközök"
if ! xcrun --find swiftc >/dev/null 2>&1; then
  echo "Hiányzik az Xcode Command Line Tools, most felugrik a telepítő. Utána futtasd újra."
  xcode-select --install || true; exit 1
fi

echo "== 2/3 Fordítás ($ARCHS)"
APP="build/Szalagfelvevő.app"
rm -rf build
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
BINS=()
for A in $ARCHS; do
  O="$PWD/build/obj-$A"; mkdir -p "$O/libusb"
  CF="-arch $A -mmacosx-version-min=$MINOS"
  # libusb (statikusan, a forrásból – nem kell hozzá Homebrew)
  for f in core descriptor hotplug io strerror sync os/darwin_usb os/events_posix os/threads_posix; do
    xcrun clang $CF -O2 -w -I"$LU" -I"$LU/libusb" -I"$LU/libusb/os" -c "$LU/libusb/$f.c" -o "$O/libusb/$(basename $f).o"
  done
  rm -f "$O/libusb.a"; ar rcs "$O/libusb.a" "$O"/libusb/*.o
  bash "$DRV/build_driver.sh" "$O" "$PWD/$LU/libusb" $CF
  xcrun swiftc -O -parse-as-library -swift-version 5 -target "$A-apple-macos$MINOS" \
    -import-objc-header "$DRV/emcap.h" \
    Sources/main.swift Sources/Updater.swift "$O/libemcap.a" "$O/libusb.a" \
    -framework IOKit -framework CoreFoundation -framework Security \
    -o "$O/Szalagfelvevo"
  BINS+=("$O/Szalagfelvevo")
done
lipo -create "${BINS[@]}" -output "$APP/Contents/MacOS/Szalagfelvevo"

cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>Szalagfelvevő</string>
  <key>CFBundleDisplayName</key><string>Szalagfelvevő</string>
  <key>CFBundleIdentifier</key><string>local.szalagfelvevo</string>
  <key>CFBundleExecutable</key><string>Szalagfelvevo</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>1.7</string>
  <key>CFBundleVersion</key><string>10</string>
  <key>LSMinimumSystemVersion</key><string>13.0</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>LSApplicationCategoryType</key><string>public.app-category.video</string>
</dict></plist>
PLIST
cp Resources/AppIcon.icns "$APP/Contents/Resources/AppIcon.icns"
if [ -n "$FFMPEG_BIN" ]; then
  echo "   ffmpeg a csomagba: $FFMPEG_BIN"
  cp "$FFMPEG_BIN" "$APP/Contents/Resources/ffmpeg"; chmod 755 "$APP/Contents/Resources/ffmpeg"
  codesign --force -s - "$APP/Contents/Resources/ffmpeg"
fi
codesign --force --deep -s - "$APP"
lipo -info "$APP/Contents/MacOS/Szalagfelvevo"

if [ "$1" = "--no-install" ]; then echo "Kész (telepítés nélkül): $PWD/$APP"; exit 0; fi
echo "== 3/3 Telepítés a Programok mappába"
if ! command -v ffmpeg >/dev/null && [ -z "$FFMPEG_BIN" ] && [ ! -x "$HOME/Library/Application Support/Szalagfelvevo/ffmpeg" ]; then echo "Figyelem: nincs ffmpeg ezen a gépen (brew install ffmpeg, vagy a pendrive-os telepítő)."; fi
rm -rf "/Applications/Szalagfelvevő.app"
cp -R "$APP" /Applications/
echo "Kész! Indítás: Programok → Szalagfelvevő"

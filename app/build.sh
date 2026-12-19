#!/bin/bash
# Szalagfelvevő – fordítás és telepítés Apple Silicon Mac-re
set -e
cd "$(dirname "$0")"
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"
DRV="../driver"

echo "== 1/4 Fejlesztői eszközök"
if ! xcrun --find swiftc >/dev/null 2>&1; then
  echo "Hiányzik az Xcode Command Line Tools, most felugrik a telepítő. Utána futtasd újra."
  xcode-select --install || true; exit 1
fi
if ! command -v brew >/dev/null; then echo "Nincs Homebrew: https://brew.sh"; exit 1; fi

echo "== 2/4 libusb és ffmpeg"
brew list libusb >/dev/null 2>&1 || brew install libusb
command -v ffmpeg >/dev/null || brew install ffmpeg
LIBUSB="$(brew --prefix libusb)"

echo "== 3/4 Fordítás"
APP="build/Szalagfelvevő.app"
rm -rf build
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" build/obj
bash "$DRV/build_driver.sh" "$PWD/build/obj" "$LIBUSB/include/libusb-1.0" -arch arm64 -mmacosx-version-min=13.0
xcrun swiftc -O -parse-as-library -swift-version 5 -target arm64-apple-macos13.0 \
  -import-objc-header "$DRV/emcap.h" \
  Sources/main.swift Sources/Updater.swift build/obj/libemcap.a "$LIBUSB/lib/libusb-1.0.a" \
  -framework IOKit -framework CoreFoundation -framework Security \
  -o "$APP/Contents/MacOS/Szalagfelvevo"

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
  <key>CFBundleShortVersionString</key><string>1.3</string>
  <key>CFBundleVersion</key><string>5</string>
  <key>LSMinimumSystemVersion</key><string>13.0</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>LSApplicationCategoryType</key><string>public.app-category.video</string>
</dict></plist>
PLIST
cp Resources/AppIcon.icns "$APP/Contents/Resources/AppIcon.icns"
codesign --force --deep -s - "$APP"

if [ "$1" = "--no-install" ]; then echo "Kész (telepítés nélkül): $PWD/$APP"; exit 0; fi
echo "== 4/4 Telepítés a Programok mappába"
rm -rf "/Applications/Szalagfelvevő.app"
cp -R "$APP" /Applications/
echo "Kész! Indítás: Programok → Szalagfelvevő"

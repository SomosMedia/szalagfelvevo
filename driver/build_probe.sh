#!/bin/bash
# Builds and runs the Elgato Video Capture probe on macOS (Apple Silicon).
# usage: ./build_probe.sh [seconds] [composite|svideo]
set -e
cd "$(dirname "$0")"
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"

if ! command -v brew >/dev/null; then echo "HIBA: Homebrew nincs telepítve"; exit 1; fi
brew list libusb >/dev/null 2>&1 || brew install libusb
LIBUSB="$(brew --prefix libusb)"

bash ./build_driver.sh build "$LIBUSB/include/libusb-1.0" -arch arm64 -mmacosx-version-min=13.0
clang -O2 -Wall -arch arm64 -mmacosx-version-min=13.0 -I"$LIBUSB/include/libusb-1.0" -o emcap_probe probe.c build/libemcap.a \
  "$LIBUSB/lib/libusb-1.0.a" -framework IOKit -framework CoreFoundation -framework Security -lpthread
echo "BUILD OK"

if pgrep -fl "Elgato Video Capture" >/dev/null; then
  echo "FIGYELEM: fut az Elgato Video Capture program, zárd be!"; pgrep -fl "Elgato Video Capture"
fi

mkdir -p out
./emcap_probe "${1:-6}" "${2:-composite}" out | tee out/probe_log.txt

if command -v ffmpeg >/dev/null && [ -s out/probe.yuv ]; then
  ffmpeg -v error -y -f rawvideo -pix_fmt yuyv422 -s 720x576 -r 25 -i out/probe.yuv \
    -vf "select='eq(n\,10)+eq(n\,40)+eq(n\,70)'" -fps_mode passthrough out/frame_%d.png || true
  ffmpeg -v error -y -f rawvideo -pix_fmt yuyv422 -s 720x576 -r 25 -i out/probe.yuv \
    -vf "select='eq(n\,40)',separatefields,tile=2x1" -frames:v 1 out/fields.png || true
  if [ -s out/probe.pcm ]; then
    ffmpeg -v info -f s16le -ar 48000 -ac 2 -i out/probe.pcm -af volumedetect -f null - 2>&1 | grep -E "mean_volume|max_volume" | tee -a out/probe_log.txt || true
  fi
fi
ls -la out

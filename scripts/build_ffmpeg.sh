#!/bin/bash
# Statikus ffmpeg (x264 + VideoToolbox) egy architektúrára, macOS-en.
# usage: scripts/build_ffmpeg.sh arm64|x86_64 OUTDIR
# A Szalagfelvevőnek ennyi kell: bwdif, hqdn3d, scale, unsharp, drawbox, crop szűrők; libx264,
# h264_videotoolbox, hevc_videotoolbox, ffv1, aac, pcm; mkv/mp4 konténer; pipe/fifo bemenet.
set -euo pipefail
A="$1"; OUT="$(mkdir -p "$2" && cd "$2" && pwd)"
FFV="${FFMPEG_VERSION:-7.1.1}"
X264_COMMIT="${X264_COMMIT:-stable}"
MINOS=13.0
W="$OUT/work-$A"; P="$OUT/prefix-$A"; mkdir -p "$W" "$P"
HOSTARCH="$(uname -m)"
case "$A" in arm64) XH=aarch64-apple-darwin ;; x86_64) XH=x86_64-apple-darwin ;; *) echo "arch?"; exit 1 ;; esac
CF="-arch $A -mmacosx-version-min=$MINOS"
export PKG_CONFIG_PATH="$P/lib/pkgconfig"

cd "$W"
if [ ! -d x264 ]; then git clone --depth 1 --branch "$X264_COMMIT" https://code.videolan.org/videolan/x264.git; fi
cd x264
CC="clang" ./configure --host="$XH" --prefix="$P" --enable-static --disable-cli --enable-pic \
  --extra-cflags="$CF" --extra-asflags="$CF" --extra-ldflags="-arch $A" \
  || CC="clang" ./configure --host="$XH" --prefix="$P" --enable-static --disable-cli --enable-pic --disable-asm \
       --extra-cflags="$CF" --extra-ldflags="-arch $A"
make -j"$(sysctl -n hw.ncpu)" && make install
cd "$W"

if [ ! -d "ffmpeg-$FFV" ]; then curl -fsSL "https://ffmpeg.org/releases/ffmpeg-$FFV.tar.xz" | tar xJ; fi
cd "ffmpeg-$FFV"
CROSS=""; if [ "$A" != "$HOSTARCH" ]; then CROSS="--enable-cross-compile"; fi
./configure --prefix="$P" --arch="$A" --target-os=darwin $CROSS \
  --cc="clang $CF" --cxx="clang++ $CF" --extra-ldflags="-arch $A -L$P/lib" --extra-cflags="-I$P/include" \
  --pkg-config-flags=--static --enable-static --disable-shared \
  --enable-gpl --enable-libx264 \
  --disable-autodetect --enable-videotoolbox --enable-audiotoolbox --enable-pthreads \
  --disable-ffplay --disable-ffprobe --disable-doc --disable-network --disable-debug \
  --disable-indevs --disable-outdevs
make -j"$(sysctl -n hw.ncpu)"
cp ffmpeg "$OUT/ffmpeg-$A"
lipo -info "$OUT/ffmpeg-$A"

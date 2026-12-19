#!/bin/bash
# Builds libemcap.a (V1 EM2860 + V2 CX23102 driver) into $1 (default: build/).
# usage: ./build_driver.sh OUTDIR LIBUSB_INCLUDE_DIR [extra clang flags...]
set -e
cd "$(dirname "$0")"
OUT="${1:-build}"; LUI="$2"; shift 2 || true
mkdir -p "$OUT/cxobj"
CC="${CC:-clang}"
# Linux kernel sources (cx231xx / cx25840) are compiled against a minimal kernel shim.
CXF="-O2 -w -fno-common -fno-stack-protector -ffreestanding -fno-builtin-printf -nostdinc -Icx/shim -Icx/src -include cx/shim/kshim.h"
for f in cx25840-core cx25840-audio cx25840-vbi cx25840-firmware cx231xx-core cx231xx-avcore cx231xx-i2c cx231xx-pcb-cfg cxk; do
  $CC $CXF "$@" -c "cx/src/$f.c" -o "$OUT/cxobj/$f.o"
done
$CC -O2 -Wall -I"$LUI" "$@" -c emcap.c -o "$OUT/cxobj/emcap.o"
rm -f "$OUT/libemcap.a"
ar rcs "$OUT/libemcap.a" "$OUT"/cxobj/*.o
echo "libemcap.a OK"

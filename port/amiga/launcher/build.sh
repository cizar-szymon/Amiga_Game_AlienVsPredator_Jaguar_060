#!/bin/sh
# okno startowe (GadTools): sh port/amiga/launcher/build.sh -> port/amiga/launcher/build/AvPJaguar
# bez -lamiga: amiga.lib zasłania sprintf z libnix
set -e
cd "$(dirname "$0")/../../.."
W=$(pwd -W 2>/dev/null || pwd)
mkdir -p port/amiga/launcher/build
MSYS_NO_PATHCONV=1 docker run --rm -v "$W:/w" -w /w amigadev/crosstools:m68k-amigaos-gcc10 bash -c '
export PATH=/opt/m68k-amigaos/bin:$PATH
D=""
m68k-amigaos-gcc -O2 $D -std=gnu99 -Wall -Wno-unused-parameter -Wno-pointer-sign -noixemul -mcpu=68020 -mtune=68060 -fno-peephole2 \
  -o port/amiga/launcher/build/AvPJaguar port/amiga/launcher/launcher.c
ls -l port/amiga/launcher/build/AvPJaguar'

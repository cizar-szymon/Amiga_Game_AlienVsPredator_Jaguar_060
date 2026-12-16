#!/bin/sh
# Amiga native build (Docker, bebbo gcc 10): sh port/amiga/native/build.sh -> port/amiga/native/build/AvPGame
# (needs port/src/gpu_blobs.c, made from your ROM: see README.md)
set -e
cd "$(dirname "$0")/../../.."
W=$(pwd -W 2>/dev/null || pwd)
mkdir -p port/amiga/native/build
MSYS_NO_PATHCONV=1 docker run --rm -v "$W:/w" -w /w amigadev/crosstools:m68k-amigaos-gcc10 bash -c '
export PATH=/opt/m68k-amigaos/bin:$PATH
N=port/amiga/native
EXTRA=""
F="-std=gnu99 -noixemul -mcpu=68020 -mtune=68060 -m68020-60 -fno-peephole2 -DGPU_QUIET"
m68k-amigaos-gcc -Os $F -w -c -o /tmp/gpu_code.o port/src/gpu_code.c
m68k-amigaos-gcc -O2 $F -w -c -o /tmp/gpu_blobs.o port/src/gpu_blobs.c
m68k-amigaos-gcc -m68060 -c -o /tmp/blit68k.o port/src/blit68k.s
m68k-amigaos-gcc -m68060 -c -o /tmp/op68k.o port/src/op68k.s
# hot code first (GPU code, asm loops, blitter model, OP picture, maze in C): changes elsewhere do not move it
m68k-amigaos-gcc -O2 -DAVP_ASM_BLIT -DAVP_OP_ASM $F \
  -Wall -Wno-unused-function -Wno-pointer-sign -I$N/includes -o $N/build/AvPGame \
  /tmp/gpu_code.o /tmp/blit68k.o /tmp/op68k.o port/src/jag_gpu.c port/src/jag_hw.c port/src/maze_fast.c port/src/maze_walls.c \
  $N/jag_main.c $N/mmu_setup.c $N/bus_err.c $N/bus_fast.c $N/priv_trap.c $N/bus_err_asm.s \
  port/src/jag_gpuint.c port/src/avp_snd.c $N/snd_amiga.c port/src/avp_inflate.c port/src/gpu_blob_rt.c port/src/gpu_native.c port/src/jpeg_cache.c /tmp/gpu_blobs.o $EXTRA
m68k-amigaos-nm $N/build/AvPGame | grep -c ___stkinit
ls -l $N/build/AvPGame
'

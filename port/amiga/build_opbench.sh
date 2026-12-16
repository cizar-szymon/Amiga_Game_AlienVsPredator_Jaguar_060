#!/bin/sh
# opbench (Object Processor picture timing on the Amiga, port/test/op_test.c): sh port/amiga/build_opbench.sh [NAME] -> build/amiga/NAME
# same compiler and flags as the game (port/amiga/native/build.sh)
set -e
cd "$(dirname "$0")/../.."
N=${1:-opbench}
mkdir -p build/amiga
MSYS_NO_PATHCONV=1 docker run --rm -v "C:/Workprojects/AmigaGAMES/AlienVsPredator_Jaguar:/w" -w /w amigadev/crosstools:m68k-amigaos-gcc10 bash -c "
export PATH=/opt/m68k-amigaos/bin:\$PATH
F='-std=gnu99 -noixemul -mcpu=68020 -mtune=68060 -m68020-60 -fno-peephole2 -DGPU_QUIET -w'
m68k-amigaos-gcc -Os \$F -c -o /tmp/gpu_code.o port/src/gpu_code.c
m68k-amigaos-gcc -m68060 -c -o /tmp/blit68k.o port/src/blit68k.s
for s in port/src/op68k.s; do [ -f \$s ] && m68k-amigaos-gcc -m68060 -c -o /tmp/op68k.o \$s; done
m68k-amigaos-gcc -O2 -DAVP_ASM_BLIT -DAVP_OP_ASM \$F -Iport/amiga/native/includes -o build/amiga/$N port/test/op_test.c port/src/jag_hw.c port/src/jag_gpu.c port/src/maze_fast.c port/src/maze_walls.c port/src/jag_gpuint.c /tmp/gpu_code.o /tmp/blit68k.o \$(ls /tmp/op68k.o 2>/dev/null)
ls -l build/amiga/$N"

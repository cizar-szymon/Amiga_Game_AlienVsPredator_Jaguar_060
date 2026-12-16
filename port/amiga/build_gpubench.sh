#!/bin/sh
# gpubench (maze renderer timing on the Amiga): sh port/amiga/build_gpubench.sh [NAME] -> build/amiga/NAME (default gpubench)
# bebbo gcc 6.5 (image amixcom-build), gpu_code.c with -Os (fits the 060 instruction cache), the rest -O2
set -e
cd "$(dirname "$0")/../.."
N=${1:-gpubench}; DEFS=${DEFS--DAVP_ASM_BLIT}
mkdir -p build/amiga
MSYS_NO_PATHCONV=1 docker run --rm -v "C:/Workprojects/AmigaGAMES/AlienVsPredator_Jaguar:/src" -w /src amixcom-build sh -c "
PATH=/opt/amiga/bin:\$PATH; F='-std=gnu99 -m68060 -fno-peephole2 -noixemul -w'
m68k-amigaos-gcc \$F -O2 -Iport/amiga/native/includes -c -o /tmp/b.o port/amiga/gpubench.c &&
m68k-amigaos-gcc \$F -O2 $DEFS -c -o /tmp/j.o port/src/jag_gpu.c && m68k-amigaos-gcc \$F -O2 $DEFS -c -o /tmp/n.o port/src/maze_fast.c && m68k-amigaos-gcc \$F -O2 $DEFS -c -o /tmp/w.o port/src/maze_walls.c && m68k-amigaos-gcc -m68060 -c -o /tmp/s.o port/src/blit68k.s &&
m68k-amigaos-gcc \$F -Os -c -o /tmp/g.o port/src/gpu_code.c && m68k-amigaos-gcc \$F -O2 -DGPU_QUIET -c -o /tmp/i.o port/src/jag_gpuint.c &&
for s in port/amiga/*.s; do [ -f \"\$s\" ] && m68k-amigaos-as -m68060 -o /tmp/\$(basename \$s .s).o \$s; done;
m68k-amigaos-gcc \$F -o build/amiga/$N /tmp/b.o /tmp/j.o /tmp/g.o /tmp/i.o /tmp/s.o /tmp/n.o /tmp/w.o \$(ls /tmp/*.o | grep -v '/[bjgisnw].o\$' || true) && ls -l build/amiga/$N"

#!/bin/sh
# Makes port/src/gpu_blobs.c (the GPU programs of the title screens and of the JPEG unpacker, translated to C) from
# YOUR cartridge ROM: they are not in this repository.  Needs MSYS2 UCRT64 (gcc) and Python 3.
#   sh tools/make_gpu_blobs.sh "path/to/Alien vs Predator (World).j64"
# 1. jagpc (the PC test build) is built with an empty table of programs, 2. it runs the game and writes the GPU memory
# at each GPU start, 3. tools/gpu_blob_pick.py finds the six programs in these dumps (tools/gpu_blob_entries.txt),
# 4. tools/gpu2c_blob.py translates them, 5. jagpc is built again with them.
set -e
cd "$(dirname "$0")/.."
ROM=${1:?ROM file}
export PATH=/c/msys64/ucrt64/bin:$PATH
T=build/gpublob
mkdir -p $T
[ "$(wc -c < "$ROM")" = 4194304 ] || { echo "$ROM: not 4194304 bytes" >&2; exit 1; }
python -c "import hashlib,sys; h=hashlib.sha256(open(sys.argv[1],'rb').read()).hexdigest(); sys.exit(0 if h=='b31ca5c2415881ce50d0c076d327297547214a6240f0058b0f225a74f7ce440b' else 1)" "$ROM" \
	|| { echo "$ROM: not the ROM of Alien vs Predator (World) (SHA-256)" >&2; exit 1; }
printf '/* empty table: made by tools/make_gpu_blobs.sh */\n#include "jag_gpu.h"\n#include "gpu_blob.h"\nconst GpuBlob gpu_blobs[] = { { 0, 0, 0, 0, 0 } };\n' > port/src/gpu_blobs.c
sh port/pc/build.sh > $T/build.txt 2>&1 || { cat $T/build.txt; exit 1; }
rm -rf $T/all; mkdir -p $T/all
# the intro, the title, the menus, the choice of the marine and the first level (A pressed now and then)
S="450:+a,455:-a,650:+a,655:-a,860:+left,866:-left,1000:+a,1005:-a,1200:+a,1205:-a,1400:+a,1405:-a,1600:+a,1605:-a,1800:+a,1805:-a"
JAGPC_DUMPALL=$T/all ./build/port/jagpc.exe -rom "$ROM" -frames 2000 -script "$S" > /dev/null 2> $T/run.txt
A=$(python tools/gpu_blob_pick.py $T/all)
python tools/gpu2c_blob.py port/src/gpu_blobs.c $A > $T/gen.txt
rm -rf $T/all
sh port/pc/build.sh > $T/build.txt 2>&1 || { cat $T/build.txt; exit 1; }
echo "port/src/gpu_blobs.c made from $ROM"

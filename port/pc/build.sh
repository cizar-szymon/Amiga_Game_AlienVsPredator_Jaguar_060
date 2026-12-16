#!/bin/sh
# jagpc build without make (MSYS make loses TMP on this PC): sh port/pc/build.sh  -> build/port/jagpc.exe
set -e
cd "$(dirname "$0")"
export PATH=/c/msys64/ucrt64/bin:$PATH
M=third_party/Musashi; G=build/musashi_gen
mkdir -p $G build ../../build/port
if [ ! -f $G/m68kops.c ] || [ $M/m68kconf.h -nt $G/m68kops.c ]; then
	gcc -O2 -o $G/m68kmake.exe $M/m68kmake.c
	cp $M/m68k_in.c $M/m68kconf.h $G/
	(cd $G && ./m68kmake.exe)
	gcc -O2 -w -I$M -I$M/softfloat -c -o $G/softfloat.o $M/softfloat/softfloat.c
	for f in m68kops m68kcpu m68kdasm; do
		src=$M/$f.c; [ $f = m68kops ] && src=$G/m68kops.c
		gcc -O2 -std=gnu99 -w -I$M -I$G -c -o $G/$f.o $src
	done
fi
gcc -O2 -std=gnu99 -Wall -Wno-unused-parameter -Wno-unused-function -I$M -I$G -o ../../build/port/jagpc.exe \
	jagpc.c ../src/jag_hw.c ../src/jag_gpu.c ../src/jag_gpuint.c ../src/gpu_code.c ../src/maze_fast.c ../src/maze_walls.c ../src/avp_inflate.c ../src/gpu_blob_rt.c ../src/gpu_blobs.c ../src/gpu_native.c ../src/jpeg_cache.c $G/m68kops.o $G/m68kcpu.o $G/m68kdasm.o $G/softfloat.o
echo built ../../build/port/jagpc.exe

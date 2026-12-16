#!/bin/sh
# Reference render: run the game's own GPU maze code (InitMaze + DrawScreen) on a BigPEmu RAM dump.
# usage: sh tools/jagemu/render_dump.sh RAMDUMP OUT.bin [extra gpusim options]
# The frame is drawn at the address in GPUBUF+$3C (gpu_build_scrn). Needs private/rom/*.j64 and tools/jagemu/gpusim.exe.
R=$1; O=$2; shift 2
G5=$(python -c "import sys;d=open(sys.argv[1],'rb').read();print(hex(int.from_bytes(d[0x7F94:0x7F98],'big')))" "$R")
G6=$(python -c "import sys;d=open(sys.argv[1],'rb').read();print(hex(int.from_bytes(d[0x7F98:0x7F9C],'big')))" "$R")
MW=$(python -c "import sys;d=open(sys.argv[1],'rb').read();print(hex(int.from_bytes(d[0x2F1C0:0x2F1C4],'big')))" "$R")
MH=$(python -c "import sys;d=open(sys.argv[1],'rb').read();print(hex(int.from_bytes(d[0x2F1C4:0x2F1C8],'big')))" "$R")
BASE=$(python -c "import sys;d=open(sys.argv[1],'rb').read();print(hex(int.from_bytes(d[0x7F60:0x7F64],'big')))" "$R")
"$(dirname "$0")/gpusim.exe" "$R" "$O" -rom "private/rom/Alien vs Predator (World).j64" -base $BASE 0x220 \
  -poke 0x7F94 $MW -poke 0x7F98 $MH -init 0xF031A2 -poke 0x7F94 $G5 -poke 0x7F98 $G6 "$@" -run 0xF03000

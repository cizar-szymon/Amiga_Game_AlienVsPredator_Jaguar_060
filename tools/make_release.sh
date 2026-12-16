#!/bin/sh
# Release of the Alien vs Predator (Jaguar) port for Amigas with a Warp card (68060).
# Number: AVP_VERSION in port/version.h (= $VER of the launcher and of the game program).
#   releases/amiga/AvPJaguar.info            drawer icon (WARP logo)
#   releases/amiga/AvPJaguar/                the drawer, without the ROM:
#       AvPJaguar, AvPJaguar.info                settings window (port/amiga/launcher) + icon
#       AvPGame                                  the game
#       jerry_wave.bin                           the wave tables of the Jaguar's Jerry chip (data/, user 17.12.2026)
#       WarpReport                               the bug report window (F10 / Help in the game)
#       doc/, doc.info                           PL/EN descriptions, release history PL/EN/DE, Install.txt, CD32 pad pictures
#       rom/ReadMe.txt                           what to put there
#   releases/amiga/AvPJaguar-<v>.zip         the same drawer as a ZIP (UnZip on the Amiga keeps the E bit of the programs)
#   sh tools/make_release.sh      (after: sh port/amiga/native/build.sh, sh port/amiga/launcher/build.sh,
#                                  python tools/make_pad_picture.py, python tools/make_icon.py ...)
set -e
cd "$(dirname "$0")/.."
V=$(sed -n 's/^#define AVP_VERSION "\(.*\)"/\1/p' port/version.h)
[ -n "$V" ] || { echo "AVP_VERSION not found in port/version.h" >&2; exit 1; }
G=AvPJaguar
R=releases/amiga
D=docs/release/amiga
L=port/amiga/launcher/build/$G
N=port/amiga/native/build
VARIANT=public
WAVE=data/jerry_wave.bin

has() { python -c "import sys; sys.exit(0 if sys.argv[2].encode('latin-1') in open(sys.argv[1], 'rb').read() else 1)" "$@"; }
has "$L" "\$VER: $G $V (" || { echo "$L is not $V: sh port/amiga/launcher/build.sh first" >&2; exit 1; }
has $N/AvPGame "\$VER: AvPGame $V (" || { echo "$N/AvPGame is not $V: sh port/amiga/native/build.sh first" >&2; exit 1; }
[ -f build/amiga/$G.info ] || { echo "build/amiga/$G.info missing (tools/make_icon.py)" >&2; exit 1; }
for l in pl en; do [ -f build/pad/AvP_pad_$l.iff ] || { echo "build/pad/AvP_pad_$l.iff missing: python tools/make_pad_picture.py" >&2; exit 1; }; done
[ "$(python -c "import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],'rb').read()).hexdigest())" "$WAVE")" = d56d8affb5d54c5696e5e660aedf6761a498c6d3d7019d3219950bdba4329a0e ] || { echo "$WAVE: not the Jerry wave tables" >&2; exit 1; }

rm -rf "$R/$G"
mkdir -p "$R/$G/doc" "$R/$G/rom"
cp "$L" "$R/$G/$G"
cp build/amiga/$G.info "$R/$G/$G.info"
cp $N/AvPGame "$WAVE" "$R/$G/"
# F10 / Help: the common bug report program of the Warp ports (no icon)
WR=../MegaDrive_common/WarpReport/build/WarpReport
[ -f "$WR" ] || WR=tools/release/WarpReport
[ -f "$WR" ] || { echo "WarpReport missing" >&2; exit 1; }
cp "$WR" "$R/$G/WarpReport"
for f in Install.txt $G.txt ${G}_en.txt AvPJaguar_release.txt AvPJaguar_release_en.txt AvPJaguar_release_de.txt; do
	python tools/ascii_text.py "$D/$f" "$R/$G/doc/$f" $VARIANT
done
cp build/pad/AvP_pad_pl.iff build/pad/AvP_pad_en.iff "$R/$G/doc/"
python tools/ascii_text.py "$D/rom_ReadMe.txt" "$R/$G/rom/ReadMe.txt" $VARIANT
cp tools/release/icon/warp-drawer.info "$R/$G.info"
python -W ignore::DeprecationWarning tools/make_doc_icon.py "$R/$G/doc.info" --frame tools/release/icon/drawer.png --crop 0 0 46 40 --transparent --drawer --window 430 300 --pos 230 12 >/dev/null
# texts and pictures with icons (MultiView); a name with .info at most 30 characters (FFS)
for t in Install.txt:doc_i:72:10 $G.txt:doc_pl:72:80 ${G}_en.txt:doc_en:282:80 AvPJaguar_release.txt:doc_pl:72:150 AvPJaguar_release_en.txt:doc_en:282:150 AvPJaguar_release_de.txt:doc_i:177:150 AvP_pad_pl.iff:doc_pl:72:220 AvP_pad_en.iff:doc_en:282:220; do
	IFS=: read -r f pic x y <<EOT
$t
EOT
	[ $(printf '%s.info' "$f" | wc -c) -le 30 ] || { echo "$f.info: name longer than 30 characters" >&2; exit 1; }
	python -W ignore::DeprecationWarning tools/make_doc_icon.py "$R/$G/doc/$f.info" --frame "tools/release/icon/$pic.png" --crop 0 0 36 44 --transparent --project SYS:Utilities/MultiView --pos "$x" "$y" >/dev/null
done
# nothing of the ROM or the unpacked pictures in the drawer of the release
for f in "$R/$G"/* "$R/$G"/*/*; do case "$f" in *.j64|*.jpc|*.eeprom|*.prefs) echo "$f must not be in $R" >&2; exit 1;; esac; done
mkdir -p private/old
for f in "$R"/$G-*.zip; do [ -e "$f" ] && [ "$f" != "$R/$G-$V.zip" ] && mv "$f" private/old/; done
python tools/make_zip.py "$R/$G-$V.zip" "$R" $G
ls -l "$R/$G-$V.zip" "$R/$G.info"

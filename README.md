# Alien vs Predator (Atari Jaguar) for the Amiga with a Warp card

**Alien vs Predator** (Rebellion / Atari, 1994) from the Atari Jaguar on the Amiga. This port runs the
**original 68000 code of the cartridge natively on the 68060** of a Warp card: the game code is not
emulated, only the Jaguar's chips (the GPU that draws the maze, the blitter, the Object Processor
that composes the picture, the DSP sound) are replaced by Amiga code.

**This is a special port for the Amiga 1200 / 3000 / 4000 with a Warp accelerator card with a
68060: Warp 1260, Warp 1260 Extreme or Warp 7060.** It was ported and tested on an A1200 with a
Warp 1260 Extreme (68060 100 MHz) and on an A4000 with a Warp 7060. The game runs on a full RTG
screen in 16 bits, with the Jaguar's own colours.

This is a test (beta) version.

- the whole game: the marine, the Alien and the Predator, all levels, the map, the terminals
- speed: the original (12.5 pictures per second, as the Jaguar), faster, or no limit (about 17
  pictures per second); the game moves per picture, so a higher speed makes the whole game faster
- the Jaguar's sound and music through Paula or AHI
- a new HUD (energy, motion tracker and weapon in the corners), the key H switches to the original
- a settings window: speed, sound, the device in the joystick port, a key and a pad button for every
  action, a picture of the CD32 pad
- keys: cursor keys, Z fire, X doors and lifts, C second attack, Space next weapon, `,` / `.` step
  aside, P pause, M map, Esc back to the menu; CD32 pad: red fire, blue doors, green second attack,
  yellow next weapon, L / R step aside, Play pause (Play + direction: map, medikit, Predator vision,
  Option). Playing with the keyboard needs a **USB keyboard** (on the Warp card); with the Amiga
  keyboard the controls work badly
- unpacked pictures (the screens and the walls of the levels, JPEG in the cartridge) are kept in a
  file next to the game, so loading a screen or a level again is short
- **bug reports from the game**: F10 or Help saves a picture and the state of the game and opens the
  WarpReport window (e-mail, description) to send them to the game server

## Play it

The release is in [`releases/amiga`](releases/amiga): `AvPJaguar-<version>.zip`, also unpacked next
to it. On the Amiga: `UnZip AvPJaguar-<version>.zip -d Work:Games`, then copy the two files below into
the `AvPJaguar` drawer and double-click **AvPJaguar**. Read
[`AvPJaguar_en.txt`](releases/amiga/AvPJaguar/doc/AvPJaguar_en.txt) (Polish:
[`AvPJaguar.txt`](releases/amiga/AvPJaguar/doc/AvPJaguar.txt)),
[`Install.txt`](releases/amiga/AvPJaguar/doc/Install.txt) and the release history
[`AvP_release_en.txt`](releases/amiga/AvPJaguar/doc/AvP_release_en.txt).

**Requirements:** an Amiga with a 68060 (Warp card), AmigaOS 3.2, RTG (Picasso96) with a 16-bit mode
of about 320×240, `mmu.library` 46 or newer (MMULib by Thomas Richter), about 16 MB of Fast RAM and
6 MB on the disk; a USB keyboard or a CD32 pad / joystick. Bug reports need a TCP/IP stack.

**The game data is not included.** Copy into the `AvPJaguar` drawer:

| File | What it is | Size | SHA-256 |
|---|---|---|---|
| `rom/AvP.j64` | your dump of the cartridge **Alien vs Predator (World)** (a `.j64` file, renamed) | 4 194 304 bytes | `b31ca5c2415881ce50d0c076d327297547214a6240f0058b0f225a74f7ce440b` |
| `jerry_wave.bin` | the wave tables of the Jaguar's Jerry chip (`$F1D000`–`$F1DFFF`), in the console, not in the cartridge | 4 096 bytes | `d56d8affb5d54c5696e5e660aedf6761a498c6d3d7019d3219950bdba4329a0e` |

`jerry_wave.bin` is made with the BigPEmu emulator: copy
[`tools/bigpemu/avp_jerrydump.c`](tools/bigpemu/avp_jerrydump.c) to BigPEmu's `Scripts`, enable
scripts, start the game; after 300 frames the script writes `avp_jerry.bin` into BigPEmu's user
folder (`%APPDATA%\BigPEmu`). Then `python tools/jerry_wave.py avp_jerry.bin jerry_wave.bin` cuts the
tables out and checks them. Without this file the game runs, but the motion tracker's beep, the
alarm and part of the music are silent.

## How it works

The 68000 code of the cartridge runs on the 68060 under `mmu.library`: the Jaguar's address space
(RAM at `$000000`, the cartridge at `$800000`) is mapped into the game's own MMU context, accesses to
the Jaguar's chips fault and are handled by a fast bus error handler, the VBlank interrupt comes as a
task exception and the game's wait for the next frame is a real wait. The maze renderer (the GPU
programs) is rewritten in C; the other GPU programs (JPEG unpacker, title screens) are translated
from the cartridge to C at build time; the Object Processor composes the picture line by line
straight into the RTG screen; the DSP sound driver is replaced by a mixer for Paula or AHI.

## Building

- `port/src/gpu_blobs.c` is made from **your ROM** (the GPU programs of the cartridge, translated to
  C); it is not in this repository: `sh tools/make_gpu_blobs.sh "path/to/Alien vs Predator (World).j64"`
  (MSYS2 UCRT64 with gcc, Python 3; it also builds the PC test version `build/port/jagpc.exe`).
- Amiga: bebbo's gcc in Docker (`amigadev/crosstools:m68k-amigaos-gcc10`):
  `sh port/amiga/native/build.sh` (game), `sh port/amiga/launcher/build.sh` (settings window).
- Release: `sh tools/make_release.sh` (needs the icon `build/amiga/AvPJaguar.info`,
  `tools/make_icon.py`, and the pad pictures, `python tools/make_pad_picture.py`).

## Licence

The port code is under the GNU GPL 2 (`COPYING`). Alien vs Predator (C) 1994 Atari Corporation,
developed by Rebellion; Alien, Predator and Alien vs Predator are trademarks of Twentieth Century Fox –
the game and its data are not included. Musashi (`port/pc/third_party/Musashi`, PC test version) has
its own licence (`port/pc/third_party/Musashi/readme.txt`).

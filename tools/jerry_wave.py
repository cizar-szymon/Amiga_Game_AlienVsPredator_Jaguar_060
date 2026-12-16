"""Cuts jerry_wave.bin (the wave tables of the Jaguar's Jerry chip, $F1D000-$F1DFFF, 4096 bytes) out of avp_jerry.bin,
which the BigPEmu script tools/bigpemu/avp_jerrydump.c writes, and checks it.
usage: python tools/jerry_wave.py avp_jerry.bin jerry_wave.bin"""
import hashlib, sys

SHA = 'd56d8affb5d54c5696e5e660aedf6761a498c6d3d7019d3219950bdba4329a0e'
d = open(sys.argv[1], 'rb').read()
if len(d) != 0x3000:
    sys.exit('%s: %d bytes, want 12288 (avp_jerry.bin from tools/bigpemu/avp_jerrydump.c)' % (sys.argv[1], len(d)))
w = d[0x2000:0x3000]
if hashlib.sha256(w).hexdigest() != SHA:
    sys.exit('the wave tables differ from the known ones (SHA-256 %s)' % hashlib.sha256(w).hexdigest())
open(sys.argv[2], 'wb').write(w)
print('%s: 4096 bytes, SHA-256 %s' % (sys.argv[2], SHA))

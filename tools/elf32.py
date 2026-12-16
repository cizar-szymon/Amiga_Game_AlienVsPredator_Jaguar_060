"""Minimal reader for big-endian ELF32 relocatable objects (rmac -fe output)."""
import struct


class Elf:
    def __init__(self, path):
        d = self.d = open(path, 'rb').read()
        assert d[:4] == b'\x7fELF' and d[5] == 2, 'not big-endian ELF'
        (self.shoff,) = struct.unpack('>I', d[0x20:0x24])
        shentsize, shnum, shstrndx = struct.unpack('>HHH', d[0x2E:0x34])
        self.sh = []
        for i in range(shnum):
            o = self.shoff + i * shentsize
            name, typ, flags, addr, off, size, link, info, align, entsize = struct.unpack(
                '>10I', d[o:o + 40])
            self.sh.append(dict(name=name, type=typ, off=off, size=size, link=link, info=info,
                                entsize=entsize))
        strtab = self.sh[shstrndx]
        for s in self.sh:
            s['name'] = self._str(strtab, s['name'])
        self.by_name = {s['name']: i for i, s in enumerate(self.sh)}
        self.syms = []
        for i, s in enumerate(self.sh):
            if s['type'] == 2:                      # SYMTAB
                st = self.sh[s['link']]
                for o in range(s['off'], s['off'] + s['size'], 16):
                    nm, val, size, info, other, shndx = struct.unpack('>IIIBBH', d[o:o + 16])
                    self.syms.append(dict(name=self._str(st, nm), value=val, bind=info >> 4,
                                          type=info & 15, shndx=shndx))

    def _str(self, sec, off):
        b = self.d[sec['off'] + off:]
        return b[:b.index(b'\0')].decode('latin-1')

    def section(self, name):
        i = self.by_name.get(name)
        if i is None:
            return b'', 0
        s = self.sh[i]
        if s['type'] == 8:                          # NOBITS
            return b'', s['size']
        return self.d[s['off']:s['off'] + s['size']], s['size']

    def relocs(self, name):
        """[(offset, type, symbol dict, addend)] for section `name`."""
        i = self.by_name.get(name)
        out = []
        for s in self.sh:
            if s['type'] in (4, 9) and s['info'] == i:      # RELA / REL
                es = 12 if s['type'] == 4 else 8
                for o in range(s['off'], s['off'] + s['size'], es):
                    if es == 12:
                        off, inf, add = struct.unpack('>IIi', self.d[o:o + 12])
                    else:
                        off, inf = struct.unpack('>II', self.d[o:o + 8]); add = None
                    out.append((off, inf & 255, self.syms[inf >> 8], add))
        return out

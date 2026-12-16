"""List identifiers used in Rebellion's 68k/GPU sources that no file of the package defines.

For each: is it in RDB.SYM (equ value / code-data address of a module without source) or unknown
(constant or macro from a missing include: must be reconstructed by hand).

usage: python tools/find_missing_defs.py > private/build/missing_defs.txt
"""
import os, re, sys, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dri_sym

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'source', 'rebellion', 'Atari Jaguar Alien vs. Predator Source')
SKIP = ('SAFE', 'OLD', 'TEST', 'LEV_MAKE')
USED = ['MAIN/MAIN.S', 'MAIN/STARTSEG.S', 'MAIN/ENDSEGS.S', 'MAZE/MAZE.S', 'MAZE/MAZESCRN.S',
        'MAZE/GOVERS.S', 'MAZE/LEVELS.S', 'MAZE/PLAYER.S', 'CONTROL/SPCTRL.S', 'CONTROL/SP.S',
        'MAZE/DOORS.S', 'MAZE/COLLIDE.S', 'MAZE/HUD.S', 'MAZE/HUD_MSG.S', 'MAZE/COMPUTER.S',
        'AMP/AMP.S', 'AMP/FONT.S', 'MAZE/AVPCART.S', 'MAZE/EEPRIM.S',
        'MAZE/MAZE0.GAS', 'MAZE/MAZE1.GAS', 'MAZE/MAZE2.GAS', 'MAZE/MAZE3.GAS',
        'MAZE/MAZE4.GAS', 'MAZE/MAZE5.GAS']

M68K = set('''move movea moveq movem movep add adda addi addq addx sub suba subi subq subx and andi or ori
eor eori not neg negx clr tst cmp cmpa cmpi cmpm ext swap exg lea pea link unlk jmp jsr rts rte rtr
bra bsr bcc bcs beq bne bge bgt bhi ble bls blt bmi bpl bvc bvs bhs blo dbra dbf dbcc dbcs dbeq dbne
dbge dbgt dbhi dble dbls dblt dbmi dbpl dbvc dbvs scc scs seq sne sge sgt shi sle sls slt smi spl svc
svs st sf lsl lsr asl asr rol ror roxl roxr btst bset bclr bchg mulu muls divu divs chk trap trapv stop
reset nop illegal tas abcd sbcd nbcd d0 d1 d2 d3 d4 d5 d6 d7 a0 a1 a2 a3 a4 a5 a6 a7 sp pc sr ccr usp
b w l s equ set dc ds dcb even include extern globl macro endm if else endif rept endr text data bss
phrase long qphrase dphrase end print iif abs org regequ equr incbin assert fail list nlist nolist
gpu dsp 68000 xdef xref ccdef ccundef regundef equrundef cargs offset init cnop opt rem endc'''.split())
# JRISC mnemonics and conditions
M68K |= set('''add addc addq addqt sub subc subq subqt neg and or xor not btst bset bclr mult imult imultn
resmac imacn div abs sh shlq shrq sha sharq ror rorq cmp cmpq sat8 sat16 move moveq moveta movefa movei
loadb loadw load loadp storeb storew store storep movepc jump jr mmult mtoi normi nop sat24 unpack pack
addqmod subqmod sat16s sat32s mirror r0 r1 r2 r3 r4 r5 r6 r7 r8 r9 r10 r11 r12 r13 r14 r15 r16 r17 r18
r19 r20 r21 r22 r23 r24 r25 r26 r27 r28 r29 r30 r31 t f ne eq cc cs mi pl hi nz z nc c nn n'''.split())

defs = set()
lab = re.compile(r'^([A-Za-z_][\w]*)(?:::?|\s+(?:equ|set|equr|regequ|ccdef)\b|\s*==?)', re.M | re.I)
mac = re.compile(r'^\s*\.?macro\s+([A-Za-z_]\w*)', re.M | re.I)
texts = {}
for dp, dn, fn in os.walk(SRC):
    if any(s in dp.upper().split(os.sep) for s in SKIP):
        continue
    for f in fn:
        if f.upper().endswith(('.S', '.GAS', '.INC', '.DEF')):
            p = os.path.join(dp, f)
            t = open(p, 'rb').read().decode('latin-1')
            texts[os.path.relpath(p, SRC).replace('\\', '/').upper()] = t
            defs |= {m.group(1).lower() for m in lab.finditer(t)}
            defs |= {m.group(1).lower() for m in mac.finditer(t)}

sym = {}
for v, t, n in dri_sym.load(os.path.join(SRC, 'MAIN', 'RDB.SYM')):
    sym.setdefault(n[:8].lower(), (v, dri_sym.kind(t), n))

ident = re.compile(r"(?<![\w.$%'\\@])([A-Za-z_]\w*)")
uses = collections.defaultdict(set)
for f in USED:
    t = texts.get(f.upper())
    if t is None:
        continue
    for line in t.splitlines():
        line = line.split(';')[0]
        line = re.sub(r"'[^']*'|\"[^\"]*\"", '', line)
        line = re.sub(r'^[A-Za-z_.][\w.]*::?', '', line)      # label
        for m in ident.finditer(line):
            w = m.group(1)
            if w.lower() in M68K or w.lower() in defs:
                continue
            uses[w].add(f.split('/')[-1])

known, unknown = [], []
for w in sorted(uses, key=str.lower):
    s = sym.get(w[:8].lower())
    (known if s else unknown).append((w, s))
print(f'# {len(known)} in RDB.SYM, {len(unknown)} unknown (constants/macros of missing includes)')
print('\n## unknown')
for w, _ in unknown:
    print(f'{w:24} {" ".join(sorted(uses[w]))}')
print('\n## in RDB.SYM')
for w, (v, k, n) in known:
    print(f'{w:24} {v:08X} {k:12} {" ".join(sorted(uses[w]))}')

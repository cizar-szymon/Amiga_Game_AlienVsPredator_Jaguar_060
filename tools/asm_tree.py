"""Assemble Rebellion's AvP modules with rmac, using reconstructed include files.

Build tree: private/build/tree/ = copy of Rebellion's source + recon/ (our reconstructed
includes for the directories missing from the source package: jaguar/, avpsound/, files/,
messages/, objects/, mjp/ ...). Objects go to private/build/obj/ (ELF, rmac -fe).

usage: python tools/asm_tree.py [MODULE ...]     (default: every module with source in ALN.RSP)
       prints per module: OK / number of errors and the first errors
"""
import os, shutil, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dri_sym, elf32

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'source', 'rebellion', 'Atari Jaguar Alien vs. Predator Source')
RECON = os.path.join(ROOT, 'recon')
TREE = os.path.join(ROOT, 'private', 'build', 'tree')
OBJ = os.path.join(ROOT, 'private', 'build', 'obj')
RMAC = r'C:\amiga-dev\rmac\bin\rmac.exe'

# 68k modules with source, in link order (ALN.RSP); path relative to the tree
MODULES = [
    'MAIN/STARTSEG.S', 'MAIN/MAIN.S',
    'MAZE/MAZE.S', 'MAZE/MAZESCRN.S', 'MAZE/GOVERS.S', 'MAZE/LEVELS.S', 'MAZE/PLAYER.S',
    'CONTROL/SPCTRL.S', 'CONTROL/SP.S', 'MAZE/DOORS.S', 'MAZE/COLLIDE.S', 'MAZE/HUD.S',
    'MAZE/HUD_MSG.S', 'MAZE/COMPUTER.S', 'AMP/AMP.S', 'AMP/FONT.S',
    'MAZE/AVPCART.S', 'MAZE/EEPRIM.S', 'MAIN/ENDSEGS.S',
]
GPU = ['MAZE/MAZE0.GAS', 'MAZE/MAZE1.GAS', 'MAZE/MAZE2.GAS', 'MAZE/MAZE3.GAS',
       'MAZE/MAZE4.GAS', 'MAZE/MAZE5.GAS']


CHECK_S = b'''
.macro\t\tcheck_left_s
\t\tmove.b\t(a5,d7.w),d0
\t\tmove.b\td0,d1
\t\tand.b\t#BWB_SOLID|BWB_2SIDES,d0
\t\tbne.s\t.hit_wall
\t\ttst.b\td7
\t\tbmi.s\t.nohit\\~
\t\tbtst\t#WB_LEFTONLY,d1
\t\tbne.s\t.hit_wall
.nohit\\~:
.endm
.macro\t\tcheck_right_s
\t\tmove.b\t(a5,d7.w),d0
\t\tmove.b\td0,d1
\t\tand.b\t#BWB_SOLID|BWB_2SIDES,d0
\t\tbne.s\t.hit_wall
\t\ttst.b\td7
\t\tbpl.s\t.nohit\\~
\t\tbtst\t#WB_LEFTONLY,d1
\t\tbne.s\t.hit_wall
.nohit\\~:
.endm
'''

SOURCE_FIXES = [
    # 'TC' is the 68040/060 MMU register for rmac; Madmac took it as a label (debug label,
    # RDB.SYM has TC = $12664, no module refers to it)
    ('MAZE/HUD.S', b'\nTC::', b'\nTC_hud::', 1),
    # rmac 2.7.3 crashes (segfault) on \! (size of the macro call) when the macro is called
    # with a size (check_left.s; a size given as an argument loses its dot): the two calls
    # with .s use copies of the macros with bne.s
    ('MAZE/COLLIDE.S', b'check_left.s', b'check_left_s', 1),
    ('MAZE/COLLIDE.S', b'check_right.s', b'check_right_s', 1),
    ('MAZE/COLLIDE.S', b'\nSafePos:', CHECK_S + b'\nSafePos:', 1),
]


def make_tree():
    if os.path.isdir(TREE):
        shutil.rmtree(TREE)
    shutil.copytree(SRC, TREE)
    if os.path.isdir(RECON):
        for dp, dn, fn in os.walk(RECON):
            rel = os.path.relpath(dp, RECON)
            os.makedirs(os.path.join(TREE, rel), exist_ok=True)
            for f in fn:
                shutil.copy2(os.path.join(dp, f), os.path.join(TREE, rel, f))
    os.makedirs(OBJ, exist_ok=True)
    # binary pieces Rebellion's sources .incbin but the package lacks: cut from their own build
    # changes to Rebellion's text that rmac needs (same code, documented one by one)
    for f, old, new, n in SOURCE_FIXES:
        p = os.path.join(TREE, f)
        t = open(p, 'rb').read()
        assert t.count(old) == n, (f, old, t.count(old))
        open(p, 'wb').write(t.replace(old, new))
    rdb = open(os.path.join(SRC, 'MAIN', 'RDB.TXT'), 'rb').read()
    os.makedirs(os.path.join(TREE, 'files'), exist_ok=True)
    open(os.path.join(TREE, 'files', 'dehuff.abs'), 'wb').write(rdb[0x8010 - 0x8000:0x8580 - 0x8000])


_equ = None


def rdb_equates():
    """8-char name -> value for global equates (no section) in RDB.SYM"""
    global _equ
    if _equ is None:
        _equ = {}
        for v, t, n in dri_sym.load(os.path.join(SRC, 'MAIN', 'RDB.SYM')):
            if t & 0x4000 and not t & 0x0700:
                _equ.setdefault(n[:8], v)
    return _equ


def assemble(mod, gpu=False, show=8):
    """Assemble; equates exported by other modules (Madmac/aln resolved them at link time,
    rmac -fe would emit wrong-size relocations) are passed as -dNAME=value from RDB.SYM."""
    ok, lines = _assemble(mod, gpu, [])
    out = _out(mod, gpu)
    if os.path.exists(out):
        eq = rdb_equates()
        defs = sorted({sy['name'] for sy in elf32.Elf(out).syms
                       if sy['shndx'] == 0 and sy['name'] and sy['name'][:8] in eq})
        if defs:
            ok, lines = _assemble(mod, gpu, [f'-d{n}={eq[n[:8]]}' for n in defs])
            lines.insert(0, 'equates from RDB.SYM: ' + ' '.join(defs))
    _report(mod, ok, lines, show)
    return ok, lines


def _out(mod, gpu):
    return os.path.join(OBJ, os.path.splitext(os.path.basename(mod))[0].lower()
                        + ('.gpu.o' if gpu else '.o'))


def _report(mod, ok, lines, show):
    errs = [l for l in lines if 'rror' in l]
    print(f'{mod:22} {"OK" if ok else "FAIL"} {len(errs)} errors')
    for l in lines[:show]:
        print('    ', l)


def _assemble(mod, gpu, extra):
    d, f = os.path.split(mod)
    out = os.path.join(OBJ, os.path.splitext(f)[0].lower() + ('.gpu.o' if gpu else '.o'))
    if os.path.exists(out):
        os.remove(out)
    # +o0 +o1 +o2 = Madmac's own optimisations (abs.l < $8000 -> abs.w, move.l #x,dn -> moveq,
    # word branches -> short);
    # checked: AVPCART/EEPRIM byte-identical with RDB.TXT
    cmd = [RMAC, '-fe', '-u', '+o0', '+o1', '+o2'] + extra + ['-o', out]
    if gpu:
        cmd += ['-mtom']
    cmd += [f]
    r = subprocess.run(cmd, cwd=os.path.join(TREE, d), capture_output=True, text=True,
                       encoding='latin-1')
    lines = [l for l in (r.stdout + r.stderr).splitlines()
             if 'rror' in l or 'arning' in l]
    errs = [l for l in lines if 'rror' in l]
    ok = r.returncode == 0 and os.path.exists(out)
    return ok, lines


if __name__ == '__main__':
    make_tree()
    mods = sys.argv[1:] or MODULES
    nok = 0
    for m in mods:
        ok, _ = assemble(m, gpu=m.upper().endswith('.GAS'))
        nok += ok
    print(f'{nok}/{len(mods)} assembled')

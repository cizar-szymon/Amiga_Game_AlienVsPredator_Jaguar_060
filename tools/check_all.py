"""Assemble every 68k module with source and compare it with Rebellion's build (RDB.TXT/.DTA).

Prints one line per module and the share of .text / .data covered by byte-identical modules.
usage: python tools/check_all.py [--cart]
"""
import io, os, contextlib, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import asm_tree
import cmp_module

# section bases the solver in cmp_module gets wrong (globals of the module are few or none)
BASES = {
    'mazescrn': {'.text': 0xC788},   # first global RestoreMazeList is $C794, +12 in the object
    'levels': {'.data': 0x23F50},    # first global data label win_pairs $23FAC
    'collide': {'.data': 0x24DD0},   # no global data label: end of DOORS .data
}

asm_tree.make_tree()
bad = 0
cover = {'.text': 0, '.data': 0}
for mod in asm_tree.MODULES:
    with contextlib.redirect_stdout(io.StringIO()):
        ok, _ = asm_tree.assemble(mod)
    name = os.path.splitext(os.path.basename(mod))[0].lower()
    if not ok:
        print(f'{mod:20} ASSEMBLY FAILED'); bad += 1; continue
    cmp_module.FORCE.clear()
    cmp_module.FORCE.update(BASES.get(name, {}))
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        nd = cmp_module.compare(asm_tree._out(mod, False), 0)
    e = cmp_module.elf32.Elf(asm_tree._out(mod, False))
    sizes = {s: e.section(s)[1] for s in ('.text', '.data')}
    if nd == 0:
        for s in cover:
            cover[s] += sizes[s]
    else:
        bad += 1
    print(f'{mod:20} {"identical" if nd == 0 else f"{nd} bytes differ"}  '
          f'.text {sizes[".text"]:6} .data {sizes[".data"]:6}')
print(f'.text with source, identical: {cover[".text"]} of 99072 B ({100 * cover[".text"] / 99072:.1f}%)')
print(f'.data with source, identical: {cover[".data"]} of 60248 B ({100 * cover[".data"] / 60248:.1f}%)')
sys.exit(1 if bad else 0)

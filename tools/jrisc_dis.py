"""Minimal JRISC (Jaguar GPU) disassembler: python tools/jrisc_dis.py FILE BASE START END"""
import sys, struct
N = ['add','addc','addq','addqt','sub','subc','subq','subqt','neg','and','or','xor','not','btst','bset','bclr',
     'mult','imult','imultn','resmac','imacn','div','abs','sh','shlq','shrq','sha','sharq','ror','rorq','cmp','cmpq',
     'sat8','sat16','move','moveq','moveta','movefa','movei','loadb','loadw','load','loadp','load14n','load15n','storeb',
     'storew','store','storep','store14n','store15n','move_pc','jump','jr','mmult','mtoi','normi','nop','load14r','load15r',
     'store14r','store15r','sat24','pack']
d = open(sys.argv[1], 'rb').read(); base = int(sys.argv[2], 16); a = int(sys.argv[3], 16); e = int(sys.argv[4], 16)
while a < e:
    w = struct.unpack('>H', d[a - base:a - base + 2])[0]; op, r1, r2 = w >> 10, (w >> 5) & 31, w & 31
    if op == 38:
        v = struct.unpack('>H', d[a-base+2:a-base+4])[0] | struct.unpack('>H', d[a-base+4:a-base+6])[0] << 16
        print(f'{a:06X} movei #${v:08X},r{r2}'); a += 6; continue
    if op == 53:
        print(f'{a:06X} jr cc{r2:02X},${a + 2 + 2 * ((r1 ^ 16) - 16):06X}')
    elif op in (39,40,41,42): print(f'{a:06X} {N[op]} (r{r1}),r{r2}')
    elif op in (45,46,47,48): print(f'{a:06X} {N[op]} r{r2},(r{r1})')
    elif op == 52: print(f'{a:06X} jump cc{r2:02X},(r{r1})')
    else: print(f'{a:06X} {N[op]} {r1},r{r2}' if op in (2,3,6,7,13,14,15,24,25,27,29,31,35) else f'{a:06X} {N[op]} r{r1},r{r2}')
    a += 2

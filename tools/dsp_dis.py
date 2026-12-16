"""JRISC disassembler, DSP ("Jerry") flavour: python tools/dsp_dis.py FILE FILEOFFSET ORG LENGTH
(as tools/jrisc_dis.py; DSP opcodes 32 subqmod, 33 sat16s, 42 sat32s, 48 mirror, 63 addqmod)"""
import sys, struct
N = ['add','addc','addq','addqt','sub','subc','subq','subqt','neg','and','or','xor','not','btst','bset','bclr',
     'mult','imult','imultn','resmac','imacn','div','abs','sh','shlq','shrq','sha','sharq','ror','rorq','cmp','cmpq',
     'subqmod','sat16s','move','moveq','moveta','movefa','movei','loadb','loadw','load','sat32s','load14n','load15n','storeb',
     'storew','store','mirror','store14n','store15n','move_pc','jump','jr','mmult','mtoi','normi','nop','load14r','load15r',
     'store14r','store15r','ill62','addqmod']
CC = {0:'', 1:'ne,', 2:'eq,', 4:'cc,', 8:'cs,', 0x14:'pl,', 0x18:'mi,', 5:'hi,', 0x0A:'?A,'}
d = open(sys.argv[1], 'rb').read(); off = int(sys.argv[2], 16); org = int(sys.argv[3], 16); ln = int(sys.argv[4], 16)
a = 0
while a < ln:
    w = struct.unpack('>H', d[off + a:off + a + 2])[0]; op, r1, r2 = w >> 10, (w >> 5) & 31, w & 31
    pc = org + a
    if op == 38:
        v = struct.unpack('>H', d[off+a+2:off+a+4])[0] | struct.unpack('>H', d[off+a+4:off+a+6])[0] << 16
        print(f'{pc:06X} movei #${v:08X},r{r2}'); a += 6; continue
    cc = CC.get(r2, f'cc{r2:02X},')
    if op == 53: print(f'{pc:06X} jr {cc}${pc + 2 + 2 * ((r1 ^ 16) - 16):06X}')
    elif op == 52: print(f'{pc:06X} jump {cc}(r{r1})')
    elif op in (39,40,41): print(f'{pc:06X} {N[op]} (r{r1}),r{r2}')
    elif op in (43,44): print(f'{pc:06X} load (r{14 + op - 43}+{(r1 or 32) * 4}),r{r2}')
    elif op in (49,50): print(f'{pc:06X} store r{r2},(r{14 + op - 49}+{(r1 or 32) * 4})')
    elif op in (58,59): print(f'{pc:06X} load (r{14 + op - 58}+r{r1}),r{r2}')
    elif op in (60,61): print(f'{pc:06X} store r{r2},(r{14 + op - 60}+r{r1})')
    elif op in (45,46,47): print(f'{pc:06X} {N[op]} r{r2},(r{r1})')
    elif op in (2,3,6,7,24,25,27,29,32,63): print(f'{pc:06X} {N[op]} #{r1 or 32},r{r2}')
    elif op in (13,14,15,31,35): print(f'{pc:06X} {N[op]} #{r1 if op != 31 else (r1 ^ 16) - 16},r{r2}')
    elif op in (42,48,12,8,22,33,57,19): print(f'{pc:06X} {N[op]} r{r2}')
    else: print(f'{pc:06X} {N[op]} r{r1},r{r2}')
    a += 2

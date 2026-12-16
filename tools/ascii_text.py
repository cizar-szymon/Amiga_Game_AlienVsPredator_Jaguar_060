"""ascii_text.py IN OUT [public|private]: a UTF-8 text as plain ASCII for the Amiga (Polish letters
without their marks, other accented letters plain) - MultiView shows it everywhere.
Lines between [private] and [/private] are only in the private package, lines between [public] and [/public] only in
the public one (default: private); the marker lines themselves are left out."""
import sys, unicodedata
MAP = str.maketrans({'ł': 'l', 'Ł': 'L', '–': '-', '—': '-', '„': '"', '”': '"', '’': "'"})
variant = sys.argv[3] if len(sys.argv) > 3 else 'private'
out, drop = [], False
for line in open(sys.argv[1], encoding='utf-8').read().split('\n'):
    t = line.strip()
    if t in ('[private]', '[public]'):
        drop = t[1:-1] != variant
        continue
    if t in ('[/private]', '[/public]'):
        drop = False
        continue
    if not drop:
        out.append(line)
s = '\n'.join(out).translate(MAP)
s = unicodedata.normalize('NFKD', s).encode('ascii', 'ignore').decode('ascii')
open(sys.argv[2], 'w', encoding='ascii', newline='\n').write(s)

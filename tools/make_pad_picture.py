"""CD32 pad picture for the launcher's "CD32 pad..." button (MultiView on the Workbench).

Writes build/pad/AvP_pad_<pl|en>.png and .iff (600x450, 256 colours, ILBM ByteRun1) from docs/pad/pad.html,
made with headless Chrome like the Crusader help pictures (ScummVM tools/make_help_images.py).
The page is laid out at 800x600 and drawn at SCALE (0.75, user 16.12.2026: smaller picture, the MultiView
window fits a 640x480 Workbench); Chrome draws it at that scale, so the text stays sharp.
    python tools/make_pad_picture.py
"""
import os, struct, subprocess, sys
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "build", "pad")
os.makedirs(OUT, exist_ok=True)
SCALE = 0.75
W, H = int(800 * SCALE), int(600 * SCALE)
CHROME = next(b for b in [r"C:\Program Files\Google\Chrome\Application\chrome.exe",
                          r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe",
                          r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"] if os.path.exists(b))

TXT = {
"pl": dict(LANG="pl", T_TITLE="PAD CD32", T_SUB="Domyślny układ – każdy przycisk można zmienić w programie startowym",
    T_L="krok w lewo", T_R="krok w prawo", T_DPAD="Krzyżak – ruch", T_DPAD2="↑ ↓ naprzód / wstecz, ← → obrót",
    T_PLAY="pauza", T_PLAY2="trzymany + kierunek:", T_PLAY3="↑ mapa · ↓ apteczka", T_PLAY4="← widzenie Predatora · → Option",
    T_YELLOW="Żółty – następna broń", T_YELLOW2="1 → 2 → 3 → 4",
    T_BLUE="Niebieski – drzwi", T_BLUE2="windy, szyby wentylacyjne",
    T_RED="Czerwony – strzał / atak", T_GREEN="Zielony – drugi atak", T_GREEN2="granaty marine, cel Predatora",
    T_PLAYBOX="PLAY", T_P0="krótko: pauza (drugi raz: dalej)", T_P1="mapa", T_P2="apteczka",
    T_P3="widzenie Predatora", T_P4="Option (w pauzie: jasność, głośność)",
    T_KBBOX="KLAWIATURA USB", K_ARROWS="strzałki", T_K0="ruch i obrót", T_K1="strzał · drzwi · drugi atak",
    T_K2="broń (też cyfry na klawiaturze numerycznej)", T_K3="pauza · mapa",
    T_K4="w grze: powrót do menu, w menu: wyjście",
    T_FOOT="Pad w porcie joysticka. Krótkie Play działa po puszczeniu, gdy nie wciśnięto kierunku."),
"en": dict(LANG="en", T_TITLE="CD32 PAD", T_SUB="Default layout – every button can be changed in the launcher",
    T_L="step left", T_R="step right", T_DPAD="D-pad – move", T_DPAD2="↑ ↓ forward / back, ← → turn",
    T_PLAY="pause", T_PLAY2="held + a direction:", T_PLAY3="↑ map · ↓ medikit", T_PLAY4="← predator vision · → Option",
    T_YELLOW="Yellow – next weapon", T_YELLOW2="1 → 2 → 3 → 4",
    T_BLUE="Blue – doors", T_BLUE2="lifts, air ducts",
    T_RED="Red – fire / attack", T_GREEN="Green – second attack", T_GREEN2="marine grenades, predator target",
    T_PLAYBOX="PLAY", T_P0="short: pause (again: go on)", T_P1="map", T_P2="medikit",
    T_P3="predator vision", T_P4="Option (in pause: brightness, volume)",
    T_KBBOX="USB KEYBOARD", K_ARROWS="arrows", T_K0="move and turn", T_K1="fire · doors · second attack",
    T_K2="weapons (also the keypad digits)", T_K3="pause · map",
    T_K4="game: back to the menu; menu: quit",
    T_FOOT="The pad in the joystick port. A short Play works on release when no direction was pressed."),
}


def byterun1(row):
    out = bytearray(); i = 0; n = len(row)
    while i < n:
        j = i
        while j + 1 < n and row[j + 1] == row[i] and j - i < 127: j += 1
        if j > i:
            out += bytes([(257 - (j - i + 1)) & 0xFF, row[i]]); i = j + 1; continue
        j = i
        while j < n and j - i < 128 and not (j + 1 < n and row[j + 1] == row[j]): j += 1
        if j == i: j = i + 1
        out += bytes([j - i - 1]) + bytes(row[i:j]); i = j
    return bytes(out)


def write_ilbm(img, path):
    w, h = img.size
    pal = img.getpalette()[:768]
    pal += [0] * (768 - len(pal))
    px = img.tobytes()
    rb = ((w + 15) // 16) * 2
    body = bytearray()
    for y in range(h):
        row = px[y * w:(y + 1) * w]
        for p in range(8):
            bits = bytearray(rb)
            for x in range(w):
                if row[x] >> p & 1: bits[x >> 3] |= 0x80 >> (x & 7)
            body += byterun1(bits)
    def chunk(t, d):
        return t + struct.pack(">I", len(d)) + d + (b"\0" if len(d) & 1 else b"")
    bmhd = struct.pack(">HHhhBBBBHBBhh", w, h, 0, 0, 8, 0, 1, 0, 0, 1, 1, w, h)
    form = b"ILBM" + chunk(b"BMHD", bmhd) + chunk(b"CMAP", bytes(pal)) + chunk(b"BODY", bytes(body))
    open(path, "wb").write(b"FORM" + struct.pack(">I", len(form)) + form)


def main():
    tpl = open(os.path.join(ROOT, "docs", "pad", "pad.html"), encoding="utf-8").read()
    for lang, t in TXT.items():
        html = tpl
        for k, v in t.items(): html = html.replace("{{" + k + "}}", v)
        hp = os.path.join(OUT, "pad_%s.html" % lang)
        open(hp, "w", encoding="utf-8").write(html)
        png = os.path.join(OUT, "AvP_pad_%s.png" % lang)
        subprocess.run([CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars", "--force-device-scale-factor=%g" % SCALE,
                        "--window-size=%d,%d" % (800, 600), "--screenshot=" + png, "file:///" + hp.replace("\\", "/")],
                       check=True, capture_output=True)
        im = Image.open(png).convert("RGB").crop((0, 0, W, H))
        q = im.quantize(colors=256, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE)
        q.save(os.path.join(OUT, "AvP_pad_%s_256.png" % lang))
        write_ilbm(q, os.path.join(OUT, "AvP_pad_%s.iff" % lang))
        print(lang, os.path.getsize(os.path.join(OUT, "AvP_pad_%s.iff" % lang)), "bytes")


if __name__ == "__main__":
    main()

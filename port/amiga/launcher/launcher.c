/* Alien vs Predator (Jaguar) – okno startowe (GadTools), wzór: Earthworm Jim (port/amiga/launcher, 11.12.2026).
 *
 * Okno na Workbenchu (decyzje użytkownika 15.12.2026):
 *  - tempo: Oryginał (12,5 kl./s jak Jaguar PAL), Szybciej (16,7: obraz co 3 VBlanki), Pełne (bez ograniczenia) –
 *    gra liczy ruch na klatkę; zawsze pełny ekran; dźwięk: Paula, AHI albo bez dźwięku;
 *  - sterowanie: klawiatura (USB) i joystick / pad CD32 w porcie joysticka; przy każdej akcji klawisz i przycisk,
 *    zmieniane przyciskiem „Zmień”, lampki świecą przy naciśnięciu; Play krótko = pauza, Play + kierunek = mapa,
 *    apteczka, widzenie Predatora, Option (stałe);
 *  - „Pad CD32” otwiera obrazek z opisem pada (MultiView na Workbenchu, PROGDIR:doc/AvP_pad_<pl|en>.iff).
 * „Graj” zapisuje ustawienia (PROGDIR:AvP.prefs), uruchamia grę z opcjami i kończy pracę.
 * Rozmiar (użytkownik 16.12.2026): przy czcionce 8 punktów okno mieści się na Workbenchu 640×480; gdy się nie mieści
 * (większa czcionka, mniejszy ekran), okno ma suwaki w ramce, zmienną wielkość i przewijanie kółkiem myszy.
 * GadTools nie przesuwa gadżetów, więc przy przewijaniu lista jest budowana od nowa z przesunięciem (tylko gadżety
 * w całości widoczne), a ramki, napisy i lampki są przycinane do wnętrza okna (InstallClipRegion).
 * Zakładki „Gra” i „Sterowanie” (użytkownik 16.12.2026), rysowane w oknie i przełączane kliknięciem; uwagi
 * i przyciski Graj / Zapisz / Wyjdź wspólne pod ramką strony.
 * Teksty polskie bez znaków diakrytycznych (czcionki Workbencha), według języka systemu.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <intuition/intuition.h>
#include <intuition/gadgetclass.h>
#include <intuition/imageclass.h>
#include <intuition/icclass.h>
#include <graphics/regions.h>
#include <libraries/gadtools.h>
#include <libraries/locale.h>
#include <graphics/text.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <dos/var.h>
#include <proto/exec.h>
#include <proto/expansion.h>
#include <proto/intuition.h>
#include <proto/gadtools.h>
#include <proto/graphics.h>
#include <proto/layers.h>
#include <proto/dos.h>
#include <proto/locale.h>
#include <libraries/lowlevel.h>
#include <proto/lowlevel.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

struct IntuitionBase *IntuitionBase = NULL;
struct GfxBase       *GfxBase = NULL;
struct Library       *GadToolsBase = NULL;
struct LocaleBase    *LocaleBase = NULL;
struct Library       *LowLevelBase = NULL;
struct Library       *LayersBase = NULL;

#include "../../version.h"
static const char vers[] __attribute__((used)) = "$VER: AvPJaguar " AVP_VERSION " (" AVP_DATE ")";

/* ------------------------------------------------------------------ teksty */
enum { T_TITLE, T_GAME, T_SPEED, T_SOUND, T_CONTROL, T_PORT, T_KEYB, T_PADCOL, T_CHANGE,
       T_PLAY, T_SAVE, T_QUIT, T_DEFAULT, T_PADPIC, T_PRESS, T_PRESSPAD, T_NOGAME, T_NOROM, T_NOPIC,
       T_NOTE1, T_NOTE2, T_NOTE3, T_NOTE4, T_DIFF,
       T_COUNT };
static const char *txt_pl[T_COUNT] = {
    "Alien vs Predator " AVP_VERSION " - ustawienia", "Gra", "Tempo:", "Dzwiek:",
    "Sterowanie", "Port joysticka:", "Klawiatura USB", "Pad / joystick", "Zmien",
    "Graj", "Zapisz", "Wyjdz", "Domyslne", "Pad CD32...",
    "Nacisnij klawisz...", "Nacisnij przycisk...",
    "Nie mozna uruchomic gry (%s).",
    "Brak ROM-u gry.\nWloz zrzut kartridza Alien vs Predator (World)\njako rom/AvP.j64 (4 MB) - patrz doc/Install.txt.",
    "Nie mozna pokazac obrazka pada (MultiView).",
    "Cyfry 1-9, 0, * i # dzialaja zawsze (bron, mapa...).",
    "Esc: w grze powrot do menu, w menu wyjscie.",
    "Do gry z klawiatury potrzebna klawiatura USB.",
    "H: zmiana HUD-u (nowy / oryginalny z Jaguara).",
    "Trudnosc:",
};
static const char *txt_en[T_COUNT] = {
    "Alien vs Predator " AVP_VERSION " - settings", "Game", "Speed:", "Sound:",
    "Controls", "Joystick port:", "USB keyboard", "Pad / joystick", "Change",
    "Play", "Save", "Quit", "Default", "CD32 pad...",
    "Press a key...", "Press a button...",
    "Cannot start the game (%s).",
    "The game ROM is missing.\nPut your dump of the Alien vs Predator (World) cartridge\nas rom/AvP.j64 (4 MB) - see doc/Install.txt.",
    "Cannot show the pad picture (MultiView).",
    "Digits 1-9, 0, * and # always work (weapons, map...).",
    "Esc: in the game back to the menu, in the menu quit.",
    "Playing with the keyboard needs a USB keyboard.",
    "H: switches the HUD (new / the original Jaguar one).",
    "Difficulty:",
};
static const char **T = txt_en;

/* akcje: 0-3 kierunki, 4 strzał (B pada Jaguara), 5 drzwi (A), 6 drugi atak (C), 7 następna broń (port),
 * 8/9 krok w bok (7/9), 10 pauza, 11 mapa (8), 12 apteczka (5), 13 widzenie Predatora (6), 14 Option */
#define NA 15
#define A_FIRE 4
#define A_PAUSE 10
static const char *act_pl[NA] = { "Gora (naprzod)", "Dol (wstecz)", "Lewo (obrot)", "Prawo (obrot)", "Strzal / atak",
    "Drzwi / winda", "Drugi atak", "Nastepna bron", "Krok w lewo", "Krok w prawo", "Pauza", "Mapa", "Apteczka",
    "Widzenie Predatora", "Option" };
static const char *act_en[NA] = { "Up (forward)", "Down (back)", "Left (turn)", "Right (turn)", "Fire / attack",
    "Doors / lift", "Second attack", "Next weapon", "Step left", "Step right", "Pause", "Map", "Medikit",
    "Predator vision", "Option" };
static const char **ACT = act_en;

enum { D_OFF = 0, D_JOY, D_CD32 };
static const char *dev_opt[3] = { "OFF", "JOY", "CD32" };
static STRPTR dev_pl[] = { "Joystick", "Pad CD32", NULL };   /* bez „brak” (użytkownik 15.12.2026) */
static STRPTR dev_en[] = { "Joystick", "CD32 pad", NULL };
static STRPTR spd_pl[] = { "Oryginal (12,5 kl./s)", "Szybciej", "Pelne (bez ograniczenia)", NULL };
static STRPTR spd_en[] = { "Original (12.5 fps)", "Faster", "Full (no limit)", NULL };
static STRPTR snd_pl[] = { "Paula", "AHI", "Bez dzwieku", NULL };
static STRPTR snd_en[] = { "Paula", "AHI", "No sound", NULL };
/* trudność: obrażenia zadane stworom x1, x1,5, x3 (użytkownik 16.12.2026: Easy 2 strzały zamiast 3) */
static STRPTR dif_pl[] = { "Normalna", "Latwa (obrazenia x1,5)", "Bardzo latwa (x3)", NULL };
static STRPTR dif_en[] = { "Normal", "Easy (damage x1.5)", "Very easy (x3)", NULL };
/* przyciski pada CD32: 0 czerwony, 1 niebieski, 2 zielony, 3 żółty, 4 Play, 5 L, 6 R */
static const char *padname_pl[7] = { "Czerwony", "Niebieski", "Zielony", "Zolty", "Play", "L (lewy boczny)", "R (prawy boczny)" };
static const char *padname_en[7] = { "Red", "Blue", "Green", "Yellow", "Play", "L (left shoulder)", "R (right shoulder)" };
static const ULONG padbit[7] = { JPF_BUTTON_RED, JPF_BUTTON_BLUE, JPF_BUTTON_GREEN, JPF_BUTTON_YELLOW,
                                 JPF_BUTTON_PLAY, JPF_BUTTON_REVERSE, JPF_BUTTON_FORWARD };
/* strzałki; Z strzał, X drzwi, C drugi atak, Spacja następna broń, „,” / „.” krok w bok, P pauza, M mapa,
 * 5 apteczka, 6 widzenie, O Option (gra: jag_main.c, g_keys) */
static const UBYTE def_keys[NA] = { 0x4C, 0x4D, 0x4F, 0x4E, 0x31, 0x32, 0x33, 0x40, 0x38, 0x39, 0x19, 0x37, 0x05, 0x06, 0x18 };
/* pad: strzał czerwony, drzwi niebieski, drugi atak zielony, broń żółty, krok L / R, pauza Play */
static const UBYTE def_pad[7] = { 0, 1, 2, 3, 5, 6, 4 };

/* ---------------------------------------------------------------- ustawienia */
static struct {
    int speed, window, sound, dev, diff;
    UBYTE keys[NA];
    UBYTE pad[7];                                  /* akcje 4..10 */
} P;

#define PREFS_FILE "PROGDIR:AvPJaguar.prefs"

static void prefs_default(void)
{
    P.speed = 0; P.window = 0; P.sound = 0; P.dev = D_CD32; P.diff = 0;
    memcpy(P.keys, def_keys, NA);
    memcpy(P.pad, def_pad, 7);
}
static void prefs_load(void)
{
    FILE *f = fopen(PREFS_FILE, "r");
    char line[200];
    prefs_default();
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char *v = strchr(line, '=');
        if (!v) continue;
        *v++ = 0;
        if (0) ;
        else if (!strcmp(line, "SPEED")) P.speed = !strncmp(v, "FULL", 4) ? 2 : !strncmp(v, "FASTER", 6) ? 1 : 0;
        else if (!strcmp(line, "DIFFICULTY")) P.diff = !strncmp(v, "VERYEASY", 8) ? 2 : !strncmp(v, "EASY", 4) ? 1 : 0;
        else if (!strcmp(line, "SCREEN")) P.window = !strncmp(v, "WINDOW", 6);
        else if (!strcmp(line, "SOUND")) P.sound = !strncmp(v, "AHI", 3) ? 1 : !strncmp(v, "OFF", 3) ? 2 : 0;
        else if (!strcmp(line, "PAD")) P.dev = !strncmp(v, "JOY", 3) ? D_JOY : D_CD32;
        else if (!strcmp(line, "KEYS")) {
            char *s = v;
            for (int a = 0; a < NA; a++) { P.keys[a] = (UBYTE)strtoul(s, NULL, 16); s = strchr(s, ','); if (!s) break; s++; }
        } else if (!strcmp(line, "PADBTN")) {
            char *s = v;
            for (int a = 0; a < 7; a++) { int b = atoi(s); if (b >= 0 && b < 7) P.pad[a] = (UBYTE)b; s = strchr(s, ','); if (!s) break; s++; }
        }
    }
    fclose(f);
}
static void keys_str(char *b)
{
    for (int a = 0; a < NA; a++) b += sprintf(b, a ? ",%02X" : "%02X", P.keys[a]);
}
static void pad_str(char *b)
{
    for (int a = 0; a < 7; a++) b += sprintf(b, a ? ",%d" : "%d", P.pad[a]);
}
static const char *speed_opt[3] = { "ORIGINAL", "FASTER", "FULL" };
static const char *sound_opt[3] = { "PAULA", "AHI", "OFF" };
static const char *diff_opt[3] = { "NORMAL", "EASY", "VERYEASY" };
static void prefs_save(void)
{
    char k[80], pd[32];
    FILE *f = fopen(PREFS_FILE, "w");
    if (!f) return;
    keys_str(k); pad_str(pd);
    fprintf(f, "SPEED=%s\nSCREEN=%s\nSOUND=%s\n", speed_opt[P.speed], P.window ? "WINDOW" : "FULL", sound_opt[P.sound]);
    fprintf(f, "DIFFICULTY=%s\n", diff_opt[P.diff]);
    fprintf(f, "PAD=%s\nKEYS=%s\nPADBTN=%s\n", dev_opt[P.dev], k, pd);
    fclose(f);
}

/* ------------------------------------------------------- nazwy klawiszy */
static const struct { UBYTE code; const char *name; } keynames[] = {
    {0x00,"`"},{0x01,"1"},{0x02,"2"},{0x03,"3"},{0x04,"4"},{0x05,"5"},{0x06,"6"},{0x07,"7"},{0x08,"8"},
    {0x09,"9"},{0x0A,"0"},{0x0B,"-"},{0x0C,"="},{0x0D,"\\"},{0x0F,"Num 0"},
    {0x10,"Q"},{0x11,"W"},{0x12,"E"},{0x13,"R"},{0x14,"T"},{0x15,"Y"},{0x16,"U"},{0x17,"I"},{0x18,"O"},
    {0x19,"P"},{0x1A,"["},{0x1B,"]"},{0x1D,"Num 1"},{0x1E,"Num 2"},{0x1F,"Num 3"},
    {0x20,"A"},{0x21,"S"},{0x22,"D"},{0x23,"F"},{0x24,"G"},{0x25,"H"},{0x26,"J"},{0x27,"K"},{0x28,"L"},
    {0x29,";"},{0x2A,"'"},{0x2D,"Num 4"},{0x2E,"Num 5"},{0x2F,"Num 6"},
    {0x31,"Z"},{0x32,"X"},{0x33,"C"},{0x34,"V"},{0x35,"B"},{0x36,"N"},{0x37,"M"},{0x38,","},{0x39,"."},
    {0x3A,"/"},{0x3C,"Num ."},{0x3D,"Num 7"},{0x3E,"Num 8"},{0x3F,"Num 9"},
    {0x40,"Spacja"},{0x41,"Backspace"},{0x42,"Tab"},{0x43,"Num Enter"},{0x44,"Return"},{0x46,"Del"},
    {0x4A,"Num -"},{0x4C,"Kursor gora"},{0x4D,"Kursor dol"},{0x4E,"Kursor prawo"},{0x4F,"Kursor lewo"},
    {0x50,"F1"},{0x51,"F2"},{0x52,"F3"},{0x53,"F4"},{0x54,"F5"},{0x55,"F6"},{0x56,"F7"},{0x57,"F8"},
    {0x58,"F9"},{0x5A,"Num ("},{0x5B,"Num )"},{0x5C,"Num /"},{0x5D,"Num *"},{0x5E,"Num +"},
    {0x60,"Lewy Shift"},{0x61,"Prawy Shift"},{0x62,"Caps Lock"},{0x63,"Ctrl"},
    {0x64,"Lewy Alt"},{0x65,"Prawy Alt"},{0x66,"Lewa Amiga"},{0x67,"Prawa Amiga"},
};
static const char *keyname(UBYTE c, char *buf)
{
    c &= 0x7F;
    if (T == txt_en) {                             /* angielskie nazwy kilku klawiszy */
        static const struct { UBYTE c; const char *n; } en[] = { {0x40,"Space"},{0x4C,"Cursor Up"},{0x4D,"Cursor Down"},
            {0x4E,"Cursor Right"},{0x4F,"Cursor Left"},{0x60,"Left Shift"},{0x61,"Right Shift"},{0x64,"Left Alt"},
            {0x65,"Right Alt"},{0x66,"Left Amiga"},{0x67,"Right Amiga"} };
        for (unsigned i = 0; i < sizeof en / sizeof en[0]; i++) if (en[i].c == c) return en[i].n;
    }
    for (unsigned i = 0; i < sizeof keynames / sizeof keynames[0]; i++)
        if (keynames[i].code == c) return keynames[i].name;
    sprintf(buf, "$%02X", c);
    return buf;
}
static int key_reserved(UBYTE c) { c &= 0x7F; return c == 0x45 || c == 0x25 || c == 0x44; }   /* Esc, H (HUD), Return (Option) */

/* ------------------------------------------------------------------ okno */
enum { G_SPEED = 2, G_SOUND = 4, G_DEV = 5, G_DIFF = 7, G_PLAY = 10, G_SAVE, G_QUIT, G_DEFAULT, G_PADPIC,
       G_CHGK = 100, G_CHGP = 200, G_VPROP = 900, G_HPROP, G_UP, G_DN, G_LF, G_RT };
static struct Screen *scr;
static APTR vi;
static struct Gadget *glist, *g_dev, *g_fk[NA], *g_ck[NA], *g_fp[NA], *g_cp[NA];
static struct Window *win;
static int game_started;                        /* gra uruchomiona: port joysticka zostaje jej */
static int wait_a = -1, wait_pad = 0;               /* pole czekające na klawisz / przycisk */
static ULONG pad_prev = 0;
static char fbk[NA][24], fbp[NA][40];
/* położenia w układzie treści (0,0 = lewy górny róg wnętrza okna przed przewinięciem) */
static WORD row_y[NA], colk, colp, sec_y[3], sec_h[3], hdr_y, fh;
#define FW 116
#define CW 56
static UBYTE lamp[NA], lamp_shown[NA], lamp_key[NA];

/* przewijanie: treść cw × ch, widoczne vw × vh od (ox, oy); bl / bt = lewa / górna ramka okna */
static WORD cw, ch, ox, oy, bl, bt, vw, vh;
static int scrl;                                    /* okno z suwakami (treść nie mieści się na ekranie) */
/* zakładki (użytkownik 16.12.2026): 0 = „Gra”, 1 = „Sterowanie”; gadżety drugiej strony nie istnieją */
static int page, bpg;                               /* strona widoczna / strona budowanego gadżetu (-1 = wspólny) */
static WORD tab_x[2], tab_w[2], tab_y, tab_h;
static int dry;                                     /* przebieg tylko mierzący (bez gadżetów) */
static struct DrawInfo *dri;
static Object *im_up, *im_dn, *im_lf, *im_rt;
static struct Gadget *sg_v, *sg_h, *sg_up, *sg_dn, *sg_lf, *sg_rt;
static struct Region *creg, *creg_old;
/* czcionka ekranu także dla napisów rysowanych w oknie (zakładki, uwagi): tą samą mierzy tlen() i rysują GadTools;
 * bez tego okno ma domyślną czcionkę systemu i napisy na zakładkach nie są na środku */
static struct TextFont *wfont;
#define WX(x) (bl + (x) - ox)
#define WY(y) (bt + (y) - oy)

static int pad_role(int a) { return a >= A_FIRE && a <= A_PAUSE; }   /* akcje z przyciskiem pada */
static const char *fk_text(int a)
{
    if (wait_a == a && !wait_pad) return T[T_PRESS];
    return keyname(P.keys[a], fbk[a]);
}
static const char *fp_text(int a)
{
    const char **pn = T == txt_pl ? padname_pl : padname_en;
    int pl = T == txt_pl;
    char *b = fbp[a];
    if (wait_a == a && wait_pad) return T[T_PRESSPAD];
    if (P.dev == D_OFF) return "-";
    if (a < 4) return pl ? "Krzyzak / drazek" : "D-pad / stick";
    if (P.dev == D_JOY) {
        if (a == A_FIRE) return pl ? "Przycisk 1" : "Button 1";
        if (a == A_FIRE + 1) return pl ? "Przycisk 2" : "Button 2";
        return "-";
    }
    if (pad_role(a)) return pn[P.pad[a - A_FIRE]];
    {   /* Play (przycisk pauzy) + kierunek */
        static const char *d_pl[4] = { "gora", "dol", "lewo", "prawo" }, *d_en[4] = { "up", "down", "left", "right" };
        snprintf(b, 40, "%s + %s", pn[P.pad[A_PAUSE - A_FIRE]], (pl ? d_pl : d_en)[a - 11]);
        return b;
    }
}
static void show_fields(void)
{
    for (int a = 0; a < NA; a++) {                  /* gadżet poza widokiem nie istnieje (NULL) */
        if (g_fk[a]) GT_SetGadgetAttrs(g_fk[a], win, NULL, GTTX_Text, (ULONG)fk_text(a), TAG_DONE);
        if (g_fp[a]) GT_SetGadgetAttrs(g_fp[a], win, NULL, GTTX_Text, (ULONG)fp_text(a), TAG_DONE);
        if (g_cp[a]) GT_SetGadgetAttrs(g_cp[a], win, NULL, GA_Disabled, !(P.dev == D_CD32 && pad_role(a)), TAG_DONE);
    }
}
/* rysowanie przycięte do wnętrza okna (ramki, napisy, lampki); warstwa zablokowana, żeby Intuition nie rysował
 * ramki okna z naszym obszarem przycinania */
static void clip_begin(void)
{
    LockLayer(0, win->WLayer);
    creg_old = InstallClipRegion(win->WLayer, creg);
}
static void clip_end(void)
{
    InstallClipRegion(win->WLayer, creg_old);
    UnlockLayer(win->WLayer);
}
static void draw_lamps(int force)
{
    struct RastPort *rp = win->RPort;
    int locked = 0;
    if (page != 1) return;                          /* lampki są na stronie „Sterowanie” */
    for (int a = 0; a < NA; a++) {
        UBYTE st = (lamp[a] || lamp_key[a]) ? 2 : 0;
        if (!force && st == lamp_shown[a]) continue;
        lamp_shown[a] = st;
        if (!locked) { clip_begin(); locked = 1; }
        int x = WX(colp + FW + 6 + CW + 8), y = WY(row_y[a] + (fh - 3) / 2);
        SetAPen(rp, st); RectFill(rp, x, y, x + 7, y + 6);
        SetAPen(rp, 1);
        Move(rp, x, y); Draw(rp, x + 7, y); Draw(rp, x + 7, y + 6); Draw(rp, x, y + 6); Draw(rp, x, y);
    }
    if (locked) clip_end();
}
static void ports_setup(void)
{
    if (P.dev != D_OFF && !LowLevelBase) LowLevelBase = OpenLibrary("lowlevel.library", 40);
    if (LowLevelBase && P.dev != D_OFF)
        SetJoyPortAttrs(1, SJA_Type, P.dev == D_CD32 ? SJA_TYPE_GAMECTLR : SJA_TYPE_JOYSTK, TAG_DONE);
}
/* joystick / pad w oknie: lampki tak jak w grze (Play + kierunek: lampka akcji, kierunek nie) */
static void poll_joy(void)
{
    memset(lamp, 0, sizeof lamp);
    if (!LowLevelBase || P.dev == D_OFF) return;
    ULONG st = ReadJoyPort(1);
    int held = P.dev == D_CD32 && (st & padbit[P.pad[A_PAUSE - A_FIRE]]);
    if (held) {
        lamp[A_PAUSE] = 1;
        if (st & JPF_JOY_UP) lamp[11] = 1;
        if (st & JPF_JOY_DOWN) lamp[12] = 1;
        if (st & JPF_JOY_LEFT) lamp[13] = 1;
        if (st & JPF_JOY_RIGHT) lamp[14] = 1;
    } else {
        lamp[0] = (st & JPF_JOY_UP) != 0; lamp[1] = (st & JPF_JOY_DOWN) != 0;
        lamp[2] = (st & JPF_JOY_LEFT) != 0; lamp[3] = (st & JPF_JOY_RIGHT) != 0;
    }
    if (P.dev == D_JOY) { lamp[A_FIRE] = (st & JPF_BUTTON_RED) != 0; lamp[A_FIRE + 1] = (st & JPF_BUTTON_BLUE) != 0; }
    else for (int k = A_FIRE; k < A_PAUSE; k++) if (st & padbit[P.pad[k - A_FIRE]]) lamp[k] = 1;
}
static int tlen(const char *s) { return TextLength(&scr->RastPort, (STRPTR)s, strlen(s)); }
static void text_at(struct RastPort *rp, int x, int y, const char *s) { Move(rp, x, y + rp->TxBaseline); Text(rp, s, strlen(s)); }
static void draw_frames(void)
{
    struct RastPort *rp = win->RPort;
    UWORD *pen = dri->dri_Pens;
    clip_begin();
    /* zakładki: aktywna wypełniona kolorem zaznaczenia */
    for (int i = 0; i < 2; i++) {
        const char *s = T[i ? T_CONTROL : T_GAME];
        int x = WX(tab_x[i]), y = WY(tab_y);
        SetAPen(rp, pen[i == page ? FILLPEN : BACKGROUNDPEN]);
        RectFill(rp, x, y, x + tab_w[i] - 1, y + tab_h - 1);
        DrawBevelBox(rp, x, y, tab_w[i], tab_h, GT_VisualInfo, (ULONG)vi, TAG_DONE);
        SetAPen(rp, pen[i == page ? FILLTEXTPEN : TEXTPEN]);
        SetDrMd(rp, JAM1);
        text_at(rp, x + (tab_w[i] - tlen(s)) / 2, y + (tab_h - fh) / 2, s);
    }
    DrawBevelBox(rp, WX(8), WY(sec_y[0]), cw - 16, sec_h[0], GT_VisualInfo, (ULONG)vi, GTBB_Recessed, TRUE, TAG_DONE);
    SetAPen(rp, pen[TEXTPEN]);
    if (page == 1) {
        text_at(rp, WX(colk), WY(hdr_y), T[T_KEYB]);
        text_at(rp, WX(colp), WY(hdr_y), T[T_PADCOL]);
    }
    for (int i = 0; i < 4; i++) text_at(rp, WX(16), WY(sec_y[2] + i * (fh + 2)), T[T_NOTE1 + i]);
    clip_end();
}

/* gadżet z układu treści do układu okna; NULL, gdy nie mieści się w całości w widoku (razem z napisem z lewej:
 * el = szerokość napisu z lewej, er = z prawej, h = wysokość, gdy inna niż ng_Height) */
static struct NewGadget ngw;
static struct NewGadget *place(const struct NewGadget *ng, int el, int er, int h)
{
    if (dry || (bpg >= 0 && bpg != page)) return NULL;
    if (!h) h = ng->ng_Height;
    if (ng->ng_GadgetText && (ng->ng_Flags & PLACETEXT_LEFT)) el = tlen((const char *)ng->ng_GadgetText) + 8;
    int x = ng->ng_LeftEdge - ox, y = ng->ng_TopEdge - oy;
    if (x - el < 0 || x + ng->ng_Width + er > vw || y < 0 || y + h > vh) return NULL;
    ngw = *ng;
    ngw.ng_LeftEdge = bl + x; ngw.ng_TopEdge = bt + y;
    return &ngw;
}
#define MKX(dst, el, er, h, kind, ...) do { struct NewGadget *n_ = place(&ng, el, er, h); \
    if (n_) { g = CreateGadget(kind, g, n_, __VA_ARGS__); dst = g; if (!g) fail = 1; } } while (0)
#define MK(dst, kind, ...) MKX(dst, 0, 0, 0, kind, __VA_ARGS__)

/* układ okna: przy dry = 1 tylko liczy ch (wysokość treści), inaczej tworzy gadżety widocznej strony przy (ox, oy);
 * obie strony zaczynają się na tej samej wysokości, ramka i część wspólna pod wyższą z nich */
static int build(void)
{
    struct NewGadget ng;
    struct Gadget *g = NULL, *gd;
    int pl = T == txt_pl, fail = 0;
    g_dev = NULL;
    for (int a = 0; a < NA; a++) g_fk[a] = g_ck[a] = g_fp[a] = g_cp[a] = NULL;
    if (!dry) { glist = NULL; g = CreateContext(&glist); if (!g) return 0; }
    memset(&ng, 0, sizeof ng);
    ng.ng_TextAttr = scr->Font; ng.ng_VisualInfo = vi;

    /* zakładki */
    tab_y = 4; tab_h = fh + 6;
    for (int i = 0; i < 2; i++) {
        tab_w[i] = tlen(T[i ? T_CONTROL : T_GAME]) + 32;
        tab_x[i] = i ? tab_x[0] + tab_w[0] + 4 : 12;
    }
    sec_y[0] = tab_y + tab_h + 2;
    int ytop = sec_y[0] + 8;

    /* strona „Gra” */
    bpg = 0;
    int y = ytop;
    {   /* trudność, tempo, dźwięk */
        const int sl[3] = { T_DIFF, T_SPEED, T_SOUND }, gid[3] = { G_DIFF, G_SPEED, G_SOUND };
        STRPTR *lab[3] = { pl ? dif_pl : dif_en, pl ? spd_pl : spd_en, pl ? snd_pl : snd_en };
        int act[3] = { P.diff, P.speed, P.sound };
        for (int i = 0; i < 3; i++) {
            ng.ng_LeftEdge = colk; ng.ng_TopEdge = y; ng.ng_Width = 2 * FW + 6; ng.ng_Height = fh + 6;
            ng.ng_GadgetText = (UBYTE *)T[sl[i]]; ng.ng_GadgetID = gid[i]; ng.ng_Flags = PLACETEXT_LEFT;
            MK(gd, CYCLE_KIND, GTCY_Labels, (ULONG)lab[i], GTCY_Active, act[i], TAG_DONE);
            y += fh + 8;
        }
    }
    int yend = y;

    /* strona „Sterowanie” */
    bpg = 1;
    y = ytop;
    ng.ng_LeftEdge = colk; ng.ng_TopEdge = y; ng.ng_Width = FW + 6 + CW; ng.ng_Height = fh + 6;
    ng.ng_GadgetText = (UBYTE *)T[T_PORT]; ng.ng_GadgetID = G_DEV; ng.ng_Flags = PLACETEXT_LEFT;
    MK(g_dev, CYCLE_KIND, GTCY_Labels, (ULONG)(pl ? dev_pl : dev_en), GTCY_Active, P.dev - 1, TAG_DONE);
    ng.ng_LeftEdge = colp; ng.ng_Width = FW + 6 + CW; ng.ng_GadgetText = (UBYTE *)T[T_PADPIC];
    ng.ng_GadgetID = G_PADPIC; ng.ng_Flags = PLACETEXT_IN;
    MK(gd, BUTTON_KIND, TAG_DONE);
    y += fh + 6 + 4;
    hdr_y = y;                                      /* nagłówki kolumn */
    y += fh + 3;
    for (int a = 0; a < NA; a++) {
        row_y[a] = y;
        ng.ng_LeftEdge = colk; ng.ng_TopEdge = y; ng.ng_Width = FW; ng.ng_Height = fh + 4;
        ng.ng_GadgetText = (UBYTE *)ACT[a]; ng.ng_GadgetID = 0; ng.ng_Flags = PLACETEXT_LEFT;
        MK(g_fk[a], TEXT_KIND, GTTX_Text, (ULONG)"", GTTX_Border, TRUE, TAG_DONE);
        ng.ng_LeftEdge = colk + FW + 6; ng.ng_Width = CW; ng.ng_GadgetText = (UBYTE *)T[T_CHANGE];
        ng.ng_GadgetID = G_CHGK + a; ng.ng_Flags = PLACETEXT_IN;
        MK(g_ck[a], BUTTON_KIND, TAG_DONE);
        ng.ng_LeftEdge = colp; ng.ng_Width = FW; ng.ng_GadgetText = NULL; ng.ng_GadgetID = 0;
        MK(g_fp[a], TEXT_KIND, GTTX_Text, (ULONG)"", GTTX_Border, TRUE, TAG_DONE);
        ng.ng_LeftEdge = colp + FW + 6; ng.ng_Width = CW; ng.ng_GadgetText = (UBYTE *)T[T_CHANGE];
        ng.ng_GadgetID = G_CHGP + a; ng.ng_Flags = PLACETEXT_IN;
        MK(g_cp[a], BUTTON_KIND, TAG_DONE);
        y += fh + 5;
    }
    y += 3;
    ng.ng_LeftEdge = colk + FW + 6; ng.ng_TopEdge = y; ng.ng_Width = CW; ng.ng_Height = fh + 4;
    ng.ng_GadgetText = (UBYTE *)T[T_DEFAULT]; ng.ng_GadgetID = G_DEFAULT; ng.ng_Flags = PLACETEXT_IN;
    MK(gd, BUTTON_KIND, TAG_DONE);
    y += fh + 4 + 4;
    if (y < yend) y = yend;
    sec_h[0] = y - sec_y[0];

    /* wspólne: uwagi i przyciski */
    bpg = -1;
    y += 6;
    sec_y[2] = y;
    y += 4 * (fh + 2) + 6;
    int bwid = (cw - 16 - 2 * 12) / 3;
    const int ids[3] = { G_PLAY, G_SAVE, G_QUIT };
    const int tx[3] = { T_PLAY, T_SAVE, T_QUIT };
    for (int i = 0; i < 3; i++) {
        ng.ng_LeftEdge = 8 + i * (bwid + 12); ng.ng_TopEdge = y; ng.ng_Width = bwid; ng.ng_Height = fh + 6;
        ng.ng_GadgetText = (UBYTE *)T[tx[i]]; ng.ng_GadgetID = ids[i]; ng.ng_Flags = PLACETEXT_IN;
        MK(gd, BUTTON_KIND, TAG_DONE);
    }
    y += fh + 6 + 6;
    ch = y;
    (void)gd;
    return dry || !fail;
}

/* suwaki w ramce okna (BOOPSI propgclass + strzałki), wzór układu jak w programach Workbencha */
static Object *sysimg(ULONG which)
{
    return NewObject(NULL, SYSICLASS, SYSIA_DrawInfo, (ULONG)dri, SYSIA_Which, which,
                     SYSIA_Size, (scr->Flags & SCREENHIRES) ? SYSISIZE_MEDRES : SYSISIZE_LOWRES, TAG_DONE);
}
static ULONG img_attr(Object *o, ULONG a) { ULONG v = 0; GetAttr(a, o, &v); return v; }
static void scrollers_free(void)
{
    struct Gadget **gs[6] = { &sg_v, &sg_h, &sg_up, &sg_dn, &sg_lf, &sg_rt };
    Object **im[4] = { &im_up, &im_dn, &im_lf, &im_rt };
    for (int i = 0; i < 6; i++) if (*gs[i]) { DisposeObject((Object *)*gs[i]); *gs[i] = NULL; }
    for (int i = 0; i < 4; i++) if (*im[i]) { DisposeObject(*im[i]); *im[i] = NULL; }
}
static int scrollers_make(int top, ULONG *sw, ULONG *sh)
{
    Object *si = sysimg(SIZEIMAGE);
    im_up = sysimg(UPIMAGE); im_dn = sysimg(DOWNIMAGE); im_lf = sysimg(LEFTIMAGE); im_rt = sysimg(RIGHTIMAGE);
    if (!si || !im_up || !im_dn || !im_lf || !im_rt) { if (si) DisposeObject(si); return 0; }
    ULONG sizew = img_attr(si, IA_Width), sizeh = img_attr(si, IA_Height);
    DisposeObject(si);
    ULONG upw = img_attr(im_up, IA_Width), uph = img_attr(im_up, IA_Height);
    ULONG dnw = img_attr(im_dn, IA_Width), dnh = img_attr(im_dn, IA_Height);
    ULONG lfw = img_attr(im_lf, IA_Width), lfh = img_attr(im_lf, IA_Height);
    ULONG rtw = img_attr(im_rt, IA_Width), rth = img_attr(im_rt, IA_Height);
    sg_v = (struct Gadget *)NewObject(NULL, PROPGCLASS, GA_ID, G_VPROP,
        GA_RelRight, -(LONG)(sizew - 5), GA_Top, top + 1, GA_Width, sizew - 8,
        GA_RelHeight, -(LONG)(top + sizeh + uph + dnh + 2), GA_RightBorder, TRUE,
        GA_RelVerify, TRUE, GA_Immediate, TRUE, PGA_Freedom, FREEVERT, PGA_NewLook, TRUE, PGA_Borderless, TRUE,
        PGA_Total, ch, PGA_Visible, ch, PGA_Top, 0, ICA_TARGET, ICTARGET_IDCMP, TAG_DONE);
    sg_up = (struct Gadget *)NewObject(NULL, BUTTONGCLASS, GA_ID, G_UP, GA_Image, (ULONG)im_up,
        GA_RelRight, 1 - (LONG)upw, GA_RelBottom, 1 - (LONG)(sizeh + dnh + uph), GA_Width, upw, GA_Height, uph,
        GA_RightBorder, TRUE, GA_Previous, (ULONG)sg_v, ICA_TARGET, ICTARGET_IDCMP, TAG_DONE);
    sg_dn = (struct Gadget *)NewObject(NULL, BUTTONGCLASS, GA_ID, G_DN, GA_Image, (ULONG)im_dn,
        GA_RelRight, 1 - (LONG)dnw, GA_RelBottom, 1 - (LONG)(sizeh + dnh), GA_Width, dnw, GA_Height, dnh,
        GA_RightBorder, TRUE, GA_Previous, (ULONG)sg_up, ICA_TARGET, ICTARGET_IDCMP, TAG_DONE);
    sg_h = (struct Gadget *)NewObject(NULL, PROPGCLASS, GA_ID, G_HPROP,
        GA_Left, 3, GA_RelBottom, -(LONG)(sizeh - 3), GA_Height, sizeh - 4,
        GA_RelWidth, -(LONG)(4 + lfw + rtw + sizew + 1), GA_BottomBorder, TRUE,
        GA_RelVerify, TRUE, GA_Immediate, TRUE, PGA_Freedom, FREEHORIZ, PGA_NewLook, TRUE, PGA_Borderless, TRUE,
        PGA_Total, cw, PGA_Visible, cw, PGA_Top, 0, GA_Previous, (ULONG)sg_dn, ICA_TARGET, ICTARGET_IDCMP, TAG_DONE);
    sg_lf = (struct Gadget *)NewObject(NULL, BUTTONGCLASS, GA_ID, G_LF, GA_Image, (ULONG)im_lf,
        GA_RelRight, 1 - (LONG)(sizew + rtw + lfw), GA_RelBottom, 1 - (LONG)lfh, GA_Width, lfw, GA_Height, lfh,
        GA_BottomBorder, TRUE, GA_Previous, (ULONG)sg_h, ICA_TARGET, ICTARGET_IDCMP, TAG_DONE);
    sg_rt = (struct Gadget *)NewObject(NULL, BUTTONGCLASS, GA_ID, G_RT, GA_Image, (ULONG)im_rt,
        GA_RelRight, 1 - (LONG)(sizew + rtw), GA_RelBottom, 1 - (LONG)rth, GA_Width, rtw, GA_Height, rth,
        GA_BottomBorder, TRUE, GA_Previous, (ULONG)sg_lf, ICA_TARGET, ICTARGET_IDCMP, TAG_DONE);
    if (!sg_v || !sg_up || !sg_dn || !sg_h || !sg_lf || !sg_rt) return 0;
    *sw = sizew; *sh = sizeh;
    return 1;
}
/* widok po zmianie rozmiaru okna: wielkość wnętrza, granice przesunięcia, suwaki */
static void view_update(void)
{
    struct Rectangle r;
    bl = win->BorderLeft; bt = win->BorderTop;
    vw = win->Width - bl - win->BorderRight; vh = win->Height - bt - win->BorderBottom;
    if (vw > cw) vw = cw;
    if (vh > ch) vh = ch;
    if (ox > cw - vw) ox = cw - vw;
    if (oy > ch - vh) oy = ch - vh;
    if (ox < 0) ox = 0;
    if (oy < 0) oy = 0;
    if (creg) {
        ClearRegion(creg);
        r.MinX = bl; r.MinY = bt; r.MaxX = bl + vw - 1; r.MaxY = bt + vh - 1;
        OrRectRegion(creg, &r);
    }
    if (sg_v) SetGadgetAttrs(sg_v, win, NULL, PGA_Total, ch, PGA_Visible, vh, PGA_Top, oy, TAG_DONE);
    if (sg_h) SetGadgetAttrs(sg_h, win, NULL, PGA_Total, cw, PGA_Visible, vw, PGA_Top, ox, TAG_DONE);
}
/* gadżety GadTools od nowa przy obecnym przesunięciu, potem ramki, napisy, pola i lampki */
static int rebuild(void)
{
    if (glist) { RemoveGList(win, glist, -1); FreeGadgets(glist); glist = NULL; }
    EraseRect(win->RPort, bl, bt, win->Width - win->BorderRight - 1, win->Height - win->BorderBottom - 1);
    if (!build()) return 0;
    AddGList(win, glist, ~0, -1, NULL);
    RefreshGList(glist, win, NULL, -1);
    GT_RefreshWindow(win, NULL);
    draw_frames();
    show_fields();
    draw_lamps(1);
    return 1;
}
/* przewinięcie o (dx, dy) albo na (nx, ny) (-1 = bez zmiany); zwraca 1, gdy widok się zmienił */
static int scroll_to(int nx, int ny)
{
    if (nx > cw - vw) nx = cw - vw;
    if (ny > ch - vh) ny = ch - vh;
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if (nx == ox && ny == oy) return 0;
    if (sg_v && ny != oy) SetGadgetAttrs(sg_v, win, NULL, PGA_Top, ny, TAG_DONE);
    if (sg_h && nx != ox) SetGadgetAttrs(sg_h, win, NULL, PGA_Top, nx, TAG_DONE);
    ox = nx; oy = ny;
    return 1;
}

static int open_window(void)
{
    scr = LockPubScreen(NULL);
    if (!scr) return 0;
    vi = GetVisualInfo(scr, TAG_DONE);
    dri = GetScreenDrawInfo(scr);
    if (!vi || !dri) return 0;
    fh = scr->Font->ta_YSize;
    int lw = 0;
    for (int a = 0; a < NA; a++) { int w = tlen(ACT[a]); if (w > lw) lw = w; }
    const int sl[] = { T_SPEED, T_SOUND, T_DIFF,
                     };
    int glw = tlen(T[T_PORT]);
    for (int i = 0; i < (int)(sizeof sl / sizeof sl[0]); i++) { int w = tlen(T[sl[i]]); if (w > glw) glw = w; }
    colk = 16 + (lw > glw ? lw : glw) + 10;
    colp = colk + FW + 6 + CW + 16;
    cw = colp + FW + 6 + CW + 8 + 7 + 16;
    { int tw = 12 + tlen(T[T_GAME]) + 32 + 4 + tlen(T[T_CONTROL]) + 32 + 12; if (cw < tw) cw = tw; }
    /* przełącznik testowy: ENV:AvPLaunchPage = 1 – start na zakładce „Sterowanie” (AmiAgent nie ma myszy) */
    { char pv[8]; if (GetVar((STRPTR)"AvPLaunchPage", (STRPTR)pv, sizeof pv, GVF_GLOBAL_ONLY) > 0) page = pv[0] == '1'; }
    dry = 1; ox = oy = 0; build(); dry = 0;         /* ch */

    /* czy okno mieści się na ekranie; jeśli nie: suwaki w ramce i zmienna wielkość */
    int top = scr->WBorTop + scr->Font->ta_YSize + 1;
    int wl = scr->WBorLeft, wr = scr->WBorRight, wb = scr->WBorBottom;
    ULONG sizew = 0, sizeh = 0;
    scrl = wl + cw + wr > scr->Width || top + ch + wb > scr->Height;
    /* przełącznik testowy: ENV:AvPLaunchScroll = suwaki zawsze (sprawdzenie przewijania na dużym ekranie) */
    { char sv[8]; if (GetVar((STRPTR)"AvPLaunchScroll", (STRPTR)sv, sizeof sv, GVF_GLOBAL_ONLY) > 0) scrl = 1; }
    if (scrl && !scrollers_make(top, &sizew, &sizeh)) { scrollers_free(); scrl = 0; }
    if (scrl) { wr = sizew; wb = sizeh; }
    int maxw = wl + cw + wr, maxh = top + ch + wb;
    int ww = maxw < scr->Width ? maxw : scr->Width, wh = maxh < scr->Height ? maxh : scr->Height;
    { char sv[8]; if (scrl && GetVar((STRPTR)"AvPLaunchScroll", (STRPTR)sv, sizeof sv, GVF_GLOBAL_ONLY) > 0 && wh > maxh * 2 / 3)
        wh = maxh * 2 / 3; }
    creg = NewRegion();
    if (!creg) return 0;
    win = OpenWindowTags(NULL, WA_Title, (ULONG)T[T_TITLE], WA_Gadgets, (ULONG)(scrl ? sg_v : NULL),
                         WA_Left, (scr->Width - ww) / 2, WA_Top, wh < scr->Height ? (scr->Height - wh) / 3 : 0,
                         WA_Width, ww, WA_Height, wh,
                         WA_SizeGadget, scrl, WA_SizeBRight, scrl, WA_SizeBBottom, scrl,
                         WA_MinWidth, 160, WA_MinHeight, top + wb + 4 * (fh + 5),
                         WA_MaxWidth, maxw, WA_MaxHeight, maxh,
                         WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE, WA_Activate, TRUE,
                         WA_PubScreen, (ULONG)scr,
                         WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_GADGETUP | IDCMP_GADGETDOWN | IDCMP_RAWKEY |
                                   IDCMP_REFRESHWINDOW | IDCMP_INTUITICKS | IDCMP_NEWSIZE | IDCMP_IDCMPUPDATE | IDCMP_MOUSEBUTTONS |
                                   CYCLEIDCMP | BUTTONIDCMP | MXIDCMP | SLIDERIDCMP,
                         TAG_DONE);
    if (!win) return 0;
    wfont = OpenFont(scr->Font);
    if (wfont) SetFont(win->RPort, wfont);
    view_update();
    if (!rebuild()) return 0;
    ports_setup();
    return 1;
}

static void close_window(void)
{
    if (win) { CloseWindow(win); win = NULL; }
    if (wfont) { CloseFont(wfont); wfont = NULL; }
    if (glist) { FreeGadgets(glist); glist = NULL; }
    scrollers_free();
    if (creg) { DisposeRegion(creg); creg = NULL; }
    if (dri) { FreeScreenDrawInfo(scr, dri); dri = NULL; }
    if (vi) { FreeVisualInfo(vi); vi = NULL; }
    if (scr) { UnlockPubScreen(NULL, scr); scr = NULL; }
}

static void wait_cancel(void)
{
    if (wait_a < 0) return;
    wait_a = -1; wait_pad = 0;
    show_fields();
}
static void key_lamps(UBYTE k, int down)
{
    for (int a = 0; a < NA; a++) if (P.keys[a] == k) lamp_key[a] = (UBYTE)down;
}
static void prog_dir(char *dir, int n)
{
    /* pełna ścieżka katalogu gry: „PROGDIR:” w poleceniu SystemTags rozwiązuje nowa powłoka, nie ten program */
    BPTR pd = GetProgramDir();
    if (!pd || !NameFromLock(pd, (STRPTR)dir, n - 2)) strcpy(dir, "PROGDIR:");
    int dl = strlen(dir);
    if (dl && dir[dl - 1] != ':' && dir[dl - 1] != '/') { dir[dl++] = '/'; dir[dl] = 0; }
}
static int run_async(const char *cmd)
{
    /* SYS_Asynch: uchwyty zamyka system po końcu programu, więc osobne */
    BPTR in = Open("NIL:", MODE_OLDFILE), out = Open("NIL:", MODE_NEWFILE);
    if (!in || !out) { if (in) Close(in); if (out) Close(out); return 0; }
    LONG rc = SystemTags((STRPTR)cmd, SYS_Input, (ULONG)in, SYS_Output, (ULONG)out,
                         SYS_Asynch, TRUE, NP_StackSize, 65536, TAG_DONE);
    if (rc == -1) { Close(in); Close(out); return 0; }
    return 1;
}
static const char *game_name(void) { return "AvPGame"; }
static int run_game(void)
{
    char cmd[700], dir[256] = "", rom[300], k[80], pd[32];
    static const int fps[3] = { 0, 17, 50 };   /* obraz co 4 (gra), 3, 1 VBlank */
    prog_dir(dir, sizeof dir);
    snprintf(rom, sizeof rom, "%srom/AvP.j64", dir);
    {
        BPTR l = Lock((STRPTR)rom, ACCESS_READ);
        int ok = 0;
        if (l) {
            struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
            if (fib && Examine(l, fib) && fib->fib_DirEntryType < 0 && fib->fib_Size == 4194304) ok = 1;
            if (fib) FreeDosObject(DOS_FIB, fib);
            UnLock(l);
        }
        if (!ok) return 2;
    }
    keys_str(k); pad_str(pd);
    int n = snprintf(cmd, sizeof cmd, "\"%s%s\" \"ROM=%s\" HUD=MINI KEYS=%s PAD=%s PADBTN=%s", dir, game_name(), rom, k,
                     dev_opt[P.dev], pd);
    n += snprintf(cmd + n, sizeof cmd - n, " SCREEN=FULL");   /* zawsze pełny ekran (użytkownik 15.12.2026) */
    if (fps[P.speed]) n += snprintf(cmd + n, sizeof cmd - n, " FPS=%d", fps[P.speed]);
    n += snprintf(cmd + n, sizeof cmd - n, " SOUND=%s", sound_opt[P.sound]);
    if (P.diff) n += snprintf(cmd + n, sizeof cmd - n, " DIFFICULTY=%s", diff_opt[P.diff]);
    /* przełącznik testowy: ENV:AvPLaunchExtra = dodatkowe opcje (np. LOG=); po teście UnSetEnv */
    { char ex[200]; if (GetVar((STRPTR)"AvPLaunchExtra", (STRPTR)ex, sizeof ex, GVF_GLOBAL_ONLY) > 0)
        snprintf(cmd + n, sizeof cmd - n, " %s", ex); }
    return run_async(cmd);
}
static void show_pad_picture(void)
{
    char cmd[400], dir[256] = "", pic[300];
    prog_dir(dir, sizeof dir);
    snprintf(pic, sizeof pic, "%sdoc/AvP_pad_%s.iff", dir, T == txt_pl ? "pl" : "en");
    BPTR l = Lock((STRPTR)pic, ACCESS_READ);
    if (l) UnLock(l);
    snprintf(cmd, sizeof cmd, "SYS:Utilities/MultiView \"%s\"", pic);
    if (!l || !run_async(cmd)) {
        struct EasyStruct es = { sizeof(struct EasyStruct), 0, (UBYTE *)"Alien vs Predator", (UBYTE *)T[T_NOPIC], (UBYTE *)"OK" };
        EasyRequestArgs(win, &es, NULL, NULL);
    }
}

/* wartość znacznika z listy IDCMP_IDCMPUPDATE (bez utility.library) */
static ULONG tag_val(struct TagItem *t, Tag id, ULONG def)
{
    while (t) {
        if (t->ti_Tag == TAG_DONE) break;
        if (t->ti_Tag == TAG_MORE) { t = (struct TagItem *)t->ti_Data; continue; }
        if (t->ti_Tag == TAG_SKIP) { t += 1 + t->ti_Data; continue; }
        if (t->ti_Tag == id) return t->ti_Data;
        t++;
    }
    return def;
}

int main(void)
{
    IntuitionBase = (struct IntuitionBase *)OpenLibrary("intuition.library", 39);
    GfxBase = (struct GfxBase *)OpenLibrary("graphics.library", 39);
    GadToolsBase = OpenLibrary("gadtools.library", 39);
    LocaleBase = (struct LocaleBase *)OpenLibrary("locale.library", 38);
    LayersBase = OpenLibrary("layers.library", 39);
    if (!IntuitionBase || !GfxBase || !GadToolsBase || !LayersBase) goto out;
    if (LocaleBase) {
        struct Locale *loc = OpenLocale(NULL);
        if (loc) {
            const char *n = (const char *)loc->loc_LanguageName;
            if (n && (n[0] == 'p' || n[0] == 'P') && (n[1] == 'o' || n[1] == 'O')) { T = txt_pl; ACT = act_pl; }
            CloseLocale(loc);
        }
    }
    prefs_load();
    if (!open_window()) goto out;
    int done = 0;
    /* przełącznik testowy: ENV:AvPAutoPlay = od razu „Graj” (bez zapisu ustawień); po teście UnSetEnv AvPAutoPlay */
    { char ap[8]; if (GetVar((STRPTR)"AvPAutoPlay", (STRPTR)ap, sizeof ap, GVF_GLOBAL_ONLY) > 0 && run_game() == 1) done = game_started = 1; }
    while (!done) {
        ULONG got = Wait((1UL << win->UserPort->mp_SigBit) | SIGBREAKF_CTRL_C);
        if (got & SIGBREAKF_CTRL_C) break;
        struct IntuiMessage *m;
        int redo = 0, redraw = 0;                    /* gadżety od nowa (przewinięcie) / tylko rysunki */
        while ((m = GT_GetIMsg(win->UserPort))) {
            ULONG cls = m->Class; UWORD code = m->Code;
            int id = 0, mx = m->MouseX, my = m->MouseY;
            ULONG ptop = ~0UL;
            /* przed odpowiedzią: lista znaczników i gadżet należą do Intuition */
            if (cls == IDCMP_GADGETUP || cls == IDCMP_GADGETDOWN) id = ((struct Gadget *)m->IAddress)->GadgetID;
            else if (cls == IDCMP_IDCMPUPDATE) {
                id = (int)tag_val((struct TagItem *)m->IAddress, GA_ID, 0);
                ptop = tag_val((struct TagItem *)m->IAddress, PGA_Top, ~0UL);
            }
            GT_ReplyIMsg(m);
            if (cls == IDCMP_REFRESHWINDOW) {
                GT_BeginRefresh(win); GT_EndRefresh(win, TRUE);
                redraw = 1;                              /* rysunki poza odświeżaniem (obszar przycinania) */
            } else if (cls == IDCMP_NEWSIZE) {
                view_update(); redo = 1;
            } else if (cls == IDCMP_IDCMPUPDATE) {     /* suwaki i strzałki w ramce */
                int step = fh + 5;
                if (id == G_VPROP && ptop != ~0UL) redo |= scroll_to(ox, (int)ptop);
                else if (id == G_HPROP && ptop != ~0UL) redo |= scroll_to((int)ptop, oy);
                else if (id == G_UP) redo |= scroll_to(ox, oy - step);
                else if (id == G_DN) redo |= scroll_to(ox, oy + step);
                else if (id == G_LF) redo |= scroll_to(ox - 16, oy);
                else if (id == G_RT) redo |= scroll_to(ox + 16, oy);
            } else if (cls == IDCMP_RAWKEY && ((code & 0x7F) == 0x7A || (code & 0x7F) == 0x7B)) {
                /* kółko myszy (NM_WHEEL_UP / DOWN): trzy wiersze */
                if (!(code & 0x80)) redo |= scroll_to(ox, oy + ((code & 0x7F) == 0x7A ? -3 : 3) * (fh + 5));
            } else if (cls == IDCMP_MOUSEBUTTONS && code == SELECTDOWN) {
                /* kliknięcie w zakładkę (tylko w widocznym wnętrzu okna) */
                int cx = mx - bl + ox, cy = my - bt + oy;
                if (mx >= bl && mx < bl + vw && my >= bt && my < bt + vh && cy >= tab_y && cy < tab_y + tab_h)
                    for (int i = 0; i < 2; i++)
                        if (i != page && cx >= tab_x[i] && cx < tab_x[i] + tab_w[i]) {
                            wait_a = -1; wait_pad = 0;
                            page = i; redo = 1;
                        }
            } else if (cls == IDCMP_CLOSEWINDOW) done = 1;
            else if (cls == IDCMP_RAWKEY && wait_a >= 0 && !wait_pad && !(code & 0x80)) {
                UBYTE kc = (UBYTE)(code & 0x7F);
                int a = wait_a;
                wait_a = -1;
                if (!key_reserved(kc)) {
                    for (int o = 0; o < NA; o++) if (o != a && P.keys[o] == kc) P.keys[o] = P.keys[a];   /* zamiana */
                    P.keys[a] = kc;
                }
                show_fields();
            } else if (cls == IDCMP_RAWKEY && wait_a >= 0 && wait_pad && !(code & 0x80) && (code & 0x7F) == 0x45) {
                wait_cancel();
            } else if (cls == IDCMP_RAWKEY && wait_a < 0) {
                key_lamps((UBYTE)(code & 0x7F), !(code & 0x80));
                draw_lamps(0);
            } else if (cls == IDCMP_INTUITICKS && wait_a < 0) {
                poll_joy(); draw_lamps(0);
            } else if (cls == IDCMP_INTUITICKS && wait_pad && LowLevelBase) {
                ULONG st = ReadJoyPort(1);               /* przycisk pada: nowo wciśnięty */
                ULONG rise = st & ~pad_prev; pad_prev = st;
                for (int b = 0; b < 7; b++) if (rise & padbit[b]) {
                    int r = wait_a - A_FIRE;
                    for (int o = 0; o < 7; o++) if (o != r && P.pad[o] == b) P.pad[o] = P.pad[r];   /* zamiana */
                    P.pad[r] = (UBYTE)b;
                    wait_a = -1; wait_pad = 0;
                    show_fields();
                    break;
                }
            } else if (cls == IDCMP_GADGETUP || cls == IDCMP_GADGETDOWN) {
                if (0) ;
                else if (id == G_SPEED) P.speed = code;
                else if (id == G_SOUND) P.sound = code;
                else if (id == G_DIFF) P.diff = code;
                else if (id == G_DEV) { P.dev = code + 1; wait_cancel(); ports_setup(); show_fields(); draw_lamps(1); }
                else if (id == G_PADPIC) show_pad_picture();
                else if (id >= G_CHGK && id < G_CHGK + NA) {
                    wait_cancel();
                    wait_a = id - G_CHGK; wait_pad = 0;
                    show_fields();
                } else if (id >= G_CHGP && id < G_CHGP + NA && LowLevelBase) {
                    wait_cancel();
                    wait_a = id - G_CHGP; wait_pad = 1;
                    pad_prev = ReadJoyPort(1);
                    show_fields();
                } else if (id == G_DEFAULT) {
                    memcpy(P.keys, def_keys, NA); memcpy(P.pad, def_pad, 7);
                    wait_a = -1; wait_pad = 0;
                    show_fields();
                } else if (id == G_SAVE) prefs_save();
                else if (id == G_PLAY) {
                    prefs_save();
                    wait_a = -1; wait_pad = 0;
                    int ok = run_game();
                    if (ok == 1) game_started = 1;
                    if (ok != 1) {                        /* 0 nie ruszyła, 2 brak ROM-u */
                        char msg[160];
                        snprintf(msg, sizeof msg, T[T_NOGAME], game_name());
                        struct EasyStruct es = { sizeof(struct EasyStruct), 0, (UBYTE *)"Alien vs Predator",
                                                 (UBYTE *)(ok == 2 ? T[T_NOROM] : msg), (UBYTE *)"OK" };
                        EasyRequestArgs(win, &es, NULL, NULL);
                        ActivateWindow(win);
                        break;
                    }
                    done = 1;
                    break;
                } else if (id == G_QUIT) done = 1;
            }
        }
        /* przewinięcie / nowy rozmiar: raz po wszystkich zdarzeniach (przy przeciąganiu suwaka jest ich wiele) */
        if (!done && redo) { if (!rebuild()) done = 1; }
        else if (!done && redraw) { draw_frames(); draw_lamps(1); }
    }
out:
    close_window();
    if (LowLevelBase) {
        /* port z powrotem do systemu - ale nie, gdy gra już ruszyła: gra (proces obok) właśnie ustawia port na pad
         * CD32, a Reinitialize zamykającego się okna to cofało i gra czytała pad jak joystick (czasem, zależnie od
         * chwili; użytkownik 17.12.2026). Gra oddaje port sama przy wyjściu. */
        if (!game_started) SetJoyPortAttrs(1, SJA_Reinitialize, TRUE, TAG_DONE);
        CloseLibrary(LowLevelBase);
    }
    if (LayersBase) CloseLibrary(LayersBase);
    if (LocaleBase) CloseLibrary((struct Library *)LocaleBase);
    if (GadToolsBase) CloseLibrary(GadToolsBase);
    if (GfxBase) CloseLibrary((struct Library *)GfxBase);
    if (IntuitionBase) CloseLibrary((struct Library *)IntuitionBase);
    return 0;
}

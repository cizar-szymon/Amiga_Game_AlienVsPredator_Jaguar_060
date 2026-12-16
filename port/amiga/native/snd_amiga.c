/* snd_amiga.c - see snd_amiga.h.  Device code after the Mega Drive ports (Gunstar Heroes port/amiga/native/snd_paula.c):
 * Paula: audio.device only allocates and locks the 4 channels, then Paula's registers and an AUD0 interrupt handler
 * of our own; 14 bits = channel pairs 0+3 (left) and 1+2 (right), volume 64 and 1.  AHI: AHI_AllocAudio, two
 * channels with a ring of 16-bit mono sounds each, the next one queued from SoundFunc.
 * The process sleeps until a buffer has been taken and mixes the next ones (avp_snd_mix, 20774 Hz as the game's
 * DSP; Paula's period 171 gives 20742 Hz). */
#include <exec/exec.h>
#include <exec/memory.h>
#include <exec/interrupts.h>
#include <devices/audio.h>
#include <devices/ahi.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <hardware/custom.h>
#include <hardware/intbits.h>
#include <hardware/dmabits.h>
#include <utility/hooks.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/ahi.h>
#include <string.h>
#include "snd_amiga.h"
#include "../../src/avp_snd.h"
#include "../../src/jag_hw.h"

extern struct Custom custom;
extern u32 (*gpu_clock)(void);

#define BUFLEN 416               /* 20 ms at 20774 Hz, even */
#define PB_N   4

int snd_mode = 1, snd_gain = 256;
volatile int snd_paused;                  /* the bug report (F10): silence, the voices stand still */
ULONG snd_ur_at[16], snd_ur_n;            /* buffer number (20 ms each since the start) of the first underruns */
ULONG snd_stat_bufs, snd_stat_underrun, snd_stat_mix_ticks, snd_stat_peak, snd_stat_clip;
const char *snd_stat_out = "off";

static struct Task *volatile g_task;
static volatile int g_quit, g_state;         /* state: 0 starting, 1 running, -1 ended / failed */
static struct Task *g_parent;
static BYTE g_parent_sig = -1;
static s16 g_l[BUFLEN], g_r[BUFLEN];

static void mix(void)
{
    u32 t0 = gpu_clock ? gpu_clock() : 0;
    int i;
    if (snd_paused) { memset(g_l, 0, sizeof g_l); memset(g_r, 0, sizeof g_r); snd_stat_bufs++; return; }
    avp_snd_timer(jhw_jpit[0], jhw_jpit[1]);
    avp_snd_mix(g_l, g_r, BUFLEN);
    for (i = 0; i < BUFLEN; i++) {
        LONG a = ((LONG)g_l[i] * snd_gain) >> 8, b = ((LONG)g_r[i] * snd_gain) >> 8, m = a < 0 ? -a : a;
        if ((ULONG)m > snd_stat_peak) snd_stat_peak = (ULONG)m;
        if (a > 32767) { a = 32767; snd_stat_clip++; } else if (a < -32768) { a = -32768; snd_stat_clip++; }
        if (b > 32767) b = 32767; else if (b < -32768) b = -32768;
        g_l[i] = (s16)a; g_r[i] = (s16)b;
    }
    if (gpu_clock) snd_stat_mix_ticks += gpu_clock() - t0;
    snd_stat_bufs++;
}

/* ---- Paula ------------------------------------------------------------------------------ */
enum { PB_EMPTY = 0, PB_FILLED = 1, PB_BUSY = 2 };
static BYTE *pb_buf[PB_N][4], *pb_silence;       /* per buffer: left hi, left lo, right hi, right lo */
static volatile UBYTE pb_state[PB_N];
static volatile int pb_playing = -1, pb_queued = -1, pb_last = PB_N - 1;
static int pb_fill_next;
static UWORD pb_per = 171;
static struct Interrupt pb_int, *pb_old_int;
static struct MsgPort *pd_port;
static struct IOAudio *pd_req;
static int pd_open, pb_int_set;
static UBYTE pd_mask[1] = { 0x0F };
static volatile ULONG g_wake_mask;
static volatile int g_mixing;                    /* the sound process is mixing */
ULONG snd_stat_irq_mix;                          /* buffers mixed in the interrupt (the process got no time) */

static void pb_set_ch(int c, BYTE *p, UWORD vol)
{
    custom.aud[c].ac_ptr = (UWORD *)p; custom.aud[c].ac_len = BUFLEN / 2;
    custom.aud[c].ac_per = pb_per;     custom.aud[c].ac_vol = vol;
}
static void pb_set_slot(int n)
{
    int c;
    if (n < 0) { for (c = 0; c < 4; c++) pb_set_ch(c, pb_silence, 0); return; }
    pb_set_ch(0, pb_buf[n][0], 64); pb_set_ch(3, pb_buf[n][1], 1);
    pb_set_ch(1, pb_buf[n][2], 64); pb_set_ch(2, pb_buf[n][3], 1);
}
static void paula_fill(int k);
/* AUD0 interrupt: Paula has taken the queued buffer's pointer, give it the next one */
static void pb_handler(void)
{
    int n;
    custom.intreq = INTF_AUD0;
    if (g_task) Signal(g_task, g_wake_mask);
    if (pb_playing >= 0) pb_state[pb_playing] = PB_EMPTY;
    pb_playing = pb_queued;
    n = (pb_last + 1) % PB_N;
    if (pb_state[n] == PB_EMPTY && !g_mixing && g_task && n == pb_fill_next) {
        /* the process has had no time (the game in a long exception: loading, the title picture): mix here */
        paula_fill(n); pb_fill_next = (n + 1) % PB_N; snd_stat_irq_mix++;
    }
    if (pb_state[n] == PB_FILLED) { pb_state[n] = PB_BUSY; pb_set_slot(n); pb_queued = n; pb_last = n; }
    else { pb_set_slot(-1); pb_queued = -1; snd_stat_underrun++; if (snd_ur_n < 16) snd_ur_at[snd_ur_n++] = snd_stat_bufs; }
}
/* BeginIO (amiga.lib is not linked: it shadows libnix) */
static void begin_io(struct IORequest *io)
{
    register struct IORequest *a1 __asm("a1") = io;
    register struct Device *a6 __asm("a6") = io->io_Device;
    __asm volatile ("jsr %%a6@(-30)" : : "r"(a1), "r"(a6) : "d0", "d1", "a0", "memory");
}
static void paula_close(void)
{
    int b, c;
    if (pb_int_set) {
        custom.intena = INTF_AUD0 | INTF_AUD1 | INTF_AUD2 | INTF_AUD3;
        custom.dmacon = DMAF_AUDIO;
        custom.intreq = INTF_AUD0 | INTF_AUD1 | INTF_AUD2 | INTF_AUD3;
        for (c = 0; c < 4; c++) custom.aud[c].ac_vol = 0;
        SetIntVector(INTB_AUD0, pb_old_int);
        pb_int_set = 0;
    }
    if (pd_open) { CloseDevice((struct IORequest *)pd_req); pd_open = 0; }
    if (pd_req) { DeleteIORequest((struct IORequest *)pd_req); pd_req = NULL; }
    if (pd_port) { DeleteMsgPort(pd_port); pd_port = NULL; }
    for (b = 0; b < PB_N; b++) for (c = 0; c < 4; c++) if (pb_buf[b][c]) { FreeMem(pb_buf[b][c], BUFLEN); pb_buf[b][c] = NULL; }
    if (pb_silence) { FreeMem(pb_silence, BUFLEN); pb_silence = NULL; }
}
static int paula_open(void)
{
    int b, c;
    pd_port = CreateMsgPort();
    pd_req = pd_port ? (struct IOAudio *)CreateIORequest(pd_port, sizeof(struct IOAudio)) : NULL;
    if (!pd_req) return 0;
    pd_req->ioa_Request.io_Message.mn_Node.ln_Pri = 10;
    pd_req->ioa_AllocKey = 0;
    pd_req->ioa_Data = pd_mask;
    pd_req->ioa_Length = 1;
    if (OpenDevice((STRPTR)AUDIONAME, 0, (struct IORequest *)pd_req, 0)) return 0;
    pd_open = 1;
    pd_req->ioa_Request.io_Command = ADCMD_LOCK;
    pd_req->ioa_Request.io_Flags = IOF_QUICK;
    begin_io((struct IORequest *)pd_req);
    if (!(pb_silence = AllocMem(BUFLEN, MEMF_CHIP | MEMF_CLEAR))) return 0;
    for (b = 0; b < PB_N; b++) {
        for (c = 0; c < 4; c++) if (!(pb_buf[b][c] = AllocMem(BUFLEN, MEMF_CHIP | MEMF_CLEAR))) return 0;
        pb_state[b] = PB_FILLED;                 /* silence to start with */
    }
    pb_playing = pb_queued = -1; pb_last = PB_N - 1; pb_fill_next = 0;
    custom.intena = INTF_AUD0 | INTF_AUD1 | INTF_AUD2 | INTF_AUD3;
    custom.intreq = INTF_AUD0 | INTF_AUD1 | INTF_AUD2 | INTF_AUD3;
    custom.adkcon = 0x00FF;
    custom.dmacon = DMAF_AUDIO;
    pb_int.is_Node.ln_Type = NT_INTERRUPT;
    pb_int.is_Node.ln_Pri = 0;
    pb_int.is_Node.ln_Name = (char *)"AvPJaguar Paula";
    pb_int.is_Data = NULL;
    pb_int.is_Code = (void (*)())pb_handler;
    pb_old_int = SetIntVector(INTB_AUD0, &pb_int);
    pb_int_set = 1;
    for (c = 0; c < 4; c++) pb_set_ch(c, pb_silence, 0);
    Disable();
    custom.intena = INTF_SETCLR | INTF_AUD0;
    custom.dmacon = DMAF_SETCLR | DMAF_AUDIO;
    pb_handler();
    Enable();
    return 1;
}
static void paula_fill(int k)
{
    int n, c;
    {
        static ULONG stage[4][BUFLEN / 4];       /* built in Fast RAM, copied to Chip RAM by long words */
        BYTE *lh = (BYTE *)stage[0], *ll = (BYTE *)stage[1], *rh = (BYTE *)stage[2], *rl = (BYTE *)stage[3];
        u32 t0;
        mix();
        t0 = gpu_clock ? gpu_clock() : 0;
        for (n = 0; n < BUFLEN; n++) {           /* 16 bits -> 8 high (volume 64) + 6 low (volume 1) */
            lh[n] = (BYTE)(g_l[n] >> 8); ll[n] = (BYTE)((g_l[n] >> 2) & 0x3F);
            rh[n] = (BYTE)(g_r[n] >> 8); rl[n] = (BYTE)((g_r[n] >> 2) & 0x3F);
        }
        for (c = 0; c < 4; c++) { ULONG *d = (ULONG *)pb_buf[k][c]; const ULONG *q = stage[c]; for (n = 0; n < BUFLEN / 4; n++) d[n] = q[n]; }
        if (gpu_clock) snd_stat_mix_ticks += gpu_clock() - t0;
        pb_state[k] = PB_FILLED;
    }
}
static void paula_tick(void)
{
    int k, i;
    g_mixing = 1;                                /* the interrupt does not mix meanwhile */
    k = pb_fill_next;
    for (i = 0; i < PB_N && pb_state[k] == PB_EMPTY; i++) { paula_fill(k); k = (k + 1) % PB_N; }
    pb_fill_next = k;
    g_mixing = 0;
}

/* ---- AHI -------------------------------------------------------------------------------- */
struct Library *AHIBase;
#define AHI_RING 8
#define AHI_AHEAD 4              /* sounds mixed ahead of the playing one (80 ms, as Paula's 4 buffers) */
static struct MsgPort *ahi_port;
static struct AHIRequest *ahi_io;
static struct AHIAudioCtrl *ahi_ac;
static WORD *ahi_buf[2 * AHI_RING];
static BYTE ahi_sig = -1;
static volatile UWORD ahi_pos[2];
static volatile ULONG ahi_started;
static volatile ULONG ahi_filled;
static int ahi_playing, ahi_dev;
static struct Hook ahi_hook;

static void ahi_fill(int s);
static ULONG ahi_sound_func(struct Hook *hook __asm("a0"), struct AHIAudioCtrl *ac __asm("a2"), struct AHISoundMessage *msg __asm("a1"))
{
    UWORD ch = msg->ahism_Channel, pos;
    (void)hook;
    if (ch > 1) return 0;
    pos = (UWORD)((ahi_pos[ch] + 1) % AHI_RING);
    ahi_pos[ch] = pos;
    AHI_SetSound(ch, (UWORD)(ch * AHI_RING + (pos + 1) % AHI_RING), 0, 0, ac, 0);
    if (ch == 0) {
        ahi_started++;
        if (g_task) Signal(g_task, 1UL << ahi_sig);
        if (!g_mixing && ahi_filled < ahi_started + 2) {   /* the process has had no time: mix the next one here */
            ahi_fill((int)(ahi_filled % AHI_RING)); ahi_filled++; snd_stat_irq_mix++;
        }
    }
    return 0;
}
static void ahi_fill(int s)
{
    mix();
    memcpy(ahi_buf[s], g_l, BUFLEN * 2); memcpy(ahi_buf[AHI_RING + s], g_r, BUFLEN * 2);
}
static void ahi_close(void)
{
    int b;
    if (ahi_ac) { if (ahi_playing) AHI_ControlAudio(ahi_ac, AHIC_Play, FALSE, TAG_DONE); AHI_FreeAudio(ahi_ac); ahi_ac = NULL; }
    ahi_playing = 0;
    for (b = 0; b < 2 * AHI_RING; b++) if (ahi_buf[b]) { FreeMem(ahi_buf[b], BUFLEN * 2); ahi_buf[b] = NULL; }
    if (ahi_io) { if (ahi_dev) CloseDevice((struct IORequest *)ahi_io); DeleteIORequest((struct IORequest *)ahi_io); ahi_io = NULL; ahi_dev = 0; }
    AHIBase = NULL;
    if (ahi_port) { DeleteMsgPort(ahi_port); ahi_port = NULL; }
    if (ahi_sig >= 0) { FreeSignal(ahi_sig); ahi_sig = -1; }
}
static int ahi_open(void)
{
    int b;
    ahi_sig = AllocSignal(-1);
    ahi_port = CreateMsgPort();
    if (ahi_sig < 0 || !ahi_port) return 0;
    if (!(ahi_io = (struct AHIRequest *)CreateIORequest(ahi_port, sizeof(struct AHIRequest)))) return 0;
    ahi_io->ahir_Version = 4;
    if (OpenDevice((STRPTR)AHINAME, AHI_NO_UNIT, (struct IORequest *)ahi_io, 0)) return 0;
    ahi_dev = 1;
    AHIBase = (struct Library *)ahi_io->ahir_Std.io_Device;
    for (b = 0; b < 2 * AHI_RING; b++) if (!(ahi_buf[b] = AllocMem(BUFLEN * 2, MEMF_PUBLIC | MEMF_CLEAR))) return 0;
    ahi_hook.h_Entry = (HOOKFUNC)ahi_sound_func;
    ahi_hook.h_SubEntry = NULL;
    ahi_hook.h_Data = NULL;
    ahi_ac = AHI_AllocAudio(AHIA_AudioID, AHI_DEFAULT_ID, AHIA_MixFreq, AHI_DEFAULT_FREQ, AHIA_Channels, 2,
                            AHIA_Sounds, 2 * AHI_RING, AHIA_SoundFunc, (ULONG)&ahi_hook, TAG_DONE);
    if (!ahi_ac) return 0;
    for (b = 0; b < 2 * AHI_RING; b++) {
        struct AHISampleInfo info;
        info.ahisi_Type = AHIST_M16S; info.ahisi_Address = ahi_buf[b]; info.ahisi_Length = BUFLEN;
        if (AHI_LoadSound((UWORD)b, AHIST_DYNAMICSAMPLE, &info, ahi_ac) != AHIE_OK) return 0;
    }
    for (b = 0; b < AHI_AHEAD; b++) ahi_fill(b);
    ahi_filled = AHI_AHEAD;
    ahi_pos[0] = ahi_pos[1] = AHI_RING - 1;
    ahi_started = 0;
    if (AHI_ControlAudio(ahi_ac, AHIC_Play, TRUE, TAG_DONE) != AHIE_OK) return 0;
    ahi_playing = 1;
    AHI_Play(ahi_ac,
             AHIP_BeginChannel, 0UL, AHIP_Freq, (ULONG)AVP_SND_RATE, AHIP_Vol, 0x10000UL, AHIP_Pan, 0UL,
             AHIP_Sound, 0UL, AHIP_EndChannel, 0UL,
             AHIP_BeginChannel, 1UL, AHIP_Freq, (ULONG)AVP_SND_RATE, AHIP_Vol, 0x10000UL, AHIP_Pan, 0x10000UL,
             AHIP_Sound, (ULONG)AHI_RING, AHIP_EndChannel, 0UL,
             TAG_DONE);
    return 1;
}
static void ahi_tick(void)
{
    ULONG want;
    g_mixing = 1;
    want = ahi_started + AHI_AHEAD;
    if (ahi_started + 2 > ahi_filled) snd_stat_underrun++;       /* the sound queued after the playing one was not ready */
    while (ahi_filled < want) { ahi_fill((int)(ahi_filled % AHI_RING)); ahi_filled++; }
    g_mixing = 0;
}

/* ---- the process ------------------------------------------------------------------------ */
static void snd_entry(void)
{
    BYTE sig = AllocSignal(-1);
    int out = 0;
    g_task = FindTask(NULL);
    g_wake_mask = sig >= 0 ? 1UL << sig : 0;
    if (sig >= 0) {
        if (snd_mode == 2) { if (ahi_open()) out = 2; else ahi_close(); }
        if (!out) { if (paula_open()) out = 1; else paula_close(); }
    }
    snd_stat_out = out == 2 ? "AHI" : out == 1 ? (snd_mode == 2 ? "Paula (no AHI)" : "Paula") : "none (cannot open)";
    g_state = out ? 1 : -1;
    Signal(g_parent, 1UL << g_parent_sig);
    while (out && !g_quit) {
        Wait(g_wake_mask | (ahi_sig >= 0 ? 1UL << ahi_sig : 0) | SIGBREAKF_CTRL_C);
        if (g_quit) break;
        if (out == 2) ahi_tick(); else paula_tick();
    }
    if (out == 2) ahi_close(); else if (out == 1) paula_close();
    Forbid();
    g_task = NULL;
    if (sig >= 0) FreeSignal(sig);
    g_state = -1;
    Signal(g_parent, 1UL << g_parent_sig);
}

int snd_start(void)
{
    if (!snd_mode) return 0;
    g_parent = FindTask(NULL);
    g_parent_sig = AllocSignal(-1);
    if (g_parent_sig < 0) return 0;
    g_quit = 0; g_state = 0;
    if (!CreateNewProcTags(NP_Entry, (ULONG)snd_entry, NP_Name, (ULONG)"avp-sound", NP_StackSize, 16000, NP_Priority, 5, TAG_DONE)) {
        FreeSignal(g_parent_sig); g_parent_sig = -1; g_state = -1;
        return 0;
    }
    while (!g_state) Wait(1UL << g_parent_sig);
    return g_state > 0;
}

void snd_stop(void)
{
    if (g_parent_sig < 0) return;
    g_quit = 1;
    while (g_state > 0) {
        Forbid(); if (g_task) Signal(g_task, SIGBREAKF_CTRL_C); Permit();
        Wait(1UL << g_parent_sig);
    }
    FreeSignal(g_parent_sig); g_parent_sig = -1;
}

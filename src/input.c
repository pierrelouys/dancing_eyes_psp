/* input.c - arcade inputs.  The sound CPU (not emulated) keeps the coin counters in shared RAM; the game's COIN_MGR task (0x8005773c) reads
 * the 16-bit counters at 0x1fa0bd1e (coin slot 1) and 0x1fa0bd20 (coin slot 2) every frame and credits the difference to the last value it saw.
 * SELECT = insert coin: one press adds 1 to the slot-1 counter.
 * START during a game opens the pause menu (pause.c) and is kept from the game; elsewhere it is the cabinet's START. */
#include <pspctrl.h>
#include "input.h"
#include "devices.h"
#include "pause.h"
#include "de_log.h"
#ifdef DE_PROF
#include <pspiofilemgr.h>
#include <pspprof.h>
#include <stdio.h>

/* L+R: first press restarts the profile (drops boot and menus), second press writes gmon.out; run.sh picks it up.
 * The game never returns through atexit, so the file has to be written from here. */
static void prof_toggle(void)
{
    static int capturing;
    capturing ^= 1;
    if (capturing) { gprof_start(); printf("[gprof] capture started\n"); return; }
    SceIoStat st;
    sceIoRemove("gmon.tmp");
    gprof_stop("gmon.tmp", 1);
    if (sceIoGetstat("gmon.tmp", &st) < 0) { printf("[gprof] nothing written: the profiler did not start (out of heap?)\n"); return; }
    sceIoRemove("gmon.out");
    sceIoRename("gmon.tmp", "gmon.out");        /* appears complete or not at all */
    printf("[gprof] gmon.out written\n");
}
#endif

#define COIN1_COUNTER 0x1fa0bd1eu
#define PLAYER1_INPUT 0x1fa0bd02u
static unsigned g_prev_buttons;
int g_view_zoom;    /* girl viewing: -1 Square (in), +1 Cross (out), 0 neither.  Read by view_zoom_hook */
static uint16_t g_coin1;
static int g_start_taken;       /* the START being held opened the pause menu */

void input_resync(void)
{
    SceCtrlData pad;
    if (sceCtrlPeekBufferPositive(&pad, 1) >= 1) g_prev_buttons = pad.Buttons;
    g_start_taken = 0;
}

void input_init(void)
{
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    g_coin1 = (uint16_t)device_shared_read16(COIN1_COUNTER);
}

void input_vblank(void)
{
    SceCtrlData pad;
    if (sceCtrlPeekBufferPositive(&pad, 1) < 1) return;
    /* Mailbox word 0x1fa0bd02, active high.  Decoded by the game's pad routine (0x80011d88): bits 8..11 go through the bit-reversal table
       0x80083d30 into the PSX pad word's d-pad bits (0x0800 -> pad UP 0x1000, 0x0100 -> RIGHT 0x2000, 0x0400 -> DOWN 0x4000, 0x0200 -> LEFT 0x8000);
       of the rest only 0x1000 (-> pad 0x0080, the action button) and 0x8000 (-> pad 0x0800, START) are decoded (mask 0x9000, table 0x80083d50). */
    uint32_t mail = 0;
    if (pad.Buttons & PSP_CTRL_UP)    mail |= 0x0800;
    if (pad.Buttons & PSP_CTRL_RIGHT) mail |= 0x0100;
    if (pad.Buttons & PSP_CTRL_DOWN)  mail |= 0x0400;
    if (pad.Buttons & PSP_CTRL_LEFT)  mail |= 0x0200;
    /* analog stick as the cabinet's 8-way lever: centre 128, dead zone +-50 per axis */
    if (pad.Ly < 78)  mail |= 0x0800;
    if (pad.Lx > 178) mail |= 0x0100;
    if (pad.Ly > 178) mail |= 0x0400;
    if (pad.Lx < 78)  mail |= 0x0200;
    if ((mail & 0x0c00) == 0x0c00) mail &= ~0x0c00u;     /* d-pad against stick: a lever cannot be both ways */
    if ((mail & 0x0300) == 0x0300) mail &= ~0x0300u;
    if (pad.Buttons & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE | PSP_CTRL_SQUARE | PSP_CTRL_TRIANGLE)) mail |= 0x1000;
    g_view_zoom = !!(pad.Buttons & PSP_CTRL_CROSS) - !!(pad.Buttons & PSP_CTRL_SQUARE);
    const unsigned down = pad.Buttons & ~g_prev_buttons;
    if ((down & PSP_CTRL_START) && pause_request()) g_start_taken = 1;
    if (!(pad.Buttons & PSP_CTRL_START)) g_start_taken = 0;
    else if (!g_start_taken) mail |= 0x8000;
    device_shared_write16(PLAYER1_INPUT, mail);
    g_prev_buttons = pad.Buttons;
#ifdef DE_PROF
    const unsigned lr = PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER;
    if ((pad.Buttons & lr) == lr && (down & lr)) prof_toggle();
#endif
    if (down & PSP_CTRL_SELECT) {
        g_coin1++;
        device_shared_write16(COIN1_COUNTER, g_coin1);
        de_log("[input] SELECT: coin 1 inserted (counter %u)", (unsigned)g_coin1);
    }
}

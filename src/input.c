/* input.c - arcade inputs.  The sound CPU (not emulated) keeps the coin counters in shared RAM; the game's COIN_MGR task (0x8005773c) reads
 * the 16-bit counters at 0x1fa0bd1e (coin slot 1) and 0x1fa0bd20 (coin slot 2) every frame and credits the difference to the last value it saw.
 * SELECT = insert coin: one press adds 1 to the slot-1 counter. */
#include <pspctrl.h>
#include "input.h"
#include "devices.h"
#include "de_log.h"

#define COIN1_COUNTER 0x1fa0bd1eu
#define PLAYER1_INPUT 0x1fa0bd02u
static unsigned g_prev_buttons;
static uint16_t g_coin1;

void input_init(void)
{
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_DIGITAL);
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
    if (pad.Buttons & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE | PSP_CTRL_SQUARE | PSP_CTRL_TRIANGLE)) mail |= 0x1000;
    if (pad.Buttons & PSP_CTRL_START) mail |= 0x8000;
    const unsigned down = pad.Buttons & ~g_prev_buttons;
    device_shared_write16(PLAYER1_INPUT, mail);
    g_prev_buttons = pad.Buttons;
    if (down & PSP_CTRL_SELECT) {
        g_coin1++;
        device_shared_write16(COIN1_COUNTER, g_coin1);
        de_log("[input] SELECT: coin 1 inserted (counter %u)", (unsigned)g_coin1);
    }
}

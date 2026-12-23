/* pause.c - pause menu, drawn with the game's own fonts.
 *
 * When: only while a player's game is being played.  That is the task the game calls "GAME" (handler 0x8001c204; created only by SEQUENCE
 * when a credit is started, never by the attract demo), in states 2..9 of its state word at task+0x2c (stage load, play, death, clear).
 * EXIT GAME goes back to the title / attract loop, not to the XMB (HOME does that).
 * Everywhere else START stays the game's: title, attract, the between-stage picture it skips (state 10), continue (11), game over,
 * name entry and ending (12 and up).  The handler's entry is patched to report the task (guest_call.S pause_game_task_hook).
 *
 * How: the game thread stops right after a present, so the whole machine stands still.  The sound thread outputs silence without
 * ticking the sequencer or the SAS voices, and the root counters are moved on by the time spent here.
 *
 * Font: dc1vera TIM 0 (256x256, 4bpp), the first entry of the flash ROM's image bank; the big 16x16 glyphs the game's text routine
 * (0x80065c98) draws in colour 9.  Not the small 8x8 font: its Y is all but a V. */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <string.h>
#include "pause.h"
#include "history.h"
#include "gpu.h"
#include "input.h"
#include "devices.h"
#include "sound.h"
#include "loader.h"
#include "perf.h"
#include "de_log.h"

#define STATE_FIRST 2
#define STATE_LAST  9
#define BRIGHT      0xffffffffu
#define DIMMED      0xff707070u

volatile uint32_t g_pause_game_task;     /* set by the GAME handler's entry hook each time it runs */
volatile int g_pause_open;
volatile int g_exit_to_title;            /* set by EXIT GAME, taken by the SEQUENCE handler's entry hook */
static int g_playable, g_asked, g_idle_frames;
static const uint16_t *g_font, *g_clut;  /* in VRAM, past the frozen frame */

int pause_request(void)
{
    if (!g_playable) return 0;
    g_asked = 1;
    return 1;
}

static int font_load(void)
{
    if (g_font) return 1;
    const uint8_t *bank = loader_map()->flash;           /* u32 count, u32 offset[count], TIMs */
    uint32_t off, clut_len;
    memcpy(&off, bank + 4, 4);
    if (off >= 0x70000u) return 0;
    const uint8_t *tim = bank + off;
    if (tim[0] != 0x10 || tim[4] != 0x08) return 0;      /* TIM, 4bpp with palette */
    memcpy(&clut_len, tim + 8, 4);
    const uint8_t *pal = tim + 20, *img = tim + 8 + clut_len;
    uint16_t w, h;
    memcpy(&w, img + 8, 2); memcpy(&h, img + 10, 2);
    if (w != 64 || h != 256) return 0;
    uint16_t *font = gpu_ge_overlay_vram();
    uint16_t *clut = font + 256 * 256 / 4;
    memcpy(font, img + 12, 256 * 256 / 2);
    for (int i = 0; i < 16; i++) {                       /* console: 0x0000 is transparent, everything else opaque */
        uint16_t c;
        memcpy(&c, pal + i * 2, 2);
        clut[i] = c ? (uint16_t)(c | 0x8000u) : 0;
    }
    g_font = font; g_clut = clut;
    return 1;
}

typedef struct { uint16_t u, v; uint32_t color; int16_t x, y, z, pad; } Vertex;
#define VTYPE2D (GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D)

static void sprite(Vertex *o, int u, int v, int size, int x, int y, int cell, uint32_t color)
{
    o[0] = (Vertex){ (uint16_t)u, (uint16_t)v, color, (int16_t)x, (int16_t)y, 0, 0 };
    o[1] = (Vertex){ (uint16_t)(u + size), (uint16_t)(v + size), color, (int16_t)(x + cell), (int16_t)(y + cell), 0, 0 };
}

/* big font; capitals, digits and punctuation.  color multiplies the glyph */
static void text(int x, int y, int scale, uint32_t color, const char *s)
{
    const int cell = 16 * scale, n = (int)strlen(s);
    Vertex *o = sceGuGetMemory(n * 2 * (int)sizeof *o);
    for (int i = 0; i < n; i++) {
        const int a = (unsigned char)s[i];
        sprite(o + i * 2, (a & 15) * 16, 96 + (a >> 4) * 16, 16, x + i * cell, y, cell, color);
    }
    sceGuDrawArray(GU_SPRITES, VTYPE2D, n * 2, 0, o);
}
static void text_centred(int y, int scale, const char *s) { text((480 - (int)strlen(s) * 16 * scale) / 2, y, scale, BRIGHT, s); }

static void draw_menu(const char *title, const char *const *item, int count, int selected)
{
    gpu_ge_overlay_open();
    sceGuDisable(GU_DEPTH_TEST); sceGuDisable(GU_TEXTURE_2D); sceGuDisable(GU_ALPHA_TEST);
    sceGuScissor(0, 0, 480, 272);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    Vertex *dim = sceGuGetMemory(2 * (int)sizeof *dim);
    sprite(dim, 0, 0, 0, 0, 0, 0, 0xa0000000u);
    dim[1].x = 480; dim[1].y = 272;
    sceGuDrawArray(GU_SPRITES, VTYPE2D, 2, 0, dim);
    sceGuDisable(GU_BLEND);

    sceGuEnable(GU_TEXTURE_2D); sceGuEnable(GU_ALPHA_TEST);
    sceGuTexMode(GU_PSM_T4, 0, 0, 0);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);              /* the menu is drawn 1:1 or 2:1: keep it sharp */
    sceGuAlphaFunc(GU_GREATER, 0, 0xff);
    sceGuTexImage(0, 256, 256, 256, g_font);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuClutMode(GU_PSM_5551, 0, 0xff, 0);
    sceGuClutLoad(2, g_clut);
    sceGuTexFlush();

    text_centred(64, 2, title);
    for (int i = 0; i < count; i++) {
        const int y = 140 + i * 28, x = (480 - (int)strlen(item[i]) * 16) / 2;
        if (i == selected) text(x - 32, y, 1, BRIGHT, ">");
        text(x, y, 1, i == selected ? BRIGHT : DIMMED, item[i]);
    }
    gpu_ge_overlay_show();
}

static unsigned buttons(void)
{
    SceCtrlData pad;
    if (sceCtrlPeekBufferPositive(&pad, 1) < 1) return 0;
    unsigned b = pad.Buttons;
    if (pad.Ly < 78) b |= PSP_CTRL_UP;
    if (pad.Ly > 178) b |= PSP_CTRL_DOWN;
    return b;
}

static void menu_run(void)
{
    static const char *const exit_items[2] = { "NO", "YES" };
    if (!font_load()) { de_log("[pause] the font TIM is not where it should be in the flash ROM: no pause menu"); return; }
    g_pause_open = 1;
    const uint32_t t0 = sceKernelGetSystemTimeLow();
    sound_pause(1);
    gpu_ge_overlay_begin();

    int confirm = 0, selected = 0, redraw = 1;
    unsigned prev = buttons();
    for (;;) {
        const char *const main_items[4] = { "RESUME", gpu_ge_linear ? "FILTER: BILINEAR" : "FILTER: NEAREST", "HISTORY", "EXIT GAME" };
        const int count = confirm ? 2 : 4;
        if (redraw) { draw_menu(confirm ? "EXIT GAME?" : "PAUSE", confirm ? exit_items : main_items, count, selected); redraw = 0; }
        sceDisplayWaitVblankStart();
        const unsigned now = buttons(), down = now & ~prev;
        prev = now;
        if (down & (PSP_CTRL_UP | PSP_CTRL_DOWN)) { selected = (selected + (down & PSP_CTRL_UP ? count - 1 : 1)) % count; redraw = 1; }
        else if (!confirm && selected == 1 && (down & (PSP_CTRL_LEFT | PSP_CTRL_RIGHT | PSP_CTRL_CROSS))) { gpu_ge_linear ^= 1; redraw = 1; }
        else if (down & PSP_CTRL_START) break;
        else if (down & PSP_CTRL_CIRCLE) { if (!confirm) break; confirm = 0; selected = 3; redraw = 1; }
        else if (down & PSP_CTRL_CROSS) {
            if (!confirm && selected == 2) { history_run(); prev = buttons(); redraw = 1; }
            else if (!confirm) { if (!selected) break; confirm = 1; selected = 0; redraw = 1; }
            else if (!selected) { confirm = 0; selected = 3; redraw = 1; }
            else { de_log("[pause] exit game: back to the title"); g_exit_to_title = 1; break; }
        }
    }
    /* the game must not see the press that closed the menu */
    while (buttons() & (PSP_CTRL_START | PSP_CTRL_CROSS | PSP_CTRL_CIRCLE)) sceDisplayWaitVblankStart();

    gpu_ge_overlay_end();
    input_resync();
    const uint32_t us = sceKernelGetSystemTimeLow() - t0;
    devices_skip_time(us);
    perf_skip_gap();
    sound_pause(0);
    g_pause_open = 0;
}

/* Called from sequence_task_hook, before the SEQUENCE task runs; the hook has already killed its child tasks (the running game).
 * The rest is what the SEQUENCE creator (0x8005d788) and its own "no players left" path do: state 0, no players. */
void pause_reset_to_title(uint32_t task)
{
    volatile uint32_t *t = (volatile uint32_t *)(uintptr_t)task;
    uint8_t *ram = loader_map()->ram;
    t[0x30 / 4] = 0; t[0x34 / 4] = 0;                          /* state, counter */
    *(volatile uint32_t *)(ram + 0x21fcd4) = 0;                /* player 1 / 2 playing */
    *(volatile uint32_t *)(ram + 0x21fcd8) = 0;
    *(volatile uint32_t *)(ram + 0x2b51d4) = 0;
    *(volatile uint32_t *)(ram + 0x2b51e4) = 0;
    *(volatile uint16_t *)(ram + 0x2b53bc) = 0;
    *(volatile uint32_t *)(ram + 0x2b53ac) = 1;
    sound_stop_all();                                      /* the killed tasks cannot stop their own music */
    g_playable = 0;
    g_exit_to_title = 0;
}

void pause_frame(void)
{
    const uint32_t task = g_pause_game_task;
    g_pause_game_task = 0;
    if (task) {
        const int state = *(volatile const int16_t *)(uintptr_t)(task + 0x2c);
        g_playable = state >= STATE_FIRST && state <= STATE_LAST;
        g_idle_frames = 0;
    } else if (++g_idle_frames > 2) g_playable = 0;      /* the task is gone (or not run for a few frames) */
    const int asked = g_asked;
    g_asked = 0;
    if (asked && g_playable) menu_run();
}

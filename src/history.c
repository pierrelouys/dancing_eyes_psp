/* history.c - the pause menu's HISTORY page.  The text is src/history.txt, embedded by the Makefile (xxd -i) and drawn with intraFont
 * (psp-packages libintrafont) using the PSP's own Latin font.  "published N years ago" is worked out from the PSP's clock.
 * The font is loaded when the page opens and freed when it closes: the C heap is small (main.c). */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <psprtc.h>
#include <stdio.h>
#include <string.h>
#include <intraFont.h>
#include "history.h"
#include "font_fallback.h"
#include "gpu.h"
#include "de_log.h"

#define FONT_PATH   "flash0:/font/ltn0.pgf"
#define RELEASE_YEAR 1996
#define TEXT_SIZE   0.7f
#define TEXT_X      20
#define TEXT_W      440.0f
#define LINE_H      15
#define VIEW_TOP    30
#define VIEW_BOTTOM 248
#define MAX_LINES   256
#define WHITE       0xffffffffu
#define GREY        0xffa0a0a0u

extern unsigned char history_txt[];
extern unsigned int history_txt_len;

static char g_store[8192];              /* the wrapped lines, each NUL-terminated */
static const char *g_line[MAX_LINES];
static int g_lines;
static size_t g_used;

static void add_line(const char *s)
{
    const size_t n = strlen(s) + 1;
    if (g_lines >= MAX_LINES || g_used + n > sizeof g_store) return;
    memcpy(g_store + g_used, s, n);
    g_line[g_lines++] = g_store + g_used;
    g_used += n;
}

/* font == NULL means the sceLibFont fallback is in use */
static void text(intraFont *font, float x, float y, float size, uint32_t color, int align, const char *s)
{
    if (font) {
        intraFontSetStyle(font, size, color, 0, 0.0f, align);
        intraFontPrint(font, x, y, s);
    } else {
        if (align == INTRAFONT_ALIGN_CENTER) x -= font_fallback_width(s, size) / 2.0f;
        font_fallback_print(x, y, size, color, s);
    }
}

/* greedy word wrap to TEXT_W; breaks only at spaces, so UTF-8 sequences stay whole */
static void wrap(intraFont *font, const char *s)
{
    char line[512] = "", trial[512];
    while (*s) {
        const size_t word = strcspn(s, " ");
        snprintf(trial, sizeof trial, "%s%s%.*s", line, line[0] ? " " : "", (int)word, s);
        if (line[0] && (font ? intraFontMeasureText(font, trial) : font_fallback_width(trial, TEXT_SIZE)) > TEXT_W) {
            add_line(line);
            snprintf(line, sizeof line, "%.*s", (int)word, s);
        } else {
            strcpy(line, trial);
        }
        s += word;
        while (*s == ' ') s++;
    }
    add_line(line);                     /* an empty source line stays an empty line */
}

static void layout(intraFont *font)
{
    ScePspDateTime now;
    memset(&now, 0, sizeof now);
    const int years = sceRtcGetCurrentClockLocalTime(&now) >= 0 ? (int)now.year - RELEASE_YEAR : 0;

    g_lines = 0; g_used = 0;
    const char *p = (const char *)history_txt, *end = p + history_txt_len;
    for (int number = 0; p < end; number++) {
        char src[512];
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t n = (size_t)((nl ? nl : end) - p);
        if (n >= sizeof src) n = sizeof src - 1;
        memcpy(src, p, n);
        src[n] = 0;
        if (n && src[n - 1] == '\r') src[n - 1] = 0;
        p = nl ? nl + 1 : end;

        if (!number && strstr(src, " years ago")) {             /* the first line carries the age */
            if (years > 0) snprintf(src, sizeof src, "Arcade Video game published %d year%s ago:", years, years == 1 ? "" : "s");
            else           snprintf(src, sizeof src, "Arcade Video game published in %d:", RELEASE_YEAR);   /* clock not set */
        }
        wrap(font, src);
    }
}

typedef struct { uint32_t color; int16_t x, y, z, pad; } Rect;

static void fill(int y0, int y1, uint32_t color)
{
    sceGuDisable(GU_DEPTH_TEST);        /* intraFont leaves it on */
    sceGuDisable(GU_TEXTURE_2D);
    Rect *r = sceGuGetMemory(2 * (int)sizeof *r);
    r[0] = (Rect){ color, 0, (int16_t)y0, 0, 0 };
    r[1] = (Rect){ color, 480, (int16_t)y1, 0, 0 };
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, r);
}

static void draw(intraFont *font, int scroll)
{
    gpu_ge_overlay_open();
    sceGuScissor(0, 0, 480, 272);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    fill(0, 272, 0xe0000000u);

    for (int i = 0; i < g_lines; i++) {
        const int y = VIEW_TOP + 14 + i * LINE_H - scroll;      /* baseline */
        if (y > VIEW_TOP && y < VIEW_BOTTOM + LINE_H && g_line[i][0]) text(font, TEXT_X, (float)y, TEXT_SIZE, WHITE, INTRAFONT_ALIGN_LEFT, g_line[i]);
    }

    fill(0, VIEW_TOP, 0xff000000u);     /* lines scroll under these two bars */
    fill(VIEW_BOTTOM, 272, 0xff000000u);
    text(font, 240.0f, 21.0f, 0.9f, WHITE, INTRAFONT_ALIGN_CENTER, "HISTORY");
    text(font, 240.0f, 264.0f, 0.6f, GREY, INTRAFONT_ALIGN_CENTER, "UP / DOWN: scroll        CIRCLE: back");

    /* state the game's renderer sets once and relies on (gpu_ge_init) */
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_BLEND);
    sceGuTexWrap(GU_REPEAT, GU_REPEAT);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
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

void history_run(void)
{
    const unsigned close = PSP_CTRL_CIRCLE | PSP_CTRL_CROSS | PSP_CTRL_START;
    intraFontInit();
    intraFont *font = intraFontLoad(FONT_PATH, INTRAFONT_STRING_UTF8);
    if (font) {
        intraFontSetEncoding(font, INTRAFONT_STRING_UTF8);
        intraFontSetStyle(font, TEXT_SIZE, WHITE, 0, 0.0f, INTRAFONT_ALIGN_LEFT);
    } else {
        const int err = font_fallback_open();
        if (err) { de_log("[history] could not load %s, sceFont fallback %d", FONT_PATH, err); intraFontShutdown(); return; }
    }
    layout(font);

    int last = g_lines * LINE_H + 8 - (VIEW_BOTTOM - VIEW_TOP);
    if (last < 0) last = 0;
    float scroll = 0.0f;
    int wait = 120;                     /* frames before the text moves by itself */
    unsigned prev = buttons();
    for (;;) {
        draw(font, (int)scroll);
        sceDisplayWaitVblankStart();
        const unsigned now = buttons(), down = now & ~prev;
        prev = now;
        if (down & close) break;
        if (now & (PSP_CTRL_UP | PSP_CTRL_DOWN)) { scroll += now & PSP_CTRL_UP ? -4.0f : 4.0f; wait = 180; }
        else if (wait) wait--;
        else scroll += 0.3f;
        if (scroll < 0.0f) scroll = 0.0f;
        if (scroll > (float)last) scroll = (float)last;
    }
    while (buttons() & close) sceDisplayWaitVblankStart();
    if (font) intraFontUnload(font);
    else font_fallback_close();
    intraFontShutdown();
}

/* font_fallback.c - Latin-1 glyphs from sceLibFont, drawn once into a 4-bit texture when the page opens.
 * Only used on PPSSPP, whose sceLibFont has its own fonts when flash0: is empty. */
#include <pspkernel.h>
#include <pspgu.h>
#include <pspfont.h>
#include <string.h>
#include "font_fallback.h"

#define FIRST   32
#define COUNT   224             /* code points 32..255 */
#define COLS    16
#define CELL    32
#define TEX     512
#define TEX_BYTES (TEX * TEX / 2)

static struct { int16_t w, h, left, top; float advance; } g_glyph[COUNT];
static uint8_t *g_tex;
static SceUID g_tex_block = -1;
static uint32_t __attribute__((aligned(16))) g_clut[16];

static int on_ppsspp(void)      /* without libfont.prx loaded, the sceFont imports must not be called on a real PSP */
{
    uint32_t yes = 0;
    sceIoDevctl("kemulator:", 0x00000003, NULL, 0, &yes, sizeof yes);
    return yes == 1;
}

/* sceLibFont's allocations: one partition block each, its id kept in the word before the returned pointer */
static void *lib_alloc(void *data, unsigned int size)
{
    const SceUID id = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "fbfont_lib", PSP_SMEM_Low, size + 16, NULL);
    if (id < 0) return NULL;
    SceUID *head = sceKernelGetBlockHeadAddr(id);
    head[0] = id;
    return head + 4;
}
static void lib_free(void *data, void *p) { if (p) sceKernelFreePartitionMemory(((SceUID *)p)[-4]); }

static int render(void)
{
    static SceFontLibData data;
    static SceFontStyle style;
    int err = 0;
    memset(&data, 0, sizeof data);
    data.maxFonts = 1;
    data.alloc = lib_alloc;
    data.free = lib_free;
    void *lib = sceFontNewLib(&data, &err);
    if (!lib || err) return -1;

    style.family = SCE_FONT_FAMILY_SANS_SERIF;
    style.style = SCE_FONT_STYLE_REGULAR;
    style.language = SCE_FONT_LANGUAGE_ENGLISH;
    strcpy((char *)style.fileName, "ltn0.pgf");      /* intraFont's file: with no size or name PPSSPP picks the small ltn8 */
    const int index = sceFontFindOptimumFont(lib, &style, &err);
    void *font = err ? NULL : sceFontOpen(lib, index, 0, &err);
    if (!font || err) { sceFontDoneLib(lib); return -2; }

    for (int i = 0; i < COUNT; i++) {
        SceFontCharacterInfo info;
        memset(&g_glyph[i], 0, sizeof g_glyph[i]);
        if (sceFontGetCharInfo(font, FIRST + i, &info) < 0) continue;
        const int cx = i % COLS * CELL, cy = i / COLS * CELL;
        g_glyph[i].w = info.width < CELL ? info.width : CELL;
        g_glyph[i].h = info.height < CELL ? info.height : CELL;
        g_glyph[i].left = info.x;
        g_glyph[i].top = info.y;
        g_glyph[i].advance = info.data.hShift / 64.0f;

        SceFontImageBuffer out = { SCE_FONT_PIXEL_FORMAT_L4, cx * 64, cy * 64, { TEX, TEX }, TEX / 2, 0, g_tex };
        if (g_glyph[i].w && g_glyph[i].h) sceFontGetCharGlyphImage_Clip(font, FIRST + i, &out, cx, cy, CELL, CELL);
    }
    sceFontClose(font);
    sceFontDoneLib(lib);
    return 0;
}

void font_fallback_close(void)
{
    if (g_tex_block >= 0) sceKernelFreePartitionMemory(g_tex_block);
    g_tex_block = -1;
    g_tex = NULL;
}

int font_fallback_open(void)
{
    if (!on_ppsspp()) return -100;
    g_tex_block = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "fbfont_tex", PSP_SMEM_Low, TEX_BYTES + 16, NULL);
    if (g_tex_block < 0) return -3;
    g_tex = (uint8_t *)(((uintptr_t)sceKernelGetBlockHeadAddr(g_tex_block) + 15) & ~(uintptr_t)15);
    memset(g_tex, 0, TEX_BYTES);
    sceKernelDcacheWritebackInvalidateRange(g_tex, TEX_BYTES);

    const int result = render();
    if (result) { font_fallback_close(); return result; }
    for (unsigned i = 0; i < 16; i++) g_clut[i] = (i * 17u << 24) | 0x00ffffffu;
    sceKernelDcacheWritebackAll();
    return 0;
}

/* next UTF-8 character as a glyph index; anything outside Latin-1 becomes '?' */
static int next_glyph(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s;
    unsigned c = *p++;
    if (c >= 0x80) {
        unsigned value = (c & 0xe0) == 0xc0 ? c & 0x1f : 0x100;
        while ((*p & 0xc0) == 0x80) value = value > 0xff ? value : (value << 6) | (*p & 0x3f), p++;
        c = value;
    }
    *s = (const char *)p;
    return (c >= FIRST && c < FIRST + COUNT ? c : '?') - FIRST;
}

float font_fallback_width(const char *utf8, float scale)
{
    float width = 0.0f;
    while (*utf8) width += g_glyph[next_glyph(&utf8)].advance * scale;
    return width;
}

typedef struct { float u, v; uint32_t color; float x, y, z; } Vertex;

void font_fallback_print(float x, float baseline, float scale, uint32_t color, const char *utf8)
{
    sceGuDisable(GU_DEPTH_TEST);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuClutMode(GU_PSM_8888, 0, 0xff, 0);
    sceGuClutLoad(2, g_clut);
    sceGuTexMode(GU_PSM_T4, 0, 0, GU_FALSE);
    sceGuTexImage(0, TEX, TEX, TEX, g_tex);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    while (*utf8) {
        const int i = next_glyph(&utf8);
        if (g_glyph[i].w && g_glyph[i].h) {
            const float u = i % COLS * CELL, v = i / COLS * CELL;
            const float left = x + g_glyph[i].left * scale, top = baseline - g_glyph[i].top * scale;
            Vertex *q = sceGuGetMemory(2 * (int)sizeof *q);
            q[0] = (Vertex){ u, v, color, left, top, 0.0f };
            q[1] = (Vertex){ u + g_glyph[i].w, v + g_glyph[i].h, color, left + g_glyph[i].w * scale, top + g_glyph[i].h * scale, 0.0f };
            sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, 0, q);
        }
        x += g_glyph[i].advance * scale;
    }
}

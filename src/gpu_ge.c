/* gpu_ge.c - primitives -> Graphics Engine.  The PSX screen (640x240 etc.) is mapped by the GE's own projection/viewport matrices to
 * the 480x272 display, the draw offset is the view matrix, the draw area is the scissor, textures are composed pages (gpu_images.c) and
 * semi-transparency uses the GE blend unit with fixed factors.  Vertices are batched per state and sent as one draw call.
 * @service gpu */
#include "perf.h"
#include "gpu.h"
#include "de_log.h"
#include <pspkernel.h>
#include <pspgu.h>
#include <pspdisplay.h>
#include <pspge.h>
#include <malloc.h>
#include <string.h>

#define VTYPE        (GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_3D)
#define SCREEN_W     480
#define SCREEN_H     272
#define BATCH_CAP    30000
#define POOL_BYTES   (1u << 19)
#define LIST_WORDS   65536
#define FRAME_STRIDE 512
#define FRAME_BYTES  (FRAME_STRIDE * SCREEN_H * 4)
#define DEPTH_OFFSET (2u * FRAME_BYTES)          /* 16-bit depth buffer, where the third frame buffer used to be */
#define KEEP_OFFSET  (DEPTH_OFFSET + FRAME_STRIDE * SCREEN_H * 2u)   /* frozen frame under the pause menu */
#define OVERLAY_OFFSET (KEEP_OFFSET + FRAME_BYTES)                   /* 64 KiB for the menu's own texture */
_Static_assert(OVERLAY_OFFSET + 0x10000u <= 0x200000u, "VRAM layout");
#define MODEL_BYTES  (1u << 17)                  /* per game frame index, carved from the top of the vertex pool (survives one present) */
#define BATCH_BYTES  (POOL_BYTES - 2u * MODEL_BYTES)

static unsigned int g_list[LIST_WORDS] __attribute__((aligned(64)));
static GeVertex *g_pool;
static uint32_t  g_pool_used;
static int       g_n;                                      /* vertices of the open batch, written straight into the pool */
static uint32_t  g_key;
static struct { int x0, y0, x1, y1, offx, offy, w, h; } R = { 0, 0, 639, 239, 0, 0, 640, 240 };
static int g_view_dirty = 1, g_overflow_logged;
static float g_proj[16] __attribute__((aligned(16))), g_view[16] __attribute__((aligned(16))), g_model[16] __attribute__((aligned(16)));

static void z_forget(void);
/* GE state already sent in this list: a draw that needs the same state sends nothing */
static const void *g_bound_page, *g_bound_clut;
int gpu_ge_linear = 1;                                     /* texture filter, 1 bilinear / 0 nearest (pause menu) */
static int g_bound_mode = -1, g_blend_state = -2, g_tex_enabled = -1, g_texfunc_set;           /* blend: -1 off, 0..3 abr */
static void state_forget(void) { g_bound_page = 0; g_bound_clut = 0; g_bound_mode = -1; g_blend_state = -2; g_tex_enabled = -1; g_texfunc_set = 0; z_forget(); }
uint32_t gpu_ge_z = 0x7fffu;
static int g_z_state = -1;                                 /* 0 off, 1 test + write, 2 test only */
static void depth_state(int s)
{
    if (s == g_z_state) return;
    if (s) { sceGuEnable(GU_DEPTH_TEST); sceGuDepthMask(s == 2 ? GU_TRUE : GU_FALSE); sceGuDepthFunc(s == 2 ? GU_GEQUAL : GU_GREATER); } else sceGuDisable(GU_DEPTH_TEST);
    g_z_state = s;
}
static void z_forget(void) { g_z_state = -1; }
static int g_draw_slot;                                    /* frame buffer (0..2, FRAME_BYTES apart in VRAM) the GE draws into */
static int g_frame_open;                                   /* depth cleared for this list */
static unsigned g_flip_vcount, g_present_no;
static uint32_t g_bg, g_bg_stamp = ~0u;
static void start_list(void) { sceGuStart(GU_DIRECT, g_list); g_view_dirty = 1; state_forget(); sceGuDrawBufferList(GU_PSM_8888, (void *)(uintptr_t)(g_draw_slot * FRAME_BYTES), FRAME_STRIDE); }

int gpu_ge_init(void)
{
    g_pool = memalign(64, POOL_BYTES);
    de_log("[ge] init: vertex pool %08x (%u KiB), display list %08x (%u words), batch %u vertices", (unsigned)(uintptr_t)g_pool, POOL_BYTES / 1024u, (unsigned)(uintptr_t)g_list, (unsigned)LIST_WORDS, (unsigned)BATCH_CAP);
    if (!g_pool) { de_log("[ge] vertex pool allocation of %u bytes FAILED", POOL_BYTES); return -1; }
    memset(g_model, 0, sizeof g_model); g_model[0] = g_model[5] = g_model[10] = g_model[15] = 1.0f;
    sceGuInit();                                                              /* GE bring-up: 480x272 ABGR8888 double buffer in VRAM, no depth */
    sceGuStart(GU_DIRECT, g_list);
    sceGuDrawBuffer(GU_PSM_8888, (void *)0, FRAME_STRIDE);
    sceGuDispBuffer(SCREEN_W, SCREEN_H, (void *)FRAME_BYTES, FRAME_STRIDE);
    sceGuOffset(2048 - SCREEN_W / 2, 2048 - SCREEN_H / 2);
    sceGuViewport(2048, 2048, SCREEN_W, SCREEN_H);
    sceGuDepthRange(65535, 0);
    sceGuDepthBuffer((void *)(uintptr_t)DEPTH_OFFSET, FRAME_STRIDE);
    sceGuDepthFunc(GU_GREATER);
    sceGuFinish(); sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
    start_list();
    sceGuShadeModel(GU_SMOOTH);
    sceGuDisable(GU_DEPTH_TEST); sceGuDisable(GU_CULL_FACE); sceGuDisable(GU_LIGHTING); sceGuDisable(GU_CLIP_PLANES);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST); sceGuTexWrap(GU_REPEAT, GU_REPEAT); sceGuTexOffset(0.0f, 0.0f);
    sceGuAlphaFunc(GU_GREATER, 0, 0xff);
    sceGuSetMatrix(GU_MODEL, (const ScePspFMatrix4 *)g_model);
    de_log("[ge] GE up: 480x272 ABGR8888, frame stride %u, display buffer at VRAM +%x", FRAME_STRIDE, (unsigned)FRAME_BYTES);
    return 0;
}

static void update_view(void)
{
    memset(g_proj, 0, sizeof g_proj); memset(g_view, 0, sizeof g_view);
    /* The GE divides 16-bit positions by 32768 before the matrices (docs: ge-vertex-pipeline), so a pixel coordinate arrives as x/32768:
     * the projection scales by 32768 and the view translation is given in the same normalised units. */
    g_proj[0] = 2.0f * 32768.0f / R.w; g_proj[5] = -2.0f * 32768.0f / R.h; g_proj[10] = -1.0f; g_proj[12] = -1.0f; g_proj[13] = 1.0f; g_proj[15] = 1.0f;
    g_view[0] = g_view[5] = g_view[10] = g_view[15] = 1.0f;
    g_view[12] = (float)(R.offx - R.x0) / 32768.0f; g_view[13] = (float)(R.offy - R.y0) / 32768.0f;   /* vertices are relative to the draw offset; the screen starts at the draw area */
    sceGuSetMatrix(GU_PROJECTION, (const ScePspFMatrix4 *)g_proj);
    sceGuSetMatrix(GU_VIEW, (const ScePspFMatrix4 *)g_view);
    const int sx1 = ((R.x1 - R.x0 + 1) * SCREEN_W) / R.w, sy1 = ((R.y1 - R.y0 + 1) * SCREEN_H) / R.h;
    sceGuScissor(0, 0, sx1 > SCREEN_W ? SCREEN_W : sx1, sy1 > SCREEN_H ? SCREEN_H : sy1);
    sceGuEnable(GU_SCISSOR_TEST);
    g_view_dirty = 0;
}

static void frame_open(void)
{
    if (g_frame_open) return;
    g_frame_open = 1;
    if (sceDisplayGetVcount() == g_flip_vcount) sceDisplayWaitVblankStart();
    if (g_view_dirty) update_view();
    sceGuDepthMask(GU_FALSE); g_z_state = -1;
    sceGuClearDepth(0);
    if (g_bg_stamp != ~0u && g_present_no - g_bg_stamp < 3u) { sceGuClearColor(g_bg); sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT); }
    else sceGuClear(GU_DEPTH_BUFFER_BIT);
}

static void blend_mode(int abr)
{
    abr &= 3;
    if (g_blend_state == abr) return;
    switch (abr) {
    case 0: sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, 0x808080, 0x808080); break;                  /* (B + F) / 2 */
    case 1: sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, 0xffffff, 0xffffff); break;                  /* B + F */
    case 2: sceGuBlendFunc(GU_REVERSE_SUBTRACT, GU_FIX, GU_FIX, 0xffffff, 0xffffff); break;     /* B - F */
    default: sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, 0x404040, 0xffffff); break;                 /* B + F / 4 */
    }
    if (g_blend_state == -2 || g_blend_state == -1) sceGuEnable(GU_BLEND);
    g_blend_state = abr;
}
static void blend_off(void) { if (g_blend_state != -1) { sceGuDisable(GU_BLEND); g_blend_state = -1; } }
static void texture_state(int on)
{
    if (g_tex_enabled == on) return;
    if (on) { sceGuEnable(GU_TEXTURE_2D); sceGuEnable(GU_ALPHA_TEST); } else { sceGuDisable(GU_TEXTURE_2D); sceGuDisable(GU_ALPHA_TEST); }
    g_tex_enabled = on;
}

static void bind_texture(const void *page, int mode, const void *clut)
{
    int changed = 0;
    texture_state(1);
    if (page != g_bound_page || mode != g_bound_mode) {
        sceGuTexMode(mode == 0 ? GU_PSM_T4 : mode == 1 ? GU_PSM_T8 : GU_PSM_5551, 0, 0, 0);
        sceGuTexImage(0, 256, 256, 256, page);
        sceGuTexScale(8.0f, 8.0f);                           /* vertex u,v are 1/16 texels: 32768 / (256 * 16) */
        g_bound_page = page; g_bound_mode = mode; changed = 1;
    }
    if (clut && clut != g_bound_clut) { sceGuClutMode(GU_PSM_5551, 0, 0xff, 0); sceGuClutLoad(mode == 0 ? 2 : 32, clut); g_bound_clut = clut; changed = 1; }
    if (!g_texfunc_set) {                                    /* once per list */
        sceGuSendCommandi(201, GU_TFX_MODULATE | (GU_TCC_RGBA << 8) | (1 << 16));   /* texture * vertex colour * 2: 0x80 is neutral, as on the console */
        const int f = gpu_ge_linear ? GU_LINEAR : GU_NEAREST;
        sceGuTexFilter(f, f);
        /* transparent texels are alpha 0 and black: bilinear blends them into cutout edges, so keep only the mostly opaque pixels.
         * Vertex alpha is always 0xff, so with nearest sampling the threshold changes nothing. */
        sceGuAlphaFunc(GU_GREATER, gpu_ge_linear ? 0x7f : 0, 0xff);
        g_texfunc_set = 1;
    }
    if (changed) sceGuTexFlush();
}

/* GE probe (profiling frames only): run the list so far on its own and time it; area = sum of triangle areas / line lengths in console pixels */
static void probe_batch(uint32_t key, const GeVertex *v, int n)
{
    const int line = (key & GE_LINE) != 0;
    uint32_t px = 0;
#define VX(i) ((int16_t)v[i].xy)
#define VY(i) ((int16_t)(v[i].xy >> 16))
    if (line) for (int i = 0; i + 1 < n; i += 2) { const int dx = VX(i + 1) - VX(i), dy = VY(i + 1) - VY(i); px += (uint32_t)((dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy)); }
    else for (int i = 0; i + 2 < n; i += 3) { const int a = (VX(i + 1) - VX(i)) * (VY(i + 2) - VY(i)) - (VX(i + 2) - VX(i)) * (VY(i + 1) - VY(i)); px += (uint32_t)(a < 0 ? -a : a) >> 1; }
#undef VX
#undef VY
    const uint32_t t0 = sceKernelGetSystemTimeLow();
    sceGuFinish(); sceGuSync(0, 0);
    const uint32_t us = sceKernelGetSystemTimeLow() - t0;
    start_list();
    const int mode = (key >> GE_MODE_SHIFT) & 3, clut = key >> GE_CLUT_SHIFT;
    const PerfGeBatch pb = { us, (uint32_t)n, px, PERF_CAT(key & GE_TEXTURED, mode, (key >> 1) & 1, (key >> GE_ABR_SHIFT) & 3, line),
                             (uint16_t)(((key >> GE_PX_SHIFT) & 15) | (((key >> GE_PY_SHIFT) & 3) << 4) | (mode << 8)), (uint16_t)((clut & 63) * 16), (uint16_t)((clut >> 6) & 1023) };
    perf_ge_batch(&pb);
}
/* sceGuDrawArray moves the GE's stall address (a kernel call) on every draw.  Queue the same commands without that, and let every 16th draw go
 * through sceGuDrawArray so the GE keeps running alongside the CPU; sceGuFinish releases whatever is left. */
static void draw(int prim, int n, const GeVertex *mem)
{
    static unsigned queued;
    if (!(++queued & 15u)) { sceGuDrawArray(prim, VTYPE, n, 0, mem); return; }
    sceGuSendCommandi(18, VTYPE);                                       /* VERTEX_TYPE */
    sceGuSendCommandi(16, (((uintptr_t)mem) >> 8) & 0xf0000);           /* BASE */
    sceGuSendCommandi(1, (uintptr_t)mem & 0xffffff);                    /* VADDR */
    sceGuSendCommandi(4, (prim << 16) | n);                             /* PRIM */
}
typedef struct { uint32_t key, count, pad[2]; } SemiRun;      /* placed AFTER its vertices; runs grow downwards */
static uint32_t g_semi_used;
void gpu_ge_set_background(uint32_t rgb) { g_bg = 0xff000000u | rgb; g_bg_stamp = g_present_no; }
static void flush_inner(void)
{
    const uint32_t key = g_key;
    const int n = g_n, textured = key & GE_TEXTURED, mode = (key >> GE_MODE_SHIFT) & 3;
    GeVertex *mem = (GeVertex *)((uint8_t *)g_pool + g_pool_used);
    g_n = 0;
    const void *page = 0, *clut = 0;
    if (textured) {                                          /* first: composing a page may queue transfers or restart the list */
        page = texture_page((key >> GE_PX_SHIFT) & 15, (key >> GE_PY_SHIFT) & 3, mode);
        if (!page) return;
        if (mode != 2) {
            const int c = key >> GE_CLUT_SHIFT;
            clut = texture_clut((c & 63) * 16, (c >> 6) & 1023, mode == 0 ? 16 : 256);
            if (!clut) return;
        }
        perf_count(PC_TEX_BIND, 1);
    }
    frame_open();
    if (g_view_dirty) update_view();
    const uint32_t bytes = (uint32_t)n * sizeof(GeVertex);
    g_pool_used += bytes;
    sceKernelDcacheWritebackRange(mem, bytes);
    if (textured) bind_texture(page, mode, clut); else texture_state(0);
    if (key & GE_SEMI) blend_mode((key >> GE_ABR_SHIFT) & 3); else blend_off();
    depth_state(key & GE_NOZ ? 0 : key & GE_SEMI ? 2 : 1);
    perf_count(PC_DRAW_CALL, 1);
    draw(key & GE_LINE ? GU_LINES : GU_TRIANGLES, n, mem);
    if (g_perf_geprobe) probe_batch(key, mem, n);
}
static void flush(void)
{
    if (!g_n) return;
    const int perf_prev = perf_enter(PB_GE);
    flush_inner();
    perf_leave(perf_prev);
}
static void flush_why(int why) { if (g_n) { perf_why((PerfWhy)why); flush(); } }

static int key_break(uint32_t a, uint32_t b)
{
    const uint32_t d = a ^ b;
    if (d & GE_LINE) return PW_PRIM;
    if (d & GE_TEXTURED) return PW_TEXTURED;
    if (d & (GE_SEMI | (3u << GE_ABR_SHIFT))) return PW_BLEND;
    if (d & 0xffffu) return PW_TEX_PAGE;
    return PW_TEX_CLUT;
}
GeVertex *gpu_ge_reserve(uint32_t key, int count)
{
    if (g_n && (key != g_key || g_n + count > BATCH_CAP)) flush_why(key != g_key ? key_break(key, g_key) : PW_CAP);
    if (key & GE_SEMI) {
        flush_why(PW_BLEND);
        const uint32_t need = (uint32_t)count * sizeof(GeVertex) + sizeof(SemiRun);
        if (g_pool_used + g_semi_used + need > BATCH_BYTES) return 0;
        g_semi_used += need;
        uint8_t *at = (uint8_t *)g_pool + BATCH_BYTES - g_semi_used;
        SemiRun *r = (SemiRun *)(at + (uint32_t)count * sizeof(GeVertex));
        r->key = key; r->count = (uint32_t)count;
        return (GeVertex *)at;
    }
    if (g_pool_used + g_semi_used + (uint32_t)(g_n + count) * sizeof(GeVertex) > BATCH_BYTES) {
        if (!g_overflow_logged) { de_log("[ge] vertex pool exhausted (%u bytes) - primitives dropped until the next frame", (unsigned)POOL_BYTES); g_overflow_logged = 1; }
        return 0;
    }
    g_key = key;
    GeVertex *o = (GeVertex *)((uint8_t *)g_pool + g_pool_used) + g_n;
    g_n += count;
    claim_lines((const uint8_t *)o, (const uint8_t *)(o + count), (const uint8_t *)g_pool + BATCH_BYTES - g_semi_used);   /* semi runs live above the limit */
    perf_count(key & GE_LINE ? PC_LINE : PC_TRIANGLE, key & GE_LINE ? 1 : count / 3);
    return o;
}

void gpu_ge_sync(void) { sceGuFinish(); sceGuSync(0, 0); start_list(); }
void gpu_ge_copy(const void *src, int sx, int src_stride, void *dst, int dx, int dst_stride, int w, int h)
{
    if (sceGuCheckList() > LIST_WORDS / 2) gpu_ge_sync();       /* many uploads between two presents (scene loads) */
    sceGuCopyImage(GU_PSM_5551, sx, 0, w, h, src_stride, (void *)src, dx, 0, dst_stride, dst);
    sceGuTexSync();
    g_bound_page = 0;                                          /* texels changed: rebind and TexFlush */
}

void gpu_ge_fill(int x, int y, int w, int h, uint32_t rgb)
{
    GeVertex *o = gpu_ge_reserve(GE_NOZ, 6);
    if (!o) return;
    const int x0 = x - R.offx, y0 = y - R.offy;           /* fills use absolute VRAM coordinates */
    const uint32_t l = (uint16_t)x0, r = (uint16_t)(x0 + w), t = (uint32_t)(uint16_t)y0 << 16, b = (uint32_t)(uint16_t)(y0 + h) << 16, c = 0xff000000u | rgb;
    o[0] = (GeVertex){ 0, c, l | t, 0 }; o[1] = o[3] = (GeVertex){ 0, c, r | t, 0 };
    o[2] = o[4] = (GeVertex){ 0, c, l | b, 0 }; o[5] = (GeVertex){ 0, c, r | b, 0 };
}

void gpu_ge_set_area(int x0, int y0, int x1, int y1)
{ if (x0 == R.x0 && y0 == R.y0 && x1 == R.x1 && y1 == R.y1) return; flush_why(PW_ENV); R.x0 = x0; R.y0 = y0; R.x1 = x1; R.y1 = y1; g_view_dirty = 1; }
void gpu_ge_set_offset(int x, int y)
{ if (x == R.offx && y == R.offy) return; flush_why(PW_ENV); R.offx = x; R.offy = y; g_view_dirty = 1; }
void gpu_ge_set_display(int width, int height)
{ if (width == R.w && height == R.h) return; flush_why(PW_ENV); R.w = width; R.h = height; g_view_dirty = 1; }
int gpu_ge_inside_area(int x, int y, int w, int h) { return x >= R.x0 && y >= R.y0 && x + w - 1 <= R.x1 && y + h - 1 <= R.y1; }
int gpu_ge_touches_area(int x, int y, int w, int h) { return x <= R.x1 && y <= R.y1 && x + w - 1 >= R.x0 && y + h - 1 >= R.y0; }

void gpu_ge_flush(void) { flush_why(PW_IMAGE); }

static void draw_semi(void)                                  /* in submission order, depth tested, no depth writes */
{
    uint32_t end = BATCH_BYTES;
    const uint32_t stop = BATCH_BYTES - g_semi_used;
    const uint32_t pool_used = g_pool_used;
    while (end > stop) {
        const SemiRun *r = (const SemiRun *)((uint8_t *)g_pool + end - sizeof(SemiRun));
        const uint32_t key = r->key, n = r->count, bytes = n * sizeof(GeVertex);
        end -= sizeof(SemiRun) + bytes;
        const GeVertex *v = (const GeVertex *)((uint8_t *)g_pool + end);
        const int textured = key & GE_TEXTURED, mode = (key >> GE_MODE_SHIFT) & 3;
        const void *page = 0, *clut = 0;
        if (textured) {
            page = texture_page((key >> GE_PX_SHIFT) & 15, (key >> GE_PY_SHIFT) & 3, mode);
            if (page && mode != 2) { const int c = key >> GE_CLUT_SHIFT; clut = texture_clut((c & 63) * 16, (c >> 6) & 1023, mode == 0 ? 16 : 256); }
            if (!page || (mode != 2 && !clut)) continue;
        }
        frame_open();
        if (g_view_dirty) update_view();
        sceKernelDcacheWritebackRange(v, bytes);
        if (textured) bind_texture(page, mode, clut); else texture_state(0);
        blend_mode((key >> GE_ABR_SHIFT) & 3);
        depth_state(2);
        draw(key & GE_LINE ? GU_LINES : GU_TRIANGLES, (int)n, v);
    }
    g_pool_used = pool_used;
    g_semi_used = 0;
}

void gpu_ge_present(void)
{
    flush_why(PW_PRESENT);
    draw_semi();
    const uint32_t used = g_pool_used;
    const uint32_t t0 = sceKernelGetSystemTimeLow();
    int perf_prev = perf_enter(PB_GE);
    sceGuFinish();
    perf_leave(perf_prev);
    perf_prev = perf_enter(PB_GESYNC);
    sceGuSync(0, 0);
    perf_leave(perf_prev);
    de_trace(LC_GE, "present: pool %u/%u bytes, GE done in %u us, area x %u..%u y1=%u", used, POOL_BYTES, sceKernelGetSystemTimeLow() - t0, (uint32_t)R.x0, (uint32_t)R.x1, (uint32_t)R.y1);
    /* Double buffered flip at the next vblank; frame_open() waits only if the next frame starts drawing before that vblank has passed. */
    perf_prev = perf_enter(PB_PRESENT);
    sceDisplaySetFrameBuf((void *)((uintptr_t)sceGeEdramGetAddr() + (uintptr_t)g_draw_slot * FRAME_BYTES), FRAME_STRIDE, PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
    g_draw_slot ^= 1;
    g_flip_vcount = sceDisplayGetVcount();
    g_frame_open = 0; g_present_no++;
    perf_leave(perf_prev);
    perf_prev = perf_enter(PB_GE);
    g_pool_used = 0; g_overflow_logged = 0;
    images_new_frame();
    start_list();
    perf_leave(perf_prev);
    perf_frame();
}

/* ---- still picture under a menu ---- */
static void *vram_at(uint32_t off) { return (void *)((uintptr_t)sceGeEdramGetAddr() + off); }
void *gpu_ge_overlay_vram(void) { return (void *)((uintptr_t)vram_at(OVERLAY_OFFSET) | 0x40000000u); }
static void frame_copy(uint32_t from, uint32_t to)
{
    sceGuCopyImage(GU_PSM_8888, 0, 0, SCREEN_W, SCREEN_H, FRAME_STRIDE, vram_at(from), 0, 0, FRAME_STRIDE, vram_at(to));
    sceGuTexSync();
}
void gpu_ge_overlay_begin(void)
{
    sceGuFinish(); sceGuSync(0, 0);                          /* the list present() opened: nothing drawn in it yet */
    sceGuStart(GU_DIRECT, g_list);
    frame_copy((uint32_t)(g_draw_slot ^ 1) * FRAME_BYTES, KEEP_OFFSET);
    sceGuFinish(); sceGuSync(0, 0);
}
void gpu_ge_overlay_open(void)
{
    sceGuStart(GU_DIRECT, g_list);
    sceGuDrawBufferList(GU_PSM_8888, (void *)(uintptr_t)((uint32_t)g_draw_slot * FRAME_BYTES), FRAME_STRIDE);
    frame_copy(KEEP_OFFSET, (uint32_t)g_draw_slot * FRAME_BYTES);
}
void gpu_ge_overlay_show(void)
{
    sceGuFinish(); sceGuSync(0, 0);
    sceDisplaySetFrameBuf(vram_at((uint32_t)g_draw_slot * FRAME_BYTES), FRAME_STRIDE, PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
    g_draw_slot ^= 1;
}
void gpu_ge_overlay_end(void)
{
    gpu_ge_overlay_open(); gpu_ge_overlay_show();            /* menu off the screen ... */
    sceDisplayWaitVblankStart();
    sceGuStart(GU_DIRECT, g_list);
    frame_copy(KEEP_OFFSET, (uint32_t)g_draw_slot * FRAME_BYTES);   /* ... and out of the other buffer: the game may not repaint every pixel */
    sceGuFinish(); sceGuSync(0, 0);
    g_flip_vcount = sceDisplayGetVcount();
    start_list();                                            /* forgets the cached GE state, so the game's draws set theirs again */
}

/* ---- model runs: {header, vertices...} packed into the model half of the pool ---- */
_Static_assert(sizeof(ModelRun) % sizeof(GeVertex) == 0, "model run header alignment");
_Static_assert(BATCH_BYTES % 64u == 0 && MODEL_BYTES % 64u == 0, "model space must be whole cache lines");
static struct { uint32_t used, stamp; } g_model_half[2] = { { 0, ~0u }, { 0, ~0u } };
static uint32_t g_model_frame;
ModelRun *gpu_model_run;
uint8_t *gpu_model_at, *gpu_model_lim;
static uint8_t *model_region(void) { return (uint8_t *)g_pool + BATCH_BYTES; }

void gpu_ge_model_object(uint32_t frame)
{
    if (gpu_model_at) g_model_half[g_model_frame].used = (uint32_t)(gpu_model_at - (model_region() + g_model_frame * MODEL_BYTES));
    g_model_frame = frame & 1u;
    if (g_model_half[g_model_frame].stamp != g_present_no) { g_model_half[g_model_frame].stamp = g_present_no; g_model_half[g_model_frame].used = 0; }
    gpu_model_at = model_region() + g_model_frame * MODEL_BYTES + g_model_half[g_model_frame].used;
    gpu_model_lim = model_region() + (g_model_frame + 1u) * MODEL_BYTES;
    gpu_model_run = 0;
}

static void model_draw(ModelRun *run);
void gpu_ge_model_end(void)
{
    if (gpu_model_run) { model_draw(gpu_model_run); gpu_model_run = 0; }
}
GeVertex *gpu_ge_model_reserve(uint32_t key, int n)
{
    if (gpu_model_run && gpu_model_run->key != key) gpu_ge_model_end();
    const uint32_t need = (uint32_t)n * sizeof(GeVertex) + (gpu_model_run ? 0u : sizeof(ModelRun));
    uint8_t *at = gpu_model_at;
    if (need > (uint32_t)(gpu_model_lim - at)) {
        static int logged;
        if (!logged) { logged = 1; de_log("[ge] model vertex space full (%u bytes per frame): using slot depth", (unsigned)MODEL_BYTES); }
        return 0;
    }
    gpu_model_at = at + need;
    claim_lines(at, gpu_model_at, gpu_model_lim);
    if (!gpu_model_run) {
        gpu_model_run = (ModelRun *)at;
        gpu_model_run->key = key; gpu_model_run->count = 0;
        at += sizeof(ModelRun);
    }
    gpu_model_run->count += (uint32_t)n;
    return (GeVertex *)at;
}

static void model_draw(ModelRun *run)
{
    const uint32_t key = run->key;
    const int n = (int)run->count, textured = key & GE_TEXTURED, mode = (key >> GE_MODE_SHIFT) & 3;
    flush_why(PW_PRIM);
    const int perf_prev = perf_enter(PB_GE);
    const void *page = 0, *clut = 0;
    if (textured) {
        page = texture_page((key >> GE_PX_SHIFT) & 15, (key >> GE_PY_SHIFT) & 3, mode);
        if (page && mode != 2) { const int c = key >> GE_CLUT_SHIFT; clut = texture_clut((c & 63) * 16, (c >> 6) & 1023, mode == 0 ? 16 : 256); }
        if (!page || (mode != 2 && !clut)) { perf_leave(perf_prev); return; }
        perf_count(PC_TEX_BIND, 1);
    }
    frame_open();
    if (g_view_dirty) update_view();
    const GeVertex *v = (const GeVertex *)(run + 1);
    sceKernelDcacheWritebackRange(v, (uint32_t)n * sizeof(GeVertex));
    if (textured) bind_texture(page, mode, clut); else texture_state(0);
    blend_off();
    depth_state(1);
    perf_count(PC_DRAW_CALL, 1); perf_count(PC_TRIANGLE, n / 3);
    draw(GU_TRIANGLES, n, v);
    perf_leave(perf_prev);
}

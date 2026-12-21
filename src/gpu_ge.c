/* gpu_ge.c - primitives -> Graphics Engine.  The PSX screen (640x240 etc.) is mapped by the GE's own projection/viewport matrices to
 * the 480x272 display, the draw offset is the view matrix, the draw area is the scissor, textures are sampled in place from the image store and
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

typedef struct { uint16_t u, v; uint32_t color; int16_t x, y, z, pad; } GeVertex;      /* GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT */
#define VTYPE        (GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_3D)
#define SCREEN_W     480
#define SCREEN_H     272
#define BATCH_CAP    3000
#define POOL_BYTES   (1u << 19)
#define LIST_WORDS   65536
#define FRAME_STRIDE 512
#define FRAME_BYTES  (FRAME_STRIDE * SCREEN_H * 4)

static unsigned int g_list[LIST_WORDS] __attribute__((aligned(64)));
static GeVertex *g_pool;
static uint32_t  g_pool_used;
static GeVertex  g_batch[BATCH_CAP];
static int       g_n, g_batch_prim;                        /* prim: 0 triangles, 1 lines */
static GpuDrawState g_batch_state;
static struct { int x0, y0, x1, y1, offx, offy, w, h; } R = { 0, 0, 639, 239, 0, 0, 640, 240 };
static int g_view_dirty = 1, g_overflow_logged, g_unmapped;
static float g_proj[16] __attribute__((aligned(16))), g_view[16] __attribute__((aligned(16))), g_model[16] __attribute__((aligned(16)));

/* GE state already sent in this list: a draw that needs the same state sends nothing (sceGu* calls and TexFlush are the per-batch cost) */
typedef struct { int valid, img, px, py, mode, clut_x, clut_y; uint32_t epoch; const void *pix, *clut; int psm, w, h, stride, entries; } BoundTexture;
static BoundTexture g_bound;
static int g_blend_state = -2, g_tex_enabled = -1, g_texfunc_set;           /* blend: -1 off, 0..3 abr */
static void state_forget(void) { g_bound.valid = 0; g_blend_state = -2; g_tex_enabled = -1; g_texfunc_set = 0; }
static int g_draw_slot;                                    /* frame buffer (0..2, FRAME_BYTES apart in VRAM) the GE draws into */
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

static int bind_texture(const GpuDrawState *s)
{
    const uint32_t epoch = images_epoch();
    BoundTexture *c = &g_bound;
    texture_state(1);
    if (c->valid && c->epoch == epoch && c->img == s->img && c->px == s->page.px && c->py == s->page.py && c->mode == s->page.mode &&
        (s->page.mode == 2 || (c->clut_x == s->clut_x && c->clut_y == s->clut_y))) return 0;       /* identical binding already in the GE */
    TexBinding b;
    if (texture_prepare(&s->page, s->clut_x, s->clut_y, s->img, &b)) return -1;
    const int same_tex = c->valid && c->epoch == epoch && c->pix == b.pixels && c->psm == b.psm && c->w == b.w && c->h == b.h && c->stride == b.stride;
    const int same_clut = same_tex && c->clut == b.clut && c->entries == b.clut_entries;
    if (!same_tex) {
        sceGuTexMode(b.psm, 0, 0, 0);
        sceGuTexImage(0, b.w, b.h, b.stride, b.pixels);
        sceGuTexScale(1024.0f / (float)b.w, 1024.0f / (float)b.h);                              /* vertex u,v are texel << 5 */
    }
    if (!same_clut && b.clut) { sceGuClutMode(GU_PSM_5551, 0, 0xff, 0); sceGuClutLoad(b.clut_entries / 8, b.clut); }
    if (!g_texfunc_set) { sceGuSendCommandi(201, GU_TFX_MODULATE | (GU_TCC_RGBA << 8) | (1 << 16)); g_texfunc_set = 1; }   /* texture * vertex colour * 2: 0x80 is neutral, as on the console */
    if (!same_tex || !same_clut) sceGuTexFlush();
    *c = (BoundTexture){ 1, s->img, s->page.px, s->page.py, s->page.mode, s->clut_x, s->clut_y, epoch, b.pixels, b.clut, b.psm, b.w, b.h, b.stride, b.clut_entries };
    return 0;
}

static void flush_inner(void);
/* GE probe (profiling frames only): run the list so far on its own and time it; area = sum of triangle areas / line lengths in console pixels */
static void probe_batch(const GpuDrawState *s, const GeVertex *v, int n, int line)
{
    uint32_t px = 0;
    if (line) for (int i = 0; i + 1 < n; i += 2) { const int dx = v[i + 1].x - v[i].x, dy = v[i + 1].y - v[i].y; px += (uint32_t)((dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy)); }
    else for (int i = 0; i + 2 < n; i += 3) { const int a = (v[i + 1].x - v[i].x) * (v[i + 2].y - v[i].y) - (v[i + 2].x - v[i].x) * (v[i + 1].y - v[i].y); px += (uint32_t)(a < 0 ? -a : a) >> 1; }
    const uint32_t t0 = sceKernelGetSystemTimeLow();
    sceGuFinish(); sceGuSync(0, 0);
    const uint32_t us = sceKernelGetSystemTimeLow() - t0;
    start_list();
    const PerfGeBatch pb = { us, (uint32_t)n, px, PERF_CAT(s->textured, s->page.mode, s->semi, s->abr, line), (uint16_t)(s->page.px | s->page.py << 4 | s->page.mode << 8), s->clut_x, s->clut_y };
    perf_ge_batch(&pb);
}
static void flush(void)
{
    if (!g_n) return;
    const int perf_prev = perf_enter(PB_GE);
    flush_inner();
    perf_leave(perf_prev);
}
static void flush_inner(void)
{
    if (g_view_dirty) update_view();
    const uint32_t bytes = (uint32_t)g_n * sizeof(GeVertex);
    if (g_pool_used + bytes > POOL_BYTES) {
        if (!g_overflow_logged) { de_log("[ge] vertex pool exhausted (%u of %u bytes used, batch needs %u) - primitives dropped until the next frame", (unsigned)g_pool_used, (unsigned)POOL_BYTES, (unsigned)bytes); g_overflow_logged = 1; }
        g_n = 0; return;
    }
    perf_count(PC_DRAW_CALL, 1);
    GeVertex *mem = (GeVertex *)((uint8_t *)g_pool + g_pool_used);
    memcpy(mem, g_batch, bytes); g_pool_used += bytes;
    sceKernelDcacheWritebackRange(mem, bytes);
    const GpuDrawState *s = &g_batch_state;
    const int prim = g_batch_prim ? GU_LINES : GU_TRIANGLES;
    const int probe = g_perf_geprobe, probe_verts = g_n, probe_line = g_batch_prim;
    if (!s->textured) {
        texture_state(0);
        if (s->semi) blend_mode(s->abr); else blend_off();
        sceGuDrawArray(prim, VTYPE, g_n, 0, mem);
    } else if (!bind_texture(s)) {                        /* textured: one pass, the GE reads texels and palette in place */
        if (s->semi) blend_mode(s->abr); else blend_off();
        sceGuDrawArray(prim, VTYPE, g_n, 0, mem);
    }
    if (probe) probe_batch(s, mem, probe_verts, probe_line);
    g_n = 0;
}

/* -1 = same batch, else the PerfWhy of the first difference */
static int state_break(const GpuDrawState *a, const GpuDrawState *b)
{
    if (a->textured != b->textured) return PW_TEXTURED;
    if (a->semi != b->semi || (a->semi && a->abr != b->abr)) return PW_BLEND;
    if (!a->textured) return -1;
    /* Only what changes the GE binding breaks a batch.  u/v offsets and the texture window are already baked into each vertex, and the offset is
     * fixed by (image, page), so they never need a break of their own. */
    if (a->img != b->img) return PW_TEX_IMAGE;
    if (a->page.px != b->page.px || a->page.py != b->page.py || a->page.mode != b->page.mode) return PW_TEX_PAGE;
    if (a->page.mode != 2 && (a->clut_x != b->clut_x || a->clut_y != b->clut_y)) return PW_TEX_CLUT;
    return -1;
}
static void flush_why(int why) { if (g_n) { perf_why((PerfWhy)why); flush(); } }

static inline int window_coord(int c, int mask, int off) { return mask ? ((c & ~(mask * 8)) | ((off & mask) * 8)) : c; }
static void emit(const GpuDrawState *s0, int prim, const GpuVertex *const *v, int count)
{
    GpuDrawState s = *s0;
    s.img = -1; s.u_off = 0; s.v_off = 0;
    if (s.textured && prim == 0) {
        const TexPage *p = &s.page;
        if (texture_locate(p, window_coord(v[0]->u, p->win_mask_x, p->win_off_x), window_coord(v[0]->v, p->win_mask_y, p->win_off_y), &s.img, &s.u_off, &s.v_off)) {
            if (g_unmapped++ < 4) de_log("[ge] textured primitive with no image under page %d,%d mode %d: skipped", p->px, p->py, p->mode);
            return;                                                                    /* nothing was ever uploaded there: fully transparent */
        }
    }
    if (g_n) {
        const int why = prim != g_batch_prim ? PW_PRIM : g_n + count > BATCH_CAP ? PW_CAP : state_break(&s, &g_batch_state);
        if (why >= 0) flush_why(why);
    }
    if (!g_n) { g_batch_state = s; g_batch_prim = prim; }
    for (int i = 0; i < count; i++) {
        GeVertex *o = &g_batch[g_n++];
        int u = window_coord(v[i]->u, s.page.win_mask_x, s.page.win_off_x) + s.u_off, vv = window_coord(v[i]->v, s.page.win_mask_y, s.page.win_off_y) + s.v_off;
        if (u < 0) u = 0; if (vv < 0) vv = 0; if (u > 1023) u = 1023; if (vv > 1023) vv = 1023;
        o->u = (uint16_t)(u << 5); o->v = (uint16_t)(vv << 5);
        o->color = 0xff000000u | v[i]->rgb;
        o->x = v[i]->x; o->y = v[i]->y; o->z = 0; o->pad = 0;
    }
}
void gpu_ge_triangle(const GpuDrawState *s, const GpuVertex *a, const GpuVertex *b, const GpuVertex *c)
{ const int p = perf_enter(PB_GE_BUILD); const GpuVertex *v[3] = { a, b, c }; emit(s, 0, v, 3); perf_count(PC_TRIANGLE, 1); perf_leave(p); }
void gpu_ge_quad(const GpuDrawState *s, const GpuVertex *q)          /* q[0..3]: triangles (0,1,2) and (1,2,3), one batch check */
{ const int p = perf_enter(PB_GE_BUILD); const GpuVertex *v[6] = { &q[0], &q[1], &q[2], &q[1], &q[2], &q[3] }; emit(s, 0, v, 6); perf_count(PC_TRIANGLE, 2); perf_leave(p); }
void gpu_ge_line(const GpuDrawState *s, const GpuVertex *a, const GpuVertex *b)
{ const int p = perf_enter(PB_GE_BUILD); const GpuVertex *v[2] = { a, b }; emit(s, 1, v, 2); perf_count(PC_LINE, 1); perf_leave(p); }

void gpu_ge_fill(int x, int y, int w, int h, uint32_t rgb)
{
    GpuDrawState s; memset(&s, 0, sizeof s);
    const int x0 = x - R.offx, y0 = y - R.offy, x1 = x0 + w, y1 = y0 + h;           /* fills use absolute VRAM coordinates */
    GpuVertex a = { x0, y0, 0, 0, 0, 0, rgb }, b = { x1, y0, 0, 0, 0, 0, rgb }, c = { x0, y1, 0, 0, 0, 0, rgb }, d = { x1, y1, 0, 0, 0, 0, rgb };
    gpu_ge_triangle(&s, &a, &b, &c); gpu_ge_triangle(&s, &b, &c, &d);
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

void gpu_ge_present(void)
{
    flush_why(PW_PRESENT);
    const uint32_t used = g_pool_used;
    const uint32_t t0 = sceKernelGetSystemTimeLow();
    int perf_prev = perf_enter(PB_GE);
    sceGuFinish();
    perf_leave(perf_prev);
    perf_prev = perf_enter(PB_GESYNC);
    sceGuSync(0, 0);
    perf_leave(perf_prev);
    de_trace(LC_GE, "present: pool %u/%u bytes, GE done in %u us, area x %u..%u y1=%u", used, POOL_BYTES, sceKernelGetSystemTimeLow() - t0, (uint32_t)R.x0, (uint32_t)R.x1, (uint32_t)R.y1);
    /* Triple buffered, non-blocking flip: the finished buffer is shown at the next vblank (NEXTFRAME) and the GE draws the next frame into the third
     * buffer, so the game thread never waits for a refresh here - the game's own frame-pacing loop sets the rate. */
    perf_prev = perf_enter(PB_PRESENT);
    sceDisplaySetFrameBuf((void *)((uintptr_t)sceGeEdramGetAddr() + (uintptr_t)g_draw_slot * FRAME_BYTES), FRAME_STRIDE, PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
    g_draw_slot = (g_draw_slot + 1) % 3;
    perf_leave(perf_prev);
    perf_prev = perf_enter(PB_GE);
    g_pool_used = 0; g_overflow_logged = 0; g_unmapped = 0;
    images_new_frame();
    start_list();
    perf_leave(perf_prev);
    perf_frame();
}

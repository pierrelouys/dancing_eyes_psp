/* gpu_ge.c - primitives -> Graphics Engine.  The PSX screen (640x240 etc.) is mapped by the GE's own projection/viewport matrices to
 * the 480x272 display, the draw offset is the view matrix, the draw area is the scissor, textures are composed pages (gpu_images.c) and
 * semi-transparency uses the GE blend unit with fixed factors.  Vertices are batched per state and sent as one draw call.
 * @service gpu */
#include "perf.h"
#include "gpu.h"
#include "gme.h"
#include "de_log.h"
#include <pspkernel.h>
#include <pspgu.h>
#include <pspdisplay.h>
#include <pspge.h>
#include "loader.h"
#include "reloc_apply.h"
#include <malloc.h>
#include <string.h>

#define VTYPE        (GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_3D)
#define SCREEN_W     480
#define SCREEN_H     272
#define POOL_BYTES   ((GME_VERTS + GME_SEMI_VERTS) * sizeof(GeVertex))
#define LIST_WORDS   65536
#define FRAME_STRIDE 512
#define FRAME_BYTES  (FRAME_STRIDE * SCREEN_H * 2)          /* 5551: the console frame buffer is 15-bit too */
#define DEPTH_OFFSET (2u * FRAME_BYTES)          /* 16-bit depth buffer, after the two frame buffers */
#define KEEP_OFFSET  (DEPTH_OFFSET + FRAME_STRIDE * SCREEN_H * 2u)   /* frozen frame under the pause menu */
#define OVERLAY_OFFSET (KEEP_OFFSET + FRAME_BYTES)                   /* 64 KiB for the menu's own texture */
_Static_assert(OVERLAY_OFFSET + 0x10000u <= 0x200000u, "VRAM layout");
/* Two halves of display list + vertex pool: the GE reads the frame sent at the last present while the next one is built in the other half
 * (by this CPU: the list; by the executor: the vertices).  A partition block, allocated after the guest block. */
#define LIST_BYTES   (LIST_WORDS * 4u)
_Static_assert(2u * POOL_BYTES <= DATAROM_HOLE_BYTES, "vertex pools no longer fit the data-ROM hole");
static uint8_t *g_lists;                                   /* the two display lists: a partition block */
static GeVertex *g_pools;                                  /* the two vertex pools: in the guest block's data-ROM hole (no memory of their own) */
static unsigned int *g_list;                               /* the half being built */
static GeVertex *g_pool;
static int g_half;
static int g_ge_busy;                                      /* a list was sent and not yet waited for */
static volatile int g_flip_pending;                        /* flip to g_flip_addr when the GE finishes */
static void *g_flip_addr;
static void use_half(int half)
{
    g_half = half;
    g_list = (unsigned int *)(g_lists + (uint32_t)half * LIST_BYTES);
    g_pool = g_pools + (uint32_t)half * (GME_VERTS + GME_SEMI_VERTS);
}
static struct { int x0, y0, x1, y1, offx, offy, w, h; } R = { 0, 0, 639, 239, 0, 0, 640, 240 };
static int g_view_dirty = 1, g_overflow_logged;
static int g_started;                                      /* the frame lists are built unstalled (GU_SEND) */
static float g_proj[16] __attribute__((aligned(16))), g_view[16] __attribute__((aligned(16))), g_model[16] __attribute__((aligned(16)));

static void z_forget(void);
/* GE state already sent in this list: a draw that needs the same state sends nothing */
static const void *g_bound_page, *g_bound_clut;
int gpu_ge_linear = 1;                                     /* texture filter, 1 bilinear / 0 nearest (pause menu) */
static int g_bound_mode = -1, g_blend_state = -2, g_tex_enabled = -1, g_texfunc_set;           /* blend: -1 off, 0..3 abr */
static void state_forget(void) { g_bound_page = 0; g_bound_clut = 0; g_bound_mode = -1; g_blend_state = -2; g_tex_enabled = -1; g_texfunc_set = 0; z_forget(); }
static int g_z_state = -1;                                 /* 0 off, 1 test + write, 2 test only */
static void depth_state(int s)
{
    if (s == g_z_state) return;
    if (s) { sceGuEnable(GU_DEPTH_TEST); sceGuDepthMask(s == 2 ? GU_TRUE : GU_FALSE); sceGuDepthFunc(s == 2 ? GU_GEQUAL : GU_GREATER); } else sceGuDisable(GU_DEPTH_TEST);
    g_z_state = s;
}
static void z_forget(void) { g_z_state = -1; }
static int g_draw_slot;                                    /* frame buffer (0..1, FRAME_BYTES apart in VRAM) the GE draws into */
static int g_frame_open;                                   /* depth cleared for this list */
static volatile unsigned g_flip_vcount;
static unsigned g_present_no;
static uint32_t g_bg, g_bg_stamp = ~0u;
static void start_list(void) { sceGuStart(GU_SEND, g_list); g_view_dirty = 1; state_forget(); sceGuDrawBufferList(GU_PSM_5551, (void *)(uintptr_t)(g_draw_slot * FRAME_BYTES), FRAME_STRIDE); }

/* Show the finished frame.  Runs from the GE finish interrupt, or from ge_wait() if that got there first. */
static __attribute__((no_instrument_function)) void flip_if_pending(void)
{
    const int intr = sceKernelCpuSuspendIntr();
    if (g_flip_pending) {
        g_flip_pending = 0;
        sceDisplaySetFrameBuf(g_flip_addr, FRAME_STRIDE, PSP_DISPLAY_PIXEL_FORMAT_5551, PSP_DISPLAY_SETBUF_NEXTFRAME);
        g_flip_vcount = sceDisplayGetVcount();
    }
    sceKernelCpuResumeIntr(intr);
}
static __attribute__((no_instrument_function)) void ge_finished(int id) { (void)id; flip_if_pending(); }

/* wait until the GE is done with everything sent */
static void ge_wait(void)
{
    if (!g_ge_busy) return;
    const int perf_prev = perf_enter(PB_GESYNC);
    sceGuSync(GU_SYNC_FINISH, GU_SYNC_WAIT);
    perf_leave(perf_prev);
    flip_if_pending();
    g_ge_busy = 0;
}
/* the buffer about to be drawn into stays on screen until the vblank after a flip */
static void wait_flipped(void) { if (sceDisplayGetVcount() == g_flip_vcount) sceDisplayWaitVblankStart(); }

/* The frame's list is built unstalled and handed to the GE in one go: at present, or earlier only when the CPU needs the result.
 * One list is in flight at most.  flip: show this frame when the GE has drawn it. */
static void send_list(void *flip)
{
    ge_wait();
    wait_flipped();
    const int perf_prev = perf_enter(PB_GE);
    sceGuFinish();
    if (flip) { g_flip_addr = flip; g_flip_pending = 1; }
    sceGuSendList(GU_TAIL, g_list, 0);
    g_ge_busy = 1;
    perf_leave(perf_prev);
}
static void kick_and_wait(void) { send_list(0); ge_wait(); }

int gpu_ge_init(void)
{
    g_lists = gpu_partition_alloc("gelist", 2u * LIST_BYTES);   /* not the heap: every heap byte sits below the guest block (main.c) */
    if (!g_lists) { de_log("[ge] display list allocation of %u bytes FAILED", (unsigned)(2u * LIST_BYTES)); return -1; }
    g_pools = (GeVertex *)((uint8_t *)loader_map()->datarom + DATAROM_HOLE_OFFSET);   /* 64 KiB aligned; the loader ran before this */
    sceKernelDcacheWritebackInvalidateRange(g_lists, 2u * LIST_BYTES);
    sceKernelDcacheWritebackInvalidateRange(g_pools, 2u * POOL_BYTES);
    use_half(0);
    de_log("[ge] init: 2 x display list %u KiB at %08x, 2 x vertex pool %u KiB at %08x", (unsigned)(LIST_BYTES / 1024u), (unsigned)(uintptr_t)g_lists, (unsigned)(POOL_BYTES / 1024u), (unsigned)(uintptr_t)g_pools);
    gme_init(g_pool);
    gme_begin(GME_NEWFRAME); gme_submit();
    memset(g_model, 0, sizeof g_model); g_model[0] = g_model[5] = g_model[10] = g_model[15] = 1.0f;
    sceGuInit();                                                              /* GE bring-up: 480x272 ABGR5551 double buffer in VRAM, no depth */
    sceGuSetCallback(GU_CALLBACK_FINISH, ge_finished);
    sceGuStart(GU_DIRECT, g_list);
    sceGuDrawBuffer(GU_PSM_5551, (void *)0, FRAME_STRIDE);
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
    g_started = 1;
    sceGuShadeModel(GU_SMOOTH);
    sceGuDisable(GU_DEPTH_TEST); sceGuDisable(GU_CULL_FACE); sceGuDisable(GU_LIGHTING); sceGuDisable(GU_CLIP_PLANES);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST); sceGuTexWrap(GU_REPEAT, GU_REPEAT); sceGuTexOffset(0.0f, 0.0f);
    sceGuAlphaFunc(GU_GREATER, 0, 0xff);
    sceGuSetMatrix(GU_MODEL, (const ScePspFMatrix4 *)g_model);
    de_log("[ge] GE up: 480x272 ABGR5551, frame stride %u, display buffer at VRAM +%x", FRAME_STRIDE, (unsigned)FRAME_BYTES);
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
    if (changed) { sceGuTexFlush(); perf_count(PC_TEX_BIND, 1); }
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
    kick_and_wait();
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
void gpu_ge_set_background(uint32_t rgb) { g_bg = 0xff000000u | rgb; g_bg_stamp = g_present_no; }

/* one run of the executor's vertices: bind its state and draw it */
static void draw_run(const GmeRun *run, const GeVertex *v, int semi)
{
    const uint32_t key = run->key;
    const int n = (int)run->count, textured = key & GE_TEXTURED, mode = (key >> GE_MODE_SHIFT) & 3;
    const void *page = 0, *clut = 0;
    if (textured) {                                          /* first: composing a page may queue transfers or restart the list */
        page = texture_page((key >> GE_PX_SHIFT) & 15, (key >> GE_PY_SHIFT) & 3, mode);
        if (!page) return;
        if (mode != 2) {
            const int c = key >> GE_CLUT_SHIFT;
            clut = texture_clut((c & 63) * 16, (c >> 6) & 1023, mode == 0 ? 16 : 256);
            if (!clut) return;
        }
    }
    frame_open();
    if (g_view_dirty) update_view();
    if (textured) bind_texture(page, mode, clut); else texture_state(0);
    if (semi) blend_mode((key >> GE_ABR_SHIFT) & 3); else blend_off();
    depth_state(key & GE_NOZ ? 0 : semi ? 2 : 1);
    perf_count(PC_DRAW_CALL, 1);
    if (key & GE_LINE) perf_count(PC_LINE, n / 2); else perf_count(PC_TRIANGLE, n / 3);
    draw(key & GE_LINE ? GU_LINES : GU_TRIANGLES, n, v);
    if (g_perf_geprobe) probe_batch(key, (const GeVertex *)((uintptr_t)v | 0x40000000u), n);
}

/* ---- UI and messages at whole-number scale ----------------------------------------------------------------------------------------
 * A 640x240 picture stretched to 480x272 (x 0.75, y 1.133) drops and doubles texels unevenly.  GE_HUD quads (UI and messages only, see
 * gpu_ui_family) are instead drawn every second column's width, every row (640 wide), with the menu's filter (bilinear averages each
 * column pair), about the centre they would have had: nothing moves.  Touching quads of one family (glyphs, the two halves of a banner,
 * STAGE and its number) scale about one shared centre.  The score at the top right is drawn at 1.5 times that size, from a fixed corner.
 * These runs wait for present(), when whole groups are known; the depth test keeps the opaque ones layered. */
#define HUD_QUADS  768
#define HUD_GAP_X  16
#define HUD_GAP_Y  2
/* game screen coordinates: digits 489..633 x 8..19, rule under them, SCORE label 507..635 x 22..33 */
#define SCORE_MIN_X 480
#define SCORE_MAX_Y 36
#define SCORE_RIGHT 635
#define SCORE_TOP   8
typedef struct { int16_t x0, y0, x1, y1; } HudBox;
static HudBox g_hud_box[HUD_QUADS];                        /* per quad, then per group at its root */
static uint16_t g_hud_parent[HUD_QUADS];
static uint8_t g_hud_family[HUD_QUADS];                    /* 0: the score, not grouped */
static int g_hud_run_family;                               /* set by hud_walk for the quads it is passing */
static int g_hud_ox, g_hud_oy, g_hud_divx, g_hud_divy;

static int hud_root(int i)
{
    while (g_hud_parent[i] != i) i = g_hud_parent[i] = g_hud_parent[g_hud_parent[i]];
    return i;
}
static HudBox hud_quad_box(const GeVertex *v)
{
    HudBox b = { 32767, 32767, -32768, -32768 };
    for (int i = 0; i < 6; i++) {
        const int16_t x = (int16_t)v[i].xy, y = (int16_t)(v[i].xy >> 16);
        if (x < b.x0) b.x0 = x;
        if (x > b.x1) b.x1 = x;
        if (y < b.y0) b.y0 = y;
        if (y > b.y1) b.y1 = y;
    }
    return b;
}
static int hud_touch(const HudBox *a, const HudBox *b)
{ return a->x0 <= b->x1 + HUD_GAP_X && b->x0 <= a->x1 + HUD_GAP_X && a->y0 <= b->y1 + HUD_GAP_Y && b->y0 <= a->y1 + HUD_GAP_Y; }

/* every GE_HUD quad of this frame, opaque then semi-transparent; returns how many there are */
static int hud_walk(void (*fn)(GeVertex *, int))
{
    GmeShared *const s = GME_SH;
    GeVertex *const pool = (GeVertex *)((uintptr_t)g_pool | 0x40000000u);      /* uncached: the ME wrote these */
    int q = 0;
    for (int semi = 0; semi < 2; semi++) {
        const uint32_t n = semi ? s->nsruns : s->nruns;
        for (uint32_t i = 0; i < n; i++) {
            const GmeRun r = semi ? s->sruns[i] : s->runs[i];
            if (!(r.key & GE_HUD)) continue;
            GeVertex *const v = pool + (semi ? GME_VERTS : 0u) + r.first;
            g_hud_run_family = gpu_ui_family(r.key);
            for (uint32_t k = 0; k + 6u <= r.count; k += 6u) fn(v + k, q++);
        }
    }
    return q;
}
static int hud_is_score(const HudBox *b, int family)
{ return family == 201 && b->x0 + g_hud_ox >= SCORE_MIN_X && b->y1 + g_hud_oy <= SCORE_MAX_Y; }
static void hud_collect(GeVertex *v, int q)
{
    if (q >= HUD_QUADS) return;
    const HudBox b = hud_quad_box(v);
    g_hud_box[q] = b;
    g_hud_family[q] = hud_is_score(&b, g_hud_run_family) ? 0 : (uint8_t)g_hud_run_family;
    g_hud_parent[q] = (uint16_t)q;
}

/* HUD quads come without the bilinear half-texel inset (exact at 2:1 and 1:1); one that stays stretched needs it back against seams */
static void hud_inset(GeVertex *v)
{
    for (int shift = 0; shift <= 16; shift += 16) {
        uint32_t lo = 0xffffu, hi = 0;
        for (int i = 0; i < 6; i++) {
            const uint32_t t = (v[i].uv >> shift) & 0xffffu;
            if (t < lo) lo = t;
            if (t > hi) hi = t;
        }
        if (hi - lo < 16u) continue;
        const int far_edge = !(((hi - lo) >> 4) & 1u);         /* odd span: the far edge already names the last texel */
        for (int i = 0; i < 6; i++) {
            const uint32_t t = (v[i].uv >> shift) & 0xffffu;
            if (t == lo) v[i].uv += 8u << shift;
            else if (t == hi && far_edge) v[i].uv -= 8u << shift;
        }
    }
}
/* rewrite one quad from draw-offset game coordinates to PSP pixels */
static void hud_place(GeVertex *v, int q)
{
    const int keep = q >= HUD_QUADS;                           /* no room to group it: stretched */
    const int score = !keep && !g_hud_family[q];
    HudBox b = { 0, 0, 0, 0 };
    int left = 0, top = 0, num = 1, den = 1;
    if (keep) {
        if (gpu_ge_linear) hud_inset(v);
    } else if (score) {                                        /* one fixed mapping: digits, rule and label stay aligned */
        num = 3; den = 2;                                      /* not a whole number: needs the inset against bleeding */
        if (gpu_ge_linear) hud_inset(v);
        b.x0 = (int16_t)(SCORE_RIGHT - g_hud_ox); b.y0 = (int16_t)(SCORE_TOP - g_hud_oy);
        left = SCORE_RIGHT * 480 / R.w; top = SCORE_TOP * 272 / R.h;
    } else {                                                   /* group's top left on the PSP: its centre stays where the stretch puts it */
        b = g_hud_box[hud_root(q)];
        left = ((b.x0 + b.x1 + 2 * g_hud_ox) * 480 / R.w - (b.x1 - b.x0) / g_hud_divx) / 2;
        top  = ((b.y0 + b.y1 + 2 * g_hud_oy) * 272 / R.h - (b.y1 - b.y0) / g_hud_divy) / 2;
    }
    for (int i = 0; i < 6; i++) {
        const int x = (int16_t)v[i].xy, y = (int16_t)(v[i].xy >> 16);
        const int nx = keep ? (x + g_hud_ox) * 480 / R.w : left + (x - b.x0) * num / (den * g_hud_divx);
        const int ny = keep ? (y + g_hud_oy) * 272 / R.h : top + (y - b.y0) * num / (den * g_hud_divy);
        v[i].xy = (uint32_t)(uint16_t)nx | (uint32_t)(uint16_t)ny << 16;
    }
}
static void hud_layout(void)
{
    g_hud_ox = R.offx - R.x0; g_hud_oy = R.offy - R.y0;
    g_hud_divx = R.w >= 640 ? 2 : 1; g_hud_divy = R.h >= 480 ? 2 : 1;
    int n = hud_walk(hud_collect);
    if (!n) return;
    if (n > HUD_QUADS) n = HUD_QUADS;
    for (int i = 1; i < n; i++) {
        if (!g_hud_family[i]) continue;
        for (int j = 0; j < i; j++) {
            if (g_hud_family[i] != g_hud_family[j] || !hud_touch(&g_hud_box[i], &g_hud_box[j])) continue;
            const int a = hud_root(i), b = hud_root(j);
            if (a != b) g_hud_parent[a] = (uint16_t)b;
        }
    }
    for (int i = 0; i < n; i++) {                              /* group bounds, at the roots */
        HudBox *const r = &g_hud_box[hud_root(i)];
        const HudBox b = g_hud_box[i];
        if (b.x0 < r->x0) r->x0 = b.x0;
        if (b.y0 < r->y0) r->y0 = b.y0;
        if (b.x1 > r->x1) r->x1 = b.x1;
        if (b.y1 > r->y1) r->y1 = b.y1;
    }
    hud_walk(hud_place);
}

/* switch between the game's mapping and PSP pixels */
static void hud_mode(int on)
{
    static __typeof__(R) game;
    static int active;
    if (on == active) return;
    active = on;
    if (on) {
        game = R;
        R.x0 = R.y0 = R.offx = R.offy = 0; R.x1 = 479; R.y1 = 271; R.w = 480; R.h = 272;
    } else R = game;
    g_view_dirty = 1;
}

/* The executor keeps appending to its last run across fences, so remember how far this frame has been drawn. */
static uint32_t g_run_next, g_verts_drawn;
/* Opaque runs so far into the list, in order.  The queue is empty here, so the run list is stable. */
void gpu_ge_fence(void)
{
    gme_wait();
    GmeShared *const s = GME_SH;
    const uint32_t n = s->nruns;
    if (!n) return;
    const int perf_prev = perf_enter(PB_GE);
    for (uint32_t i = g_run_next; i < n; i++) {
        GmeRun r = s->runs[i];
        if (r.key & GE_HUD) continue;                          /* drawn at present */
        if (r.first < g_verts_drawn) {
            const uint32_t done = g_verts_drawn - r.first;
            if (done >= r.count) continue;
            r.first += done; r.count -= done;
        }
        draw_run(&r, g_pool + r.first, 0);
    }
    g_run_next = n - 1u;                                      /* it may still grow */
    g_verts_drawn = s->nv;
    perf_leave(perf_prev);
}

void gpu_ge_sync(void) { kick_and_wait(); start_list(); }
void gpu_ge_copy(const void *src, int sx, int src_stride, void *dst, int dx, int dst_stride, int w, int h)
{
    if (sceGuCheckList() > LIST_WORDS / 2) gpu_ge_sync();       /* many uploads between two presents (scene loads) */
    sceGuCopyImage(GU_PSM_5551, sx, 0, w, h, src_stride, (void *)src, dx, 0, dst_stride, dst);
    sceGuTexSync();
    g_bound_page = 0;                                          /* texels changed: rebind and TexFlush */
}

void gpu_ge_fill(int x, int y, int w, int h, uint32_t rgb)
{
    const int x0 = x - R.offx, y0 = y - R.offy;           /* fills use absolute VRAM coordinates */
    GmeCmd *c = gme_begin(GME_FILL);
    c->key = GE_NOZ;
    c->z = GME_Z_KEEP;                                     /* does not disturb the depth of a packet being linked */
    c->w[0] = (uint16_t)x0; c->w[1] = (uint16_t)(x0 + w); c->w[2] = (uint32_t)(uint16_t)y0 << 16; c->w[3] = (uint32_t)(uint16_t)(y0 + h) << 16;
    c->w[4] = 0xff000000u | rgb;
    gme_submit();
}

void gpu_ge_set_area(int x0, int y0, int x1, int y1)
{ if (x0 == R.x0 && y0 == R.y0 && x1 == R.x1 && y1 == R.y1) return; gpu_ge_fence(); R.x0 = x0; R.y0 = y0; R.x1 = x1; R.y1 = y1; g_view_dirty = 1; }
void gpu_ge_set_offset(int x, int y)
{ if (x == R.offx && y == R.offy) return; gpu_ge_fence(); R.offx = x; R.offy = y; g_view_dirty = 1; }
void gpu_ge_set_display(int width, int height)
{ if (width == R.w && height == R.h) return; gpu_ge_fence(); R.w = width; R.h = height; g_view_dirty = 1; }
int gpu_ge_inside_area(int x, int y, int w, int h) { return x >= R.x0 && y >= R.y0 && x + w - 1 <= R.x1 && y + h - 1 <= R.y1; }
int gpu_ge_touches_area(int x, int y, int w, int h) { return x <= R.x1 && y <= R.y1 && x + w - 1 >= R.x0 && y + h - 1 >= R.y0; }

void gpu_ge_flush(void) { if (g_started) gpu_ge_fence(); }

void gpu_ge_present(void)
{
    gpu_ge_fence();
    GmeShared *const s = GME_SH;
    const int perf_semi = perf_enter(PB_GE);                 /* semi-transparent: in submission order, depth tested, no depth writes */
    hud_layout();
    for (uint32_t i = 0; i < s->nruns; i++) {
        const GmeRun r = s->runs[i];
        if (r.key & GE_HUD) { hud_mode(1); draw_run(&r, g_pool + r.first, 0); }
    }
    for (uint32_t i = 0; i < s->nsruns; i++) {
        const GmeRun r = s->sruns[i];
        hud_mode((r.key & GE_HUD) != 0);
        draw_run(&r, g_pool + GME_VERTS + r.first, 1);
    }
    hud_mode(0);
    perf_leave(perf_semi);
    const uint32_t used = (s->nv + s->ns) * sizeof(GeVertex);
    if (s->dropped && !g_overflow_logged) { g_overflow_logged = 1; de_log("[ge] vertex pool or run list full: %u primitives dropped", (unsigned)s->dropped); }
    de_trace(LC_GE, "present: pool %u/%u bytes, area x %u..%u y1=%u", used, (unsigned)POOL_BYTES, (uint32_t)R.x0, (uint32_t)R.x1, (uint32_t)R.y1, 0);
    send_list((void *)((uintptr_t)sceGeEdramGetAddr() + (uintptr_t)g_draw_slot * FRAME_BYTES));   /* no wait: the GE draws while the next frame is made */
    int perf_prev = perf_enter(PB_PRESENT);
    g_draw_slot ^= 1;
    g_frame_open = 0; g_present_no++;
    perf_leave(perf_prev);
    perf_prev = perf_enter(PB_GE);
    use_half(g_half ^ 1);                                    /* last used two presents ago: send_list() waited for it */
    s->verts = g_pool;                                       /* the queue is empty (fence above): safe to move the output */
    s->nv = s->ns = s->nruns = s->nsruns = s->dropped = 0;
    g_run_next = g_verts_drawn = 0;
    __asm__ volatile ("sync" ::: "memory");
    gme_begin(GME_NEWFRAME); gme_submit();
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
    sceGuCopyImage(GU_PSM_5551, 0, 0, SCREEN_W, SCREEN_H, FRAME_STRIDE, vram_at(from), 0, 0, FRAME_STRIDE, vram_at(to));
    sceGuTexSync();
}
void gpu_ge_overlay_begin(void)
{
    sceGuFinish();                                           /* the list present() opened: nothing in it, never sent */
    ge_wait();                                               /* the frame to keep must be drawn and flipped to */
    wait_flipped();
    sceGuStart(GU_DIRECT, g_list);
    frame_copy((uint32_t)(g_draw_slot ^ 1) * FRAME_BYTES, KEEP_OFFSET);
    sceGuFinish(); sceGuSync(0, 0);
}
void gpu_ge_overlay_open(void)
{
    sceGuStart(GU_DIRECT, g_list);
    sceGuDrawBufferList(GU_PSM_5551, (void *)(uintptr_t)((uint32_t)g_draw_slot * FRAME_BYTES), FRAME_STRIDE);
    frame_copy(KEEP_OFFSET, (uint32_t)g_draw_slot * FRAME_BYTES);
}
void gpu_ge_overlay_show(void)
{
    sceGuFinish(); sceGuSync(0, 0);
    sceDisplaySetFrameBuf(vram_at((uint32_t)g_draw_slot * FRAME_BYTES), FRAME_STRIDE, PSP_DISPLAY_PIXEL_FORMAT_5551, PSP_DISPLAY_SETBUF_NEXTFRAME);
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


/* gpu.h - the System 11 GPU (PsyQ libgpu's GP0/GP1/DMA2/DMA6 interface) implemented on the PSP Graphics Engine.
 * The game's libgpu driver routines are replaced natively (gpu_libgpu.c) and call this renderer with whole packets.
 * Nothing is rasterised on the CPU: every primitive becomes a GE draw call; there is no VRAM mirror: textures are sampled in place from the game's own buffers (gpu_images.c). */
#ifndef GPU_H
#define GPU_H
#include <stdint.h>

void *gpu_partition_alloc(const char *name, uint32_t bytes);     /* 64-byte aligned block from the user partition (not the heap); 0 on failure */

/* ---- gpu_images.c : native image store (no VRAM mirror). Positions are console VRAM halfword coordinates (1024x1024) ---- */
int      images_init(void);
void     images_new_frame(void);
uint32_t images_epoch(void);                                  /* bumps whenever any image is added or replaced */
int      image_find(int hx, int hy);                                  /* newest image under a halfword position, -1 = none */
void     vram_store_block(int x, int y, int w, int h, uint16_t *dst);       /* whole-rect download (guest StoreImage) */
int      vram_load_block(int x, int y, int w, int h, const uint16_t *src);   /* whole-rect upload (guest LoadImage) */
void     vram_fill(int x, int y, int w, int h, uint16_t color);
void     vram_copy(int sx, int sy, int dx, int dy, int w, int h);

/* texture pages: one composed 256x256 page per (px 0..15 x64, py 0..3 x256, mode 0=4bit 1=8bit 2=15bit), in main RAM */
const void *texture_page(int px, int py, int mode);           /* needs an open GE list; 0 = no memory */
const void *texture_clut(int clut_x, int clut_y, int entries);   /* palette row in place; 0 = not uploaded */

/* ---- gpu_ge.c : primitives -> GE ---- */
typedef struct { uint32_t uv, color, xy, z; } GeVertex;   /* GE layout: u | v<<16 (1/16 texel), 0xAABBGGRR, x | y<<16, 0 */
/* draw state packed in one word: two primitives share a batch iff their keys are equal */
#define GE_TEXTURED    1u
#define GE_SEMI        2u
#define GE_ABR_SHIFT   2
#define GE_LINE        16u
#define GE_MODE_SHIFT  5
#define GE_PX_SHIFT    7
#define GE_PY_SHIFT    11
#define GE_NOZ         0x8000u                              /* no depth test or write (VRAM fills) */
/* Depth value = the game's own layer key (table slot 0 = nearest), one per polygon: forced layers and per-object biases come out as on the
 * console.  Returned as a 16-bit 2D vertex z (depth - 32768); depth runs 65535 .. 15, never 0 (GU_GREATER would reject it). */
static inline uint32_t gpu_z_from_slot(uint32_t slot)
{
    if (slot > 4095u) slot = 4095u;
    return (uint16_t)(32767 - (int32_t)(slot * 16u));
}
extern uint32_t gpu_ge_z;                                    /* z of the packet being drawn */
extern uint8_t gpu_slot_links[4096];                          /* links made into each table slot this frame */
/* A polygon drawn at its slot's own depth without going through gpu_link: what is linked into the slot afterwards lies under it, as on the console. */
static inline void gpu_slot_take(uint32_t slot) { if (slot < 4096u && !gpu_slot_links[slot]) gpu_slot_links[slot] = 1; }
void gpu_link(const void *entry, const uint32_t *packet);
void gpu_link_chain(const void *entry, const uint32_t *first, const uint32_t *last);
void gpu_link_slot(const uint32_t *packet, int32_t slot);
void gpu_link_two_slots(const uint32_t *p0, int32_t s0, const uint32_t *p1, int32_t s1);
void gpu_ge_set_background(uint32_t rgb);
#define GE_CLUT_SHIFT  16                                   /* the packet's clut attribute */
int  gpu_ge_init(void);
extern int gpu_ge_linear;                                    /* 1 bilinear, 0 nearest; takes effect on the next list */
void gpu_ge_set_area(int x0, int y0, int x1, int y1);
void gpu_ge_set_offset(int x, int y);
void gpu_ge_set_display(int width, int height);
GeVertex *gpu_ge_reserve(uint32_t key, int count);          /* room for count vertices in the batch of this state; 0 = pool full, drop */
void gpu_ge_copy(const void *src, int sx, int src_stride, void *dst, int dx, int dst_stride, int w, int h);   /* GE block transfer, halfwords */
void gpu_ge_sync(void);                                      /* wait until everything queued so far has been drawn */
void gpu_ge_fill(int x, int y, int w, int h, uint32_t rgb);                                      /* GP0 02, ignores blending */
void gpu_ge_present(void);                                                                       /* finish the frame's list, swap, restart */
void gpu_ge_flush(void);                 /* send the batched primitives to the list now */
int  gpu_ge_inside_area(int x, int y, int w, int h);
int  gpu_ge_touches_area(int x, int y, int w, int h);

/* ---- still picture under a menu (pause.c).  Between two frames only: right after gpu_ge_present() ---- */
void *gpu_ge_overlay_vram(void);         /* 64 KiB of VRAM nothing else uses (CPU pointer, uncached) */
void gpu_ge_overlay_begin(void);         /* keep a copy of the frame on screen */
void gpu_ge_overlay_open(void);          /* open a list on the hidden buffer, the kept frame already in it */
void gpu_ge_overlay_show(void);          /* finish it and flip */
void gpu_ge_overlay_end(void);           /* the kept frame back into both buffers; the game's list is open again */

/* ---- gpu_prim.c : native renderer front end (no GP0/GP1/DMA register model) ---- */
void     gpu_init(void);
void     gpu_reset(void);
void     gpu_display_command(uint32_t word);                    /* what a GP1 write meant: display on/off, display start = present, display mode */
uint32_t gpu_get_info(uint32_t type);
uint32_t gpu_status(void);
void     gpu_run_packet(const uint32_t *w, uint32_t n);        /* n words of drawing commands, executed in place */
void     gpu_clear_rect(int x, int y, int w, int h, uint32_t rgb);   /* ClearImage / FILL: rgb = 0x00BBGGRR */
void     gpu_copy_rect(int sx, int sy, int dx, int dy, int w, int h);   /* MoveImage */
/* ---- model polygons: batched screen-space runs ---- */
typedef struct { uint32_t key, count, pad[2]; } ModelRun;     /* run header in the model space: 16 bytes = 1 vertex */
extern ModelRun *gpu_model_run;                                   /* open run, 0 = none */
extern uint8_t  *gpu_model_at, *gpu_model_lim;                    /* next free byte / end of this frame index's model space */
void     gpu_ge_model_object(uint32_t frame);                                     /* start of one object's polygons */
GeVertex *gpu_ge_model_reserve(uint32_t key, int n);             /* n vertices to fill in the model space; 0 = full */
void     gpu_ge_model_end(void);                                                  /* draw the open run */
int      gpu_texture_window_active(void);
/* Vertex u,v are in 1/16 texel.  Bilinear reads half a texel around the sample point, so a primitive whose edges sit on texel boundaries
 * reads the neighbouring art or transparent black (dark seam lines): keep its u,v half a texel inside the texels it names.  Nearest: unchanged. */
static inline int gpu_uv_clamp(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }
/* a polygon's corners (t[0..2], and t[5] for a quad), on entry in whole texels.  Packets do not say whether the far edge names the last texel
 * (odd span, e.g. 0..15) or one past it (even span, 0..16). */
static inline __attribute__((always_inline)) void gpu_uv_fit(GeVertex *t, int corners)
{
    int u0 = 255, v0 = 255, u1 = 0, v1 = 0;
    for (int i = 0; i < corners; i++) {
        const uint32_t uv = t[i < 3 ? i : 5].uv;
        const int u = (int)(uv & 0xffffu), v = (int)(uv >> 16);
        if (u < u0) u0 = u;
        if (u > u1) u1 = u;
        if (v < v0) v0 = v;
        if (v > v1) v1 = v;
    }
    int ul = 0, vl = 0, uh = 0x7fff, vh = 0x7fff;
    if (gpu_ge_linear) {
        ul = u0 * 16 + 8; uh = u1 * 16 + (((u1 - u0) & 1) ? 8 : -8); if (uh < ul) uh = ul;
        vl = v0 * 16 + 8; vh = v1 * 16 + (((v1 - v0) & 1) ? 8 : -8); if (vh < vl) vh = vl;
    }
    for (int i = 0; i < corners; i++) {
        GeVertex *const d = &t[i < 3 ? i : 5];
        const int u = (int)(d->uv & 0xffffu) * 16, v = (int)(d->uv >> 16) * 16;
        d->uv = (uint32_t)gpu_uv_clamp(u, ul, uh) | (uint32_t)gpu_uv_clamp(v, vl, vh) << 16;
    }
}
/* Claim the cache lines that start in [at, next) without reading them from RAM (CACHE 0x18, create dirty exclusive: a store miss would
 * first fill the line).  Everything in [at, lim) must be free: so the unwritten rest of the last line holds nothing live. */
static inline void claim_lines(const uint8_t *at, const uint8_t *next, const uint8_t *lim)
{
    for (uintptr_t l = ((uintptr_t)at + 63u) & ~(uintptr_t)63u; l < (uintptr_t)next && l + 64u <= (uintptr_t)lim; l += 64u)
        __asm__ volatile ("cache 0x18, 0(%0)" : : "r"(l) : "memory");
}
/* same as gpu_ge_model_reserve, with the common case (open run, same state, room left) inline */
static inline __attribute__((always_inline)) GeVertex *gpu_model_take(uint32_t key, int n)
{
    ModelRun *const run = gpu_model_run;
    uint8_t *const at = gpu_model_at, *const next = at + (uint32_t)n * sizeof(GeVertex);
    if (!run || run->key != key || next > gpu_model_lim) return gpu_ge_model_reserve(key, n);
    run->count += (uint32_t)n;
    gpu_model_at = next;
    claim_lines(at, next, gpu_model_lim);
    return (GeVertex *)at;
}

#endif

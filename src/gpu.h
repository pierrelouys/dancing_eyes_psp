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
#define GE_HUD         0x2000u                              /* 2D element: drawn at whole-number scale (gpu_ge.c) */
#define GE_NOZ         0x8000u                              /* no depth test or write (VRAM fills) */
/* Depth value = the game's own layer key (table slot 0 = nearest), one per polygon: forced layers and per-object biases come out as on the
 * console.  Returned as a 16-bit 2D vertex z (depth - 32768); depth runs 65535 .. 15, never 0 (GU_GREATER would reject it). */
static inline uint32_t gpu_z_from_slot(uint32_t slot)
{
    if (slot > 4095u) slot = 4095u;
    return (uint16_t)(32767 - (int32_t)(slot * 16u));
}
void gpu_link(const void *entry, const uint32_t *packet);
void gpu_link_chain(const void *entry, const uint32_t *first, const uint32_t *last);
void gpu_link_slot(const uint32_t *packet, int32_t slot);
void gpu_link_two_slots(const uint32_t *p0, int32_t s0, const uint32_t *p1, int32_t s1);
void gpu_ge_set_background(uint32_t rgb);
#define GE_CLUT_SHIFT  16                                   /* the packet's clut attribute */
int  gpu_ge_init(void);
/* Which 2D quads are UI or messages, told by their palette: every label, banner and the font has a 16-colour palette of its own in the
 * column x = 640, rows 200..253 (the TIM bank of the flash ROM).  247 (namco logo) and 255 (title art) are pictures.  Returns 0 for
 * anything else, otherwise a family: only quads of one family are scaled about a shared centre (gpu_ge.c). */
static inline int gpu_ui_family(uint32_t key)
{
    const uint32_t clut = key >> GE_CLUT_SHIFT, row = (clut >> 6) & 1023u;
    if (!(key & GE_TEXTURED) || ((key >> GE_MODE_SHIFT) & 3u) || (clut & 63u) != 640u / 16u) return 0;
    if (row < 200u || row > 253u || row == 247u) return 0;
    if (row == 201u || row == 202u) return 201;            /* in-game panel: labels, digits, rules */
    if (row == 244u || row == 245u) return 244;            /* STAGE and its number */
    if (row >= 204u && row <= 219u) return 204;            /* how-to-play box, its text and button pictures */
    if (row == 220u || row == 221u || row == 228u) return 220;   /* bonus banners and their digits */
    return (int)row;
}
extern int gpu_ge_linear;                                    /* 1 bilinear, 0 nearest; takes effect on the next list */
void gpu_ge_set_area(int x0, int y0, int x1, int y1);
void gpu_ge_set_offset(int x, int y);
void gpu_ge_set_display(int width, int height);
void gpu_ge_fence(void);                 /* wait for the queue and put what it produced into the display list */
void gpu_ge_copy(const void *src, int sx, int src_stride, void *dst, int dx, int dst_stride, int w, int h);   /* GE block transfer, halfwords */
void gpu_ge_sync(void);                                      /* wait until everything queued so far has been drawn */
void gpu_ge_fill(int x, int y, int w, int h, uint32_t rgb);                                      /* GP0 02, ignores blending */
void gpu_ge_present(void);                                                                       /* finish the frame's list, swap, restart */
void gpu_ge_flush(void);                 /* fence before texture memory changes */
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
void     gpu_mark_drawn(void);                                  /* a model job was queued: this frame has something to show */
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
#endif

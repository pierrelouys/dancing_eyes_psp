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
typedef struct { uint32_t uv, color, xy, z; } GeVertex;   /* GE layout: u | v<<16 (texels), 0xAABBGGRR, x | y<<16, 0 */
/* draw state packed in one word: two primitives share a batch iff their keys are equal */
#define GE_TEXTURED    1u
#define GE_SEMI        2u
#define GE_ABR_SHIFT   2
#define GE_LINE        16u
#define GE_MODE_SHIFT  5
#define GE_PX_SHIFT    7
#define GE_PY_SHIFT    11
#define GE_CLUT_SHIFT  16                                   /* the packet's clut attribute */
int  gpu_ge_init(void);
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

/* ---- gpu_prim.c : native renderer front end (no GP0/GP1/DMA register model) ---- */
void     gpu_init(void);
void     gpu_reset(void);
void     gpu_display_command(uint32_t word);                    /* what a GP1 write meant: display on/off, display start = present, display mode */
uint32_t gpu_get_info(uint32_t type);
uint32_t gpu_status(void);
void     gpu_run_packet(const uint32_t *w, uint32_t n);        /* n words of drawing commands, executed in place */
void     gpu_draw_ordering_table(uint32_t head);                /* walk a linked list of packets (DrawOTag / PutDrawEnv) */
void     gpu_clear_ordering_table(uint32_t last, uint32_t count);   /* ClearOTag: last = last entry, descending links */
void     gpu_clear_rect(int x, int y, int w, int h, uint32_t rgb);   /* ClearImage / FILL: rgb = 0x00BBGGRR */
void     gpu_copy_rect(int sx, int sy, int dx, int dy, int w, int h);   /* MoveImage */
#endif

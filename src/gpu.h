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

typedef struct { uint8_t px, py, mode, win_mask_x, win_mask_y, win_off_x, win_off_y, pad; } TexPage;   /* px 0..15 (x64), py 0..3 (x256), mode 0=4bit 1=8bit 2=15bit */
typedef struct { const void *pixels; const void *clut; int psm; int clut_entries; int w, h, stride; } TexBinding;   /* w,h pow2 texture size, stride in texels */
int  texture_locate(const TexPage *page, int u, int v, int16_t *img, int16_t *u_off, int16_t *v_off);   /* image under a texel + sampling offsets; -1 = no data */
int  texture_prepare(const TexPage *page, int clut_x, int clut_y, int img, TexBinding *out);   /* needs an open GE list; 0 = ok */

/* ---- gpu_ge.c : primitives -> GE ---- */
typedef struct { int16_t x, y; uint16_t u, v; uint8_t pad0, pad1; uint32_t rgb; } GpuVertex;      /* u,v 0..511: sprites may run past texel 255 and wrap */           /* rgb = 0x00BBGGRR as on the console */
typedef struct { uint8_t textured, semi, abr; TexPage page; uint16_t clut_x, clut_y; int16_t img, u_off, v_off; } GpuDrawState;   /* img/u_off/v_off are filled by the GE layer */
int  gpu_ge_init(void);
void gpu_ge_set_area(int x0, int y0, int x1, int y1);
void gpu_ge_set_offset(int x, int y);
void gpu_ge_set_display(int width, int height);
void gpu_ge_triangle(const GpuDrawState *s, const GpuVertex *a, const GpuVertex *b, const GpuVertex *c);
void gpu_ge_quad(const GpuDrawState *s, const GpuVertex *q4);
void gpu_ge_line(const GpuDrawState *s, const GpuVertex *a, const GpuVertex *b);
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

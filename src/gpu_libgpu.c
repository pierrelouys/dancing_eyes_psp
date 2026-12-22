/* gpu_libgpu.c - the game's PsyQ libgpu reimplemented natively (called through entry patches, see kernel_traps.c).
 * The game's own driver queues GP0/GP1/DMA2 words; these take the call's arguments and go straight to the renderer (gpu_prim.c), so
 * no part of libgpu touches a GPU register any more.  Everything completes before the call returns, so the driver's command queue,
 * its timeouts and DrawSync's waiting have no counterpart.  Arguments are already host pointers (the game image is relocated).
 * @host 0x80077f18 LoadImage(RECT *r, u_long *data)   @host 0x80077f74 StoreImage(RECT *r, u_long *data)
 * @host 0x800781f4 DrawOTag(u_long *ot)   @host 0x80077e8c ClearImage(RECT *r, u_char r, g, b)   @host 0x80077fd0 MoveImage(RECT *r, int x, int y)
 * @host 0x800792a0 driver LoadImage body   @host 0x800794f0 driver StoreImage body
 * @host 0x80079790 driver GP1 write   @host 0x800797c4 driver GP0 word array   @host 0x80079810 driver start OT   @host 0x80078fc0 driver ClearOTag
 * @host 0x80079854 driver GetGPUinfo   @host 0x80078fa8 driver GetGPUstat   @host 0x80079dac driver reset   @host 0x80079f64 driver DrawSync
 * @host 0x800798a8 driver queue (run now)   @host 0x80079884 driver queue, no data   @host 0x80079b0c driver queue executor */
#include "gpu.h"
#include "de_log.h"
#include "loader.h"
#include <string.h>

typedef struct { int16_t x, y, w, h; } GuestRect;

uint32_t guest_load_image(const GuestRect *r, const uint16_t *data)
{
    if (vram_load_block(r->x, r->y, r->w, r->h, data)) { de_log("[libgpu] LoadImage %d,%d %dx%d failed", r->x, r->y, r->w, r->h); return (uint32_t)-1; }
    return 0;
}

uint32_t guest_store_image(const GuestRect *r, uint16_t *data) { vram_store_block(r->x, r->y, r->w, r->h, data); return 0; }
uint32_t guest_clear_image(const GuestRect *r, uint32_t red, uint32_t green, uint32_t blue)
{
    gpu_clear_rect(r->x, r->y, r->w, r->h, (red & 0xff) | ((green & 0xff) << 8) | ((blue & 0xff) << 16));
    return 0;
}
uint32_t guest_move_image(const GuestRect *r, int x, int y) { gpu_copy_rect(r->x, r->y, x, y, r->w, r->h); return 0; }
uint32_t guest_draw_otag(const uint32_t *ot) { (void)ot; return 0; }        /* nothing to walk */
uint32_t guest_draw_env(const uint32_t *packet) { gpu_run_packet(packet + 1, packet[0] >> 24); return 0; }

/* ---- libgpu driver routines (the table at guest 0x800b8730), entered through the patches in kernel_traps.c ---- */
#define GUEST_GP1_SHADOW 0x8020ef70u                        /* byte table of the last display command per number, read back by the driver's getctl2 */
typedef uint32_t (*GuestCall)(uint32_t, uint32_t);

uint32_t guest_ops_gpu_cw(uint32_t word)                    /* 0x80079790: display command + shadow byte */
{
    gpu_display_command(word);
    loader_map()->ram[(GUEST_GP1_SHADOW - 0x80000000u) + (word >> 24)] = (uint8_t)word;
    return 0;
}
uint32_t guest_ops_send_words(const uint32_t *words, uint32_t count)   /* 0x800797c4: an array of drawing commands */
{
    gpu_run_packet(words, count);
    return 0;
}
uint32_t guest_ops_start_otag(const uint32_t *ot)          /* 0x80079810: run an ordering table */
{
    (void)ot;
    return 0;
}
uint32_t guest_ops_clear_otag(const uint32_t *table, uint32_t count)   /* 0x80078fc0 ClearOTag core: reverse-linked table of count entries */
{
    (void)table; (void)count;
    return 0;
}
uint32_t guest_ops_get_info(uint32_t type) { return gpu_get_info(type) & 0xffffffu; }                                     /* 0x80079854 */
uint32_t guest_ops_get_status(void) { return gpu_status(); }                                                             /* 0x80078fa8 */
uint32_t guest_ops_reset(uint32_t mode)                    /* 0x80079dac: mode 0 resets the renderer and the shadow table; the return is the GPU kind the driver reports (3) */
{
    if (mode == 0) { gpu_reset(); memset(loader_map()->ram + (GUEST_GP1_SHADOW - 0x80000000u), 0, 256); }
    return 3;
}
uint32_t guest_ops_sync(uint32_t mode) { (void)mode; return 0; }                                                        /* 0x80079f64: nothing is ever pending, no entries are queued */
uint32_t guest_ops_addque(GuestCall fn, uint32_t arg, uint32_t size, uint32_t arg2)   /* 0x800798a8: the queue is always empty, so the call runs at once (arg still points at the caller's data) */
{
    (void)size;
    if (!fn) return (uint32_t)-1;
    fn(arg, arg2);
    return 0;
}
uint32_t guest_ops_addque2(GuestCall fn, uint32_t arg, uint32_t arg2) { return guest_ops_addque(fn, arg, 0, arg2); }     /* 0x80079884 */
uint32_t guest_ops_exeque(void) { return 0; }                                                                            /* 0x80079b0c */

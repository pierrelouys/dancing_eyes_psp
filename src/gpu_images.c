/* gpu_images.c - native PSP image store.  There is no console VRAM mirror and no fixed texel pool: every GP0 A0 / DMA2 upload becomes an image
 * record whose texels sit in their own partition block (the game reuses its upload buffer while the texture stays live), a VRAM copy is an
 * alias into the source image's block, and a fill is a colour record.  A texture page that is drawn from is composed once in main RAM by
 * GE block transfers (see "texture pages" below); 4/8-bit textures are never expanded.  Blocks are freed a frame after their last image is superseded.  CLUTs are
 * read by the GE in place from the palette rows (each row made opaque once, in place: bit 15 set on non-zero entries).  15-bit pages are sampled in place too: the image's own
 * block is converted once (0x0000 stays transparent, every other texel gets bit 15 = opaque), there is no window or conversion buffer.  @service gpu */
#include "perf.h"
#include "gpu.h"
#include "de_log.h"
#include <pspkernel.h>
#include <pspgu.h>
#include <string.h>

#define IMG_MAX      1024
#define FIND_CACHE   256

typedef struct { int16_t x, y; uint16_t w, h, stride, color; uint32_t seq; uint8_t live, fill, lead, conv15; int16_t blk; uint16_t *ext; } Image;   /* ext: 16-byte-aligned base of the game's texels; lead: halfwords from ext to column 0 of row 0 (0..7); stride in halfwords; fill: solid colour, no texels */
/* texel storage: one partition block per live upload, shared by the aliases a MoveImage makes, freed a frame after the last user is gone (the GE may still read it) */
#define BLK_MAX 1280
typedef struct { SceUID uid; uint32_t dead_frame; uint16_t refs; uint8_t state; } Block;     /* state: 0 free, 1 live, 2 dying */
static Block g_blk[BLK_MAX];
typedef struct { int hx, hy, img; uint32_t epoch; } FindEntry;

static Image g_img[IMG_MAX];
static uint32_t g_seq, g_epoch = 1, g_frame = 1, g_tick;
static FindEntry g_find[FIND_CACHE];
static uint32_t g_miss_logged, g_fill_tex_logged, g_copy_logged, g_conflict_logged;

void *gpu_partition_alloc(const char *name, uint32_t bytes)
{
    const SceUID id = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, name, PSP_SMEM_Low, bytes + 64, NULL);
    if (id < 0) return 0;
    return (void *)(((uintptr_t)sceKernelGetBlockHeadAddr(id) + 63u) & ~(uintptr_t)63u);
}

int images_init(void) { return 0; }
uint32_t images_epoch(void) { return g_epoch; }
void images_new_frame(void)
{
    g_frame++;
    for (int i = 0; i < BLK_MAX; i++) if (g_blk[i].state == 2 && g_blk[i].dead_frame + 1u < g_frame) { sceKernelFreePartitionMemory(g_blk[i].uid); g_blk[i].state = 0; }
}
static int blk_new(uint32_t bytes, uint16_t **ptr)
{
    for (int i = 0; i < BLK_MAX; i++) if (!g_blk[i].state) {
        const SceUID id = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "gpuimg", PSP_SMEM_Low, bytes + 64, NULL);
        if (id < 0) { de_log("[img] out of memory for a %u byte upload", (unsigned)bytes); return -1; }
        g_blk[i] = (Block){ id, 0, 1, 1 };
        *ptr = (uint16_t *)(((uintptr_t)sceKernelGetBlockHeadAddr(id) + 63u) & ~(uintptr_t)63u);
        return i;
    }
    de_log("[img] block table full");
    return -1;
}
/* ---- spatial index: 32x32 grid of 32x32-halfword cells, each listing the live images that touch it (replaces the scan of all IMG_MAX slots).
 * A cell that ever holds more than CELL_IDS images counts the extras in `over` and is then looked up by the full scan. ---- */
#define CELL_IDS 16
typedef struct { uint16_t n, over; uint16_t id[CELL_IDS]; } Cell;
static Cell g_cell[32 * 32];
static void index_add(int id)
{
    const Image *m = &g_img[id];
    for (int cy = m->y >> 5; cy <= (m->y + m->h - 1) >> 5; cy++)
        for (int cx = m->x >> 5; cx <= (m->x + m->w - 1) >> 5; cx++) {
            Cell *c = &g_cell[cy * 32 + cx];
            if (c->n < CELL_IDS) c->id[c->n++] = (uint16_t)id; else c->over++;
        }
}
static void index_remove(int id)
{
    const Image *m = &g_img[id];
    for (int cy = m->y >> 5; cy <= (m->y + m->h - 1) >> 5; cy++)
        for (int cx = m->x >> 5; cx <= (m->x + m->w - 1) >> 5; cx++) {
            Cell *c = &g_cell[cy * 32 + cx];
            int i = 0; while (i < c->n && c->id[i] != id) i++;
            if (i < c->n) c->id[i] = c->id[--c->n]; else if (c->over) c->over--;
        }
}
static void image_release(Image *m)
{
    index_remove((int)(m - g_img));
    m->live = 0;
    if (m->blk >= 0 && --g_blk[m->blk].refs == 0) { g_blk[m->blk].state = 2; g_blk[m->blk].dead_frame = g_frame; }
    m->blk = -1;
}

/* ---- lookup: newest image containing a halfword position ---- */
int image_find(int hx, int hy)
{
    hx &= 1023; hy &= 1023;
    FindEntry *e = &g_find[(hx * 31 + hy * 7) & (FIND_CACHE - 1)];
    if (e->epoch == g_epoch && e->hx == hx && e->hy == hy) return e->img;
    int best = -1; uint32_t bs = 0;
    const Cell *c = &g_cell[(hy >> 5) * 32 + (hx >> 5)];
    if (!c->over) {
        for (int k = 0; k < c->n; k++) {
            const Image *m = &g_img[c->id[k]];
            if (m->seq >= bs && hx >= m->x && hx < m->x + m->w && hy >= m->y && hy < m->y + m->h) { best = c->id[k]; bs = m->seq; }
        }
    } else
    for (int i = 0; i < IMG_MAX; i++) {
        const Image *m = &g_img[i];
        if (m->live && m->seq >= bs && hx >= m->x && hx < m->x + m->w && hy >= m->y && hy < m->y + m->h) { best = i; bs = m->seq; }
    }
    *e = (FindEntry){ hx, hy, best, g_epoch };
    return best;
}
static inline uint16_t *image_base(const Image *m) { return m->ext; }
/* the GE wants 16-byte-aligned texture rows: keep the aligned-down base and remember how many halfwords the data starts after it */
static void image_point(Image *m, const uint16_t *p, int stride)
{
    const uintptr_t a = (uintptr_t)p & ~(uintptr_t)15;
    m->ext = (uint16_t *)a; m->lead = (uint8_t)(((uintptr_t)p - a) >> 1); m->stride = (uint16_t)stride;
}
static inline uint16_t *image_row(const Image *m, int y) { return image_base(m) + m->lead + (uint32_t)(y - m->y) * m->stride; }

/* Gather a rect from whatever images cover it (StoreImage read-back only).  out may be NULL (signature only).  Uncovered texels stay 0 (transparent). */
static uint32_t gather_rect(uint16_t *out, int ostride, int hx, int hy, int w, int h)
{
    uint32_t sig = 17;
    for (int r = 0; r < h; r++) {
        const int y = (hy + r) & 1023;
        int x = hx & 1023, left = w, col = 0;
        while (left > 0) {
            const int id = image_find(x, y);
            int chunk = 1024 - x < left ? 1024 - x : left;
            if (id < 0) { if (out) memset(out + r * ostride + col, 0, (size_t)chunk * 2); sig = sig * 2654435761u + 1; if (!g_miss_logged) { g_miss_logged = 1; de_log("[img] gather: no image at %d,%d (transparent)", x, y); } }
            else {
                const Image *m = &g_img[id];
                if (x + chunk > m->x + m->w) chunk = m->x + m->w - x;
                sig = sig * 2654435761u + m->seq + 2;
                if (out) {
                    uint16_t *d = out + r * ostride + col;
                    if (m->fill) { for (int i = 0; i < chunk; i++) d[i] = m->color; }
                    else memcpy(d, image_row(m, y) + (x - m->x), (size_t)chunk * 2);
                }
            }
            x = (x + chunk) & 1023; col += chunk; left -= chunk;
        }
    }
    return sig;
}

/* Console transparency is "texel == 0x0000"; every other texel is opaque, whatever its bit 15 (STP) says.  The GE reads bit 15 as alpha, so texel
 * words and palette entries get bit 15 set when any of their low 15 bits is set.  In place, two texels per word, idempotent (aliases of one block may
 * all convert), no side buffer. */
static void make_opaque(uint16_t *p, int n)
{
    if (((uintptr_t)p & 2) && n > 0) { p[0] = p[0] ? (uint16_t)(p[0] | 0x8000) : 0; p++; n--; }
    uint32_t *wp = (uint32_t *)p;
    for (int i = n >> 1; i > 0; i--, wp++) { const uint32_t x = *wp; *wp = x | (((((x & 0x7fff7fffu) + 0x7fff7fffu) | x)) & 0x80008000u); }
    if (n & 1) { uint16_t *t = p + n - 1; *t = *t ? (uint16_t)(*t | 0x8000) : 0; }
}
static void image_convert_15bit(Image *m)
{
    for (int r = 0; r < m->h; r++) make_opaque(image_row(m, m->y + r), m->w);
    sceKernelDcacheWritebackRange(image_row(m, m->y), (uint32_t)m->h * m->stride * 2);
    m->conv15 = 1;
}
/* Console transparency is "texel == 0x0000"; every other palette entry is opaque whatever its bit 15 (STP) says, but the GE reads bit 15 as alpha.
 * Each palette row gets bit 15 set on its non-zero entries IN PLACE (its own image block, no buffer, no slot), once per upload of its image
 * (key: row address + image sequence; a table collision only repeats the idempotent conversion).  Two entries per word.  Timed for the profiler. */
typedef struct { const uint16_t *row; uint32_t seq; uint16_t n; } PaletteDone;
static PaletteDone g_pal_done[512];
static void palette_make_opaque(const Image *cm, uint16_t *pal, int n)
{
    PaletteDone *d = &g_pal_done[((uintptr_t)pal >> 5) & 511];
    if (d->row == pal && d->seq == cm->seq && d->n >= n) return;
    const uint32_t t0 = sceKernelGetSystemTimeLow();
    uint16_t *p = pal; int k = n;
    if (((uintptr_t)p & 2) && k > 0) { p[0] = p[0] ? (uint16_t)(p[0] | 0x8000) : 0; p++; k--; }
    uint32_t *wp = (uint32_t *)p;
    for (int i = k >> 1; i > 0; i--, wp++) { const uint32_t x = *wp; *wp = x | (((((x & 0x7fff7fffu) + 0x7fff7fffu) | x)) & 0x80008000u); }
    if (k & 1) { uint16_t *t = p + k - 1; *t = *t ? (uint16_t)(*t | 0x8000) : 0; }
    sceKernelDcacheWritebackRange(pal, (uint32_t)n * 2);
    *d = (PaletteDone){ pal, cm->seq, (uint16_t)n };
    perf_clut_note((uint32_t)n, sceKernelGetSystemTimeLow() - t0);
}

/* ---- image creation ---- */
static void pages_patch(const Image *m);
static int image_new(int x, int y, int w, int h)
{
    gpu_ge_flush();                                                           /* descriptors may be recycled: finish batched draws first */
    for (int i = 0; i < IMG_MAX; i++) if (!g_img[i].live) {
        g_img[i] = (Image){ .x = (int16_t)x, .y = (int16_t)y, .w = (uint16_t)w, .h = (uint16_t)h, .blk = -1 };
        return i;
    }
    de_log("[img] image table full");
    return -1;
}
static void image_commit(int slot)
{
    Image *m = &g_img[slot];
    for (int i = 0; i < IMG_MAX; i++) {                                       /* drop images the new one completely covers */
        Image *o = &g_img[i];
        if (i != slot && o->live && o->x >= m->x && o->y >= m->y && o->x + o->w <= m->x + m->w && o->y + o->h <= m->y + m->h) image_release(o);
    }
    m->seq = ++g_seq; m->live = 1; index_add(slot); g_epoch++;
    pages_patch(m);
}

/* LoadImage(rect, data): the texels are kept in their own 64-byte-aligned block (rows padded to 16 bytes), because the game reuses its buffer */
int vram_load_block(int x, int y, int w, int h, const uint16_t *src)
{
    if (w <= 0 || h <= 0) return -1;
    const int full = w;
    x &= 1023; y &= 1023;
    if (x + w > 1024) w = 1024 - x;
    if (y + h > 1024) h = 1024 - y;
    const int stride = (w + 7) & ~7;
    uint16_t *mem;
    const int blk = blk_new((uint32_t)stride * h * 2, &mem);
    if (blk < 0) return -1;
    for (int r = 0; r < h; r++) {
        memcpy(mem + (size_t)r * stride, src + (size_t)r * full, (size_t)w * 2);
        if (stride > w) memset(mem + (size_t)r * stride + w, 0, (size_t)(stride - w) * 2);
    }
    sceKernelDcacheWritebackRange(mem, (uint32_t)stride * h * 2);
    const int id = image_new(x, y, w, h);
    if (id < 0) { g_blk[blk].refs = 0; g_blk[blk].state = 2; g_blk[blk].dead_frame = g_frame; return -1; }
    g_img[id].ext = mem; g_img[id].lead = 0; g_img[id].stride = (uint16_t)stride; g_img[id].blk = (int16_t)blk;
    image_commit(id);
    return 0;
}
void vram_store_block(int x, int y, int w, int h, uint16_t *dst)
{
    if (w > 0 && h > 0) gather_rect(dst, w, x, y, w, h);
}
void vram_fill(int x, int y, int w, int h, uint16_t color)
{
    x &= 1023; y &= 1023;
    if (x + w > 1024) w = 1024 - x;
    if (y + h > 1024) h = 1024 - y;
    if (w <= 0 || h <= 0) return;
    const int id = image_new(x, y, w, h);
    if (id < 0) return;
    g_img[id].fill = 1; g_img[id].color = color;
    image_commit(id);
}
/* MoveImage: the destination is an alias into the rows of the one image that holds the whole source rect */
void vram_copy(int sx, int sy, int dx, int dy, int w, int h)
{
    sx &= 1023; sy &= 1023; dx &= 1023; dy &= 1023;
    if (dx + w > 1024) w = 1024 - dx;
    if (dy + h > 1024) h = 1024 - dy;
    if (sx + w > 1024) w = 1024 - sx;
    if (sy + h > 1024) h = 1024 - sy;
    if (w <= 0 || h <= 0) return;
    const int id = image_find(sx, sy);
    if (id < 0 || image_find(sx + w - 1, sy) != id || image_find(sx, sy + h - 1) != id || image_find(sx + w - 1, sy + h - 1) != id) {
        if (!g_copy_logged++) de_log("[img] VRAM copy %d,%d %dx%d: source rect is not inside one image - copy dropped", sx, sy, w, h);
        return;
    }
    const Image src = g_img[id];
    if (src.x + src.w < sx + w || src.y + src.h < sy + h) { if (!g_copy_logged++) de_log("[img] VRAM copy %d,%d %dx%d: source rect leaves its image - copy dropped", sx, sy, w, h); return; }
    const int nid = image_new(dx, dy, w, h);
    if (nid < 0) return;
    Image *n = &g_img[nid];
    if (src.fill) { n->fill = 1; n->color = src.color; }
    else { image_point(n, image_row(&src, sy) + (sx - src.x), src.stride); n->blk = src.blk; g_blk[src.blk].refs++; }
    image_commit(nid);
}

const void *texture_clut(int clut_x, int clut_y, int n)   /* loaded by the GE straight from the palette row of its image */
{
    const int cid = image_find(clut_x, clut_y);
    const Image *cm = cid >= 0 ? &g_img[cid] : 0;
    if (!cm || cm->fill || clut_x + n > cm->x + cm->w || clut_y >= cm->y + cm->h) { if (!g_miss_logged++) de_log("[img] CLUT %d,%d x%d is not inside one image: draw skipped", clut_x, clut_y, n); return 0; }
    uint16_t *pal = image_row(cm, clut_y) + (clut_x - cm->x);
    palette_make_opaque(cm, pal, n);
    return pal;
}

/* ---- texture pages ----
 * The game uploads its textures as many small rects.  Sampling them where they lie costs one GE texture switch (and one draw call) per rect, so a
 * page that is drawn from is composed once into a main-RAM buffer of its own (never VRAM) and every draw from that page shares it.  The GE does
 * the copying (block transfer, in display-list order), so later uploads patch the page without the CPU touching texels or waiting. */
typedef struct { uint16_t *pix; uint8_t px, py, mode; } Page;
static Page g_page[3 * 4 * 16];
static uint8_t g_page_used[3 * 4 * 16];          /* indices of allocated pages */
static int g_pages;

static void page_blit(const Page *pg, const Image *m)
{
    const int pw = 64 << pg->mode, y0 = pg->py * 256;
    const int oy0 = m->y > y0 ? m->y : y0, oy1 = m->y + m->h < y0 + 256 ? m->y + m->h : y0 + 256;
    if (oy0 >= oy1) return;
    for (int rx = pg->px * 64; rx > pg->px * 64 - 2048; rx -= 1024) {          /* second pass: a 15-bit page at the right edge wraps to x 0 */
        const int ox0 = m->x > rx ? m->x : rx, ox1 = m->x + m->w < rx + pw ? m->x + m->w : rx + pw;
        if (ox0 >= ox1) continue;
        uint16_t *dst = pg->pix + (oy0 - y0) * pw;
        if (m->fill) {                                                          /* rare: a solid rect in texture memory */
            gpu_ge_sync();
            uint16_t *u = (uint16_t *)((uintptr_t)dst | 0x40000000u) + (ox0 - rx);
            for (int y = oy0; y < oy1; y++, u += pw) for (int x = 0; x < ox1 - ox0; x++) u[x] = pg->mode == 2 && m->color ? (uint16_t)(m->color | 0x8000) : m->color;
        } else {
            const int sx = m->lead + (ox0 - m->x);
            gpu_ge_copy(m->ext + (oy0 - m->y) * m->stride + (sx & ~7), sx & 7, m->stride, dst, ox0 - rx, pw, ox1 - ox0, oy1 - oy0);
        }
    }
}
static void pages_patch(const Image *m)
{
    for (int i = 0; i < g_pages; i++) {
        const Page *pg = &g_page[g_page_used[i]];
        const int x0 = pg->px * 64, x1 = x0 + (64 << pg->mode), y0 = pg->py * 256;
        if (m->y >= y0 + 256 || m->y + m->h <= y0) continue;
        if (!(m->x < x1 && m->x + m->w > x0) && !(m->x < x1 - 1024)) continue;
        if (pg->mode == 2 && !m->fill && !m->conv15) image_convert_15bit((Image *)m);
        page_blit(pg, m);
    }
}
static void page_compose(const Page *pg)          /* every live image over the page, oldest first */
{
    static uint16_t order[IMG_MAX];
    int n = 0;
    for (int i = 0; i < IMG_MAX; i++) if (g_img[i].live) {
        int k = n++;
        while (k && g_img[order[k - 1]].seq > g_img[i].seq) { order[k] = order[k - 1]; k--; }
        order[k] = (uint16_t)i;
    }
    const int x0 = pg->px * 64, x1 = x0 + (64 << pg->mode), y0 = pg->py * 256;
    for (int i = 0; i < n; i++) {
        Image *m = &g_img[order[i]];
        if (m->y >= y0 + 256 || m->y + m->h <= y0) continue;
        if (!(m->x < x1 && m->x + m->w > x0) && !(m->x < x1 - 1024)) continue;
        if (pg->mode == 2 && !m->fill && !m->conv15) image_convert_15bit(m);
        page_blit(pg, m);
    }
}
const void *texture_page(int px, int py, int mode)
{
    const int key = (mode * 4 + py) * 16 + px;
    Page *pg = &g_page[key];
    if (pg->pix) return pg->pix;
    const int perf_prev = perf_enter(PB_TEX);
    const uint32_t bytes = (uint32_t)(64 << mode) * 256u * 2u;
    uint16_t *mem = gpu_partition_alloc("gpupage", bytes);
    if (!mem) de_log("[img] out of memory for texture page %d,%d mode %d", px, py, mode);
    else {
        memset(mem, 0, bytes);                               /* never uploaded = transparent */
        sceKernelDcacheWritebackInvalidateRange(mem, bytes);
        *pg = (Page){ mem, (uint8_t)px, (uint8_t)py, (uint8_t)mode };
        g_page_used[g_pages++] = (uint8_t)key;
        page_compose(pg);
    }
    perf_leave(perf_prev);
    return pg->pix;
}

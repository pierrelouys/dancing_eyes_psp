/* gpu_prim.c - the native renderer front end.  The game's ordering tables are walked here and every primitive packet is decoded
 * straight from guest RAM into GE draw calls (gpu_ge.c).  There is no GP0/GP1 register model, no DMA model and no command
 * state machine: libgpu's driver routines are replaced at their entry points (gpu_libgpu.c) and call into this file with whole
 * packets.  Display control (what GP1 did on the console) is a handful of direct calls.  @service gpu
 *
 * Ordering-table links are 24-bit offsets of *host* addresses (the native libgpu code stores `p & 0xffffff`), so a link resolves
 * inside the 16 MiB window that holds guest RAM (the loader keeps guest RAM inside one such window).
 * @host 0x80078fc0 ClearOTag core (gpu_clear_ordering_table)   @host 0x800781f4 DrawOTag (gpu_draw_ordering_table)
 */
#include "gpu.h"
#include "loader.h"
#include "perf.h"
#include "de_log.h"
#include "trace.h"
#include <string.h>

typedef struct {
    int tpx, tpy, abr, tmode;                                  /* texture page: x (x64), y (x256), blend mode, colour depth */
    int win_mask_x, win_mask_y, win_off_x, win_off_y;          /* texture window */
    int area_x0, area_y0, area_x1, area_y1, off_x, off_y;      /* drawing area and offset */
    int disp_enable, disp_x, disp_y, hres368, hres, vres480, interlace, dither;
    int drew_since_present, unknown_logged, mask_logged;
} PrimEnv;
static PrimEnv E;

static struct { uint32_t packets, tri, quad, rect, line, fill, vram_up, vram_copy, env, frames, drawn_frames; } S;   /* per-frame counters */

static inline int sx11(uint32_t w) { return (int32_t)(w << 21) >> 21; }
static inline int sy11(uint32_t w) { return (int32_t)(w << 5) >> 21; }

void gpu_reset(void)
{
    memset(&E, 0, sizeof E);
    E.area_x1 = 639; E.area_y1 = 239;
    gpu_ge_set_area(0, 0, 639, 239); gpu_ge_set_offset(0, 0); gpu_ge_set_display(640, 240);
}

/* ---- display control: what libgpu's GP1 writes meant ---- */
void gpu_display_command(uint32_t word)
{
    const uint32_t cmd = word >> 24;
    switch (cmd) {
    case 0x00: de_log("[gpu] ResetGraph reached the renderer"); gpu_reset(); break;
    case 0x03: E.disp_enable = !(word & 1); break;
    case 0x05:                                                                  /* display start: the frame the game finished goes on show */
        E.disp_x = word & 0x3ff; E.disp_y = (word >> 10) & 0x3ff;
        S.frames++;
        if (S.frames <= 120 || S.frames % 60 == 0)
            de_log("[gpu] frame %u: display %u,%u  tri=%u quad=%u rect=%u line=%u fill=%u up/copy=%u/%u env=%u packets=%u  %s", (unsigned)S.frames, (unsigned)E.disp_x, (unsigned)E.disp_y,
                   (unsigned)S.tri, (unsigned)S.quad, (unsigned)S.rect, (unsigned)S.line, (unsigned)S.fill, (unsigned)S.vram_up, (unsigned)S.vram_copy, (unsigned)S.env, (unsigned)S.packets,
                   E.drew_since_present ? "presented" : "nothing drawn (no present)");
        S.tri = S.quad = S.rect = S.line = S.fill = S.vram_up = S.vram_copy = S.env = S.packets = 0;
        if (E.drew_since_present) { gpu_ge_present(); E.drew_since_present = 0; S.drawn_frames++; }
        break;
    case 0x08: {
        static const int widths[4] = { 256, 320, 512, 640 };
        E.hres = word & 3; E.hres368 = (word >> 6) & 1; E.vres480 = (word >> 2) & 1; E.interlace = (word >> 5) & 1;
        de_log("[gpu] display mode %08x: %ux%u%s", (unsigned)word, (unsigned)(E.hres368 ? 368 : widths[E.hres]), (unsigned)(E.vres480 ? 480 : 240), E.interlace ? " interlaced" : "");
        gpu_ge_set_display(E.hres368 ? 368 : widths[E.hres], E.vres480 ? 480 : 240);
        break; }
    case 0x01: case 0x02: case 0x04: case 0x06: case 0x07: break;                /* command buffer / irq ack / dma direction / ranges: nothing to do without a bus */
    default:
        if (cmd < 0x10 || cmd >= 0x20) de_log("[gpu] unhandled display command %02x", (unsigned)cmd);
    }
}

uint32_t gpu_get_info(uint32_t type)                                              /* GetGPUinfo: the drawing environment as last set */
{
    switch (type & 7) {
    case 2: return (uint32_t)(E.win_mask_x | E.win_mask_y << 5 | E.win_off_x << 10 | E.win_off_y << 15);
    case 3: return (uint32_t)(E.area_x0 | E.area_y0 << 10);
    case 4: return (uint32_t)(E.area_x1 | E.area_y1 << 10);
    case 5: return (uint32_t)((E.off_x & 0x7ff) | (E.off_y & 0x7ff) << 11);
    case 7: return 2;                                                             /* GPU version */
    default: return 0;
    }
}

uint32_t gpu_status(void)                                                         /* GetGPUstat: always ready (everything completes before the call returns) */
{
    return 0x1c000000u | (uint32_t)(E.tpx & 15) | ((uint32_t)(E.tpy & 1) << 4) | ((uint32_t)(E.tpy >> 1) << 11) | ((uint32_t)E.abr << 5) | ((uint32_t)(E.tmode & 3) << 7)
         | ((uint32_t)E.dither << 9) | (1u << 25) | (uint32_t)E.hres << 17 | (uint32_t)E.hres368 << 16 | (uint32_t)(!E.disp_enable) << 23;
}

/* ---- primitives ---- */
static void set_texpage(uint32_t tp)
{
    E.tpx = tp & 15; E.tpy = ((tp >> 4) & 1) | (((tp >> 11) & 1) << 1);          /* System 11: bit 11 is the high texture-page Y bit (2 MB VRAM) */
    E.abr = (tp >> 5) & 3; E.tmode = (tp >> 7) & 3; if (E.tmode == 3) E.tmode = 2;
    E.dither = (tp >> 9) & 1;
}
static inline uint32_t state_key(int textured, int semi, uint32_t clut)
{
    uint32_t k = semi ? GE_SEMI | (uint32_t)E.abr << GE_ABR_SHIFT : 0;
    if (textured) {
        k |= GE_TEXTURED | (uint32_t)E.tmode << GE_MODE_SHIFT | (uint32_t)E.tpx << GE_PX_SHIFT | (uint32_t)E.tpy << GE_PY_SHIFT;
        if (E.tmode != 2) k |= clut << GE_CLUT_SHIFT;
    }
    return k;
}
static inline uint32_t pack_xy(uint32_t xy) { return (uint32_t)(uint16_t)sx11(xy) | (uint32_t)sy11(xy) << 16; }
/* packet u,v bytes -> the GE's u | v<<16, through the texture window when one is set */
static inline uint32_t pack_uv(uint32_t uv)
{
    uint32_t u = uv & 0xff, v = (uv >> 8) & 0xff;
    if (__builtin_expect((E.win_mask_x | E.win_mask_y) != 0, 0)) {
        if (E.win_mask_x) u = (u & ~(uint32_t)(E.win_mask_x * 8)) | (uint32_t)((E.win_off_x & E.win_mask_x) * 8);
        if (E.win_mask_y) v = (v & ~(uint32_t)(E.win_mask_y * 8)) | (uint32_t)((E.win_off_y & E.win_mask_y) * 8);
    }
    return u | v << 16;
}

static void prim_polygon(const uint32_t *w, uint32_t cmd)          /* POLY_F3/F4/FT3/FT4/G3/G4/GT3/GT4: packet -> GE vertices */
{
    const int quad = (cmd >> 3) & 1, tex = (cmd >> 2) & 1, gouraud = (cmd >> 4) & 1, semi = (cmd >> 1) & 1, raw = cmd & 1;
    const int stride = 1 + tex + gouraud;                          /* words per vertex */
    uint32_t clut = 0;
    if (tex) { clut = w[2] >> 16; set_texpage(w[2 + stride] >> 16); }
    if (quad) S.quad++; else S.tri++;
    E.drew_since_present = 1;
    GeVertex *o = gpu_ge_reserve(state_key(tex, semi, clut), quad ? 6 : 3);
    if (!o) return;
    const uint32_t flat = 0xff000000u | ((tex && raw) ? 0x808080u : (w[0] & 0xffffffu));
    const uint32_t *p = w + 1;
    for (int i = 0; i < (quad ? 4 : 3); i++, p += stride) {
        GeVertex *d = &o[i < 3 ? i : 5];
        d->color = (gouraud && i && !(tex && raw)) ? 0xff000000u | (p[-1] & 0xffffffu) : flat;
        d->xy = pack_xy(p[0]);
        d->uv = tex ? pack_uv(p[1]) : 0;
        d->z = 0;
    }
    if (quad) { o[3] = o[1]; o[4] = o[2]; }                        /* triangles (0,1,2) and (1,2,3) */
}

static void rect_tile(uint32_t key, int x, int y, int u, int v, int rw, int rh, uint32_t color)
{
    GeVertex *o = gpu_ge_reserve(key, 6);
    if (!o) return;
    const uint32_t l = (uint16_t)x, r = (uint16_t)(x + rw), t = (uint32_t)(uint16_t)y << 16, b = (uint32_t)(uint16_t)(y + rh) << 16;
    const uint32_t ul = (uint32_t)u, ur = (uint32_t)(u + rw), vt = (uint32_t)v << 16, vb = (uint32_t)(v + rh) << 16;
    o[0] = (GeVertex){ ul | vt, color, l | t, 0 }; o[1] = o[3] = (GeVertex){ ur | vt, color, r | t, 0 };
    o[2] = o[4] = (GeVertex){ ul | vb, color, l | b, 0 }; o[5] = (GeVertex){ ur | vb, color, r | b, 0 };
}
/* SPRT/TILE: sprites run past texel 255 and wrap (the page repeats: GE_REPEAT on a 256x256 page).  Cut into tiles of at most 256 texels per axis. */
static void prim_rect(const uint32_t *w, uint32_t cmd)
{
    const int tex = (cmd >> 2) & 1, semi = (cmd >> 1) & 1, raw = cmd & 1, size = (cmd >> 3) & 3;
    int k = 1; const uint32_t xy = w[k++], uv = tex ? w[k++] : 0;
    int rw, rh;
    if (size == 0) { rw = w[k] & 0x3ff; rh = (w[k] >> 16) & 0x1ff; } else rw = rh = size == 1 ? 1 : size == 2 ? 8 : 16;
    const uint32_t color = 0xff000000u | (((tex && raw) ? 0x808080u : w[0]) & 0xffffffu);
    const uint32_t first = pack_uv(uv);
    const int x = sx11(xy), y = sy11(xy), u = first & 0xff, vv = (first >> 16) & 0xff;
    S.rect++;
    const uint32_t key = state_key(tex, semi, uv >> 16);
    for (int oy = 0; oy < rh; oy += 256) {
        const int th = rh - oy > 256 ? 256 : rh - oy;
        for (int ox = 0; ox < rw; ox += 256) {
            const int tw = rw - ox > 256 ? 256 : rw - ox;
            rect_tile(key, x + ox, y + oy, (u + ox) & 255, (vv + oy) & 255, tw, th, color);
        }
    }
    E.drew_since_present = 1;
}

static void line_segment(uint32_t xy0, uint32_t rgb0, uint32_t xy1, uint32_t rgb1, int semi)
{
    S.line++;
    E.drew_since_present = 1;
    GeVertex *o = gpu_ge_reserve(state_key(0, semi, 0) | GE_LINE, 2);
    if (!o) return;
    o[0] = (GeVertex){ 0, 0xff000000u | (rgb0 & 0xffffffu), pack_xy(xy0), 0 };
    o[1] = (GeVertex){ 0, 0xff000000u | (rgb1 & 0xffffffu), pack_xy(xy1), 0 };
}
/* LINE_F2/G2 and the polyline forms: the whole line list is inside the packet, ending at the 0x5xxx5xxx terminator.  Returns the words used. */
static uint32_t prim_line(const uint32_t *w, uint32_t n, uint32_t cmd)
{
    const int gouraud = (cmd >> 4) & 1, semi = (cmd >> 1) & 1, poly = (cmd >> 3) & 1;
    const uint32_t first = gouraud ? 4 : 3;
    if (n < first) return n;
    uint32_t last_xy = gouraud ? w[3] : w[2], last_rgb = gouraud ? w[2] : w[0];
    line_segment(w[1], w[0], last_xy, last_rgb, semi);
    if (!poly) return first;
    uint32_t k = first;
    while (k < n && (w[k] & 0xf000f000u) != 0x50005000u) {
        uint32_t rgb = w[0];
        if (gouraud) { rgb = w[k++]; if (k >= n) break; }
        const uint32_t xy = w[k++];
        line_segment(last_xy, last_rgb, xy, rgb, semi);
        last_xy = xy; last_rgb = rgb;
    }
    return k < n ? k + 1 : n;
}

void gpu_clear_rect(int x, int y, int rw, int rh, uint32_t rgb)     /* FILL (02) / libgpu ClearImage */
{
    rw = (rw + 0xf) & ~0xf;
    S.fill++;
    if (gpu_ge_touches_area(x, y, rw, rh)) { gpu_ge_fill(x, y, rw, rh, rgb); E.drew_since_present = 1; }
    if (!gpu_ge_inside_area(x, y, rw, rh))                                                   /* outside the frame buffer: it is texture memory */
        vram_fill(x, y, rw, rh, (uint16_t)(((rgb & 0xff) >> 3) | (((rgb >> 8) & 0xff) >> 3 << 5) | (((rgb >> 16) & 0xff) >> 3 << 10)));
}
void gpu_copy_rect(int sx, int sy, int dx, int dy, int rw, int rh)  /* VRAM copy (80) / libgpu MoveImage */
{
    if (!rw) rw = 1024;
    if (!rh) rh = 1024;
    if (gpu_ge_touches_area(sx, sy, rw, rh) || gpu_ge_touches_area(dx, dy, rw, rh))
        de_log("[gpu] VRAM copy %d,%d -> %d,%d %dx%d touches the frame buffer: not reproduced yet", sx, sy, dx, dy, rw, rh);
    S.vram_copy++;
    vram_copy(sx, sy, dx, dy, rw, rh);
}

/* words one command occupies; 0 = variable (upload) */
static uint32_t command_words(uint32_t cmd)
{
    if (cmd >= 0x20 && cmd < 0x40) { const uint32_t n = (cmd & 8) ? 4 : 3, tex = (cmd >> 2) & 1, g = (cmd >> 4) & 1; return 1 + n * (1 + tex) + (g ? n - 1 : 0); }
    if (cmd >= 0x60 && cmd < 0x80) return 2 + ((cmd >> 2) & 1) + (((cmd >> 3) & 3) == 0);
    switch (cmd & 0xe0) { case 0x80: return 4; case 0xa0: return 0; default: break; }
    return cmd == 0x02 ? 3 : 1;
}

static uint32_t g_packet_faults;                                  /* bumped whenever gpu_run_packet drops or truncates a packet: lets the walker report the node that carried it */

/* One packet of n words (an ordering-table node body, a DR_ENV/DR_MODE/DR_AREA/DR_OFFSET packet, or a command array): every command in it is executed in place. */
void gpu_run_packet(const uint32_t *w, uint32_t n)
{
    S.packets++;
    uint32_t i = 0;
    while (i < n) {
        const uint32_t cmd = w[i] >> 24, left = n - i;
        if (cmd >= 0x40 && cmd < 0x60) { i += prim_line(w + i, left, cmd); continue; }
        if ((cmd & 0xe0) == 0xa0) {                                                            /* A0: image upload, data follows the three header words */
            if (left < 3) { de_log("[gpu] truncated upload header (%u words)", (unsigned)left); g_packet_faults++; return; }
            int uw = w[i + 2] & 0xffff, uh = w[i + 2] >> 16; if (!uw) uw = 1024; if (!uh) uh = 1024;
            const uint32_t data = ((uint32_t)uw * (uint32_t)uh + 1) / 2;
            if (cmd != 0xa0 || left < 3 + data) { de_log("[gpu] malformed upload packet (cmd %02x, %u of %u words)", (unsigned)cmd, (unsigned)left, (unsigned)(3 + data)); g_packet_faults++; return; }
            S.vram_up++;
            if (vram_load_block(w[i + 1] & 0x3ff, (w[i + 1] >> 16) & 0x3ff, uw, uh, (const uint16_t *)(w + i + 3))) de_log("[gpu] packet upload %d,%d %dx%d failed", (int)(w[i + 1] & 0x3ff), (int)((w[i + 1] >> 16) & 0x3ff), uw, uh);
            i += 3 + data; continue;
        }
        const uint32_t len = command_words(cmd);
        if (len > left) { de_log("[gpu] command %02x needs %u words, packet has %u: dropped", (unsigned)cmd, (unsigned)len, (unsigned)left); g_packet_faults++; return; }
        if (cmd >= 0x20 && cmd < 0x40) prim_polygon(w + i, cmd);
        else if (cmd >= 0x60 && cmd < 0x80) prim_rect(w + i, cmd);
        else switch (cmd) {
            case 0x00: case 0x01: case 0x1f: break;
            case 0x02: gpu_clear_rect(w[i + 1] & 0x3f0, (w[i + 1] >> 16) & 0x3ff, w[i + 2] & 0x3ff, (w[i + 2] >> 16) & 0x3ff, w[i] & 0xffffff); break;
            case 0x80: gpu_copy_rect(w[i + 1] & 0x3ff, (w[i + 1] >> 16) & 0x3ff, w[i + 2] & 0x3ff, (w[i + 2] >> 16) & 0x3ff, w[i + 3] & 0x3ff, (w[i + 3] >> 16) & 0x3ff); break;
            case 0xe1: S.env++; set_texpage(w[i]); break;
            case 0xe2: S.env++; E.win_mask_x = w[i] & 31; E.win_mask_y = (w[i] >> 5) & 31; E.win_off_x = (w[i] >> 10) & 31; E.win_off_y = (w[i] >> 15) & 31; break;
            case 0xe3: S.env++; E.area_x0 = w[i] & 0x3ff; E.area_y0 = (w[i] >> 10) & 0x3ff; gpu_ge_set_area(E.area_x0, E.area_y0, E.area_x1, E.area_y1); break;
            case 0xe4: S.env++; E.area_x1 = w[i] & 0x3ff; E.area_y1 = (w[i] >> 10) & 0x3ff; gpu_ge_set_area(E.area_x0, E.area_y0, E.area_x1, E.area_y1); break;
            case 0xe5: S.env++; E.off_x = sx11(w[i]); E.off_y = (int32_t)(w[i] << 10) >> 21; gpu_ge_set_offset(E.off_x, E.off_y); break;
            case 0xe6: S.env++; if ((w[i] & 3) && !E.mask_logged) { de_log("[gpu] mask bit mode %u is not implemented", (unsigned)(w[i] & 3)); E.mask_logged = 1; } break;
            default:
                if (!E.unknown_logged) { de_log("[gpu] unhandled command %02x (word %08x): ignored (logged once)", (unsigned)cmd, (unsigned)w[i]); E.unknown_logged = 1; }
        }
        i += len;
    }
}

/* ---- ordering tables ---- */
static const uint32_t *packet_at(uint32_t addr24, uint32_t base, uint32_t hi, uint32_t words)
{
    const uint32_t host = hi | (addr24 & ~3u);
    if (host < base || host + 4 + words * 4 > base + GUEST_RAM_SIZE) return 0;
    return (const uint32_t *)(uintptr_t)host;
}
static uint32_t g_node_reports;
extern volatile uint32_t g_hook_trace_all;
static void walk_ordering_table(uint32_t head);
void gpu_draw_ordering_table(uint32_t head)                       /* timed as GE build (GE submit nested inside is charged to itself) */
{
    const int perf_prev = perf_enter(PB_GE_BUILD);
    walk_ordering_table(head);
    perf_leave(perf_prev);
}
static void walk_ordering_table(uint32_t head)                       /* libgpu DrawOTag / PutDrawEnv: walk the linked list, executing each packet */
{
    const uint32_t base = (uint32_t)(uintptr_t)loader_map()->ram, hi = base & 0xff000000u;
    uint32_t addr = head & 0x00ffffffu, nodes = 0, prev_addr = 0xffffffu, prev_tag = 0;
    for (; nodes < (1u << 20); nodes++) {
        const uint32_t *hdr = packet_at(addr, base, hi, 0);
        if (!hdr) { de_log("[gpu] ordering-table link %08x outside guest RAM", (unsigned)addr); return; }
        uint32_t tag = *hdr, n = tag >> 24;
        while (!n && (tag & 0x00ffffffu) != 0x00ffffffu) {              /* runs of empty table slots */
            const uint32_t next = tag & 0x00fffffcu;
            if ((hi | next) - base > GUEST_RAM_SIZE - 4u) break;        /* reported by packet_at above */
            prev_addr = addr; prev_tag = tag; addr = next; nodes++;
            hdr = (const uint32_t *)(uintptr_t)(hi | next); tag = *hdr; n = tag >> 24;
        }
        if (n) {
            if (!packet_at(addr, base, hi, n)) { de_log("[gpu] packet at %08x (%u words) runs outside guest RAM", (unsigned)addr, (unsigned)n); return; }
            const uint32_t faults_before = g_packet_faults;
            gpu_run_packet(hdr + 1, n);
            if (g_packet_faults != faults_before && g_node_reports < 24) {                 /* where did the chain reach a node nobody built this frame? */
                char where[160];
                g_node_reports++;
                g_hook_trace_all = 1;                                                       /* from here every native hook entry/exit is logged: the process dies shortly after */
                trace_describe_addr(hi | (addr & ~3u), where, sizeof where);
                de_log("[gpu] BAD NODE #%u: node %08x (host %08x: %s) reached from node %08x (its tag %08x), head %08x, step %u; tag=%08x words: %08x %08x %08x %08x",
                       (unsigned)g_node_reports, (unsigned)addr, (unsigned)(hi | (addr & ~3u)), where, (unsigned)prev_addr, (unsigned)prev_tag, (unsigned)(head & 0xffffffu), (unsigned)nodes,
                       (unsigned)tag, (unsigned)hdr[1], (unsigned)(n > 1 ? hdr[2] : 0), (unsigned)(n > 2 ? hdr[3] : 0), (unsigned)(n > 3 ? hdr[4] : 0));
            }
        }
        prev_addr = addr; prev_tag = tag;
        if ((tag & 0x00ffffffu) == 0x00ffffffu) return;
        addr = tag & 0x00ffffffu;
    }
    de_log("[gpu] ordering table did not terminate after %u nodes (last node %08x): corrupt link or a cycle", (unsigned)nodes, (unsigned)addr);
}
void gpu_clear_ordering_table(uint32_t last, uint32_t n)         /* ClearOTag: reverse-linked table, `last` = address of the last entry */
{
    if (!n) n = 0x10000;
    const uint32_t base = (uint32_t)(uintptr_t)loader_map()->ram, hi = base & 0xff000000u;
    for (uint32_t i = 0, a = last & 0x00ffffffu; i < n; i++, a -= 4) {
        uint32_t *p = (uint32_t *)(uintptr_t)packet_at(a, base, hi, 0);
        if (!p) { de_log("[gpu] ClearOTag table %08x outside guest RAM", (unsigned)a); return; }
        *p = (i == n - 1) ? 0x00ffffffu : ((a - 4) & 0x00ffffffu);
    }
}

void gpu_init(void)
{
    const int r2 = images_init(), r3 = gpu_ge_init();
    if (r2 || r3) { de_log("[gpu] init failed: images_init=%d gpu_ge_init=%d (out of memory)", r2, r3); return; }
    gpu_reset();
    de_log("[gpu] ready: native image store, ordering-table walker, GE emitter");
}

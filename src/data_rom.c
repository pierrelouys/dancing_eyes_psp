/* data_rom.c - bank switching of the data ROM window (see data_rom.h).
 * Register value -> ROM entry (1 MiB unit of the 16 MiB ROM): ((v & 0xc0) >> 4) + (v & 3).  The game's own first writes (0,1,2,3,0x40..0x43)
 * give entries 0..7, the later 0x80..0xc3 give 8..15.  Entry e lives in the chip pair e/4 at byte offset (e%4) MiB of the interleaved
 * pair, i.e. 512 KiB of each chip file ("l" = even bytes, "u" = odd bytes).
 *
 * @shim hw:rombank:*
 * @host 0x8001961c native LZ unpacker: reads its source straight from the ROM zip, so the 8 MiB data-ROM window is not resident
 */
#include "perf.h"
#include "data_rom.h"
#include "gme.h"
#include "rom.h"
#include "de_log.h"
#include "trace.h"
#include <pspkernel.h>

static const char *const k_even[4] = { "dc1rom0l.ic5", "dc1rom1l.ic3", "dc1rom2l.ic4", "dc1rom3l.ic1" };
static const char *const k_odd [4] = { "dc1rom0u.ic6", "dc1rom1u.ic8", "dc1rom2u.ic7", "dc1rom3u.ic9" };
#define CHUNK 0x8000u                                         /* bytes read per chip file per step: 64 KiB interleaved */
#define PAGE  (2u * CHUNK)

static uint8_t *g_window;
static int      g_entry[DATA_ROM_SLOTS] = { -1, -1, -1, -1, -1, -1, -1, -1 };
static uint8_t  g_even[CHUNK] __attribute__((aligned(16))), g_odd[CHUNK] __attribute__((aligned(16)));
static uint8_t  g_cache[PAGE] __attribute__((aligned(16)));    /* the 64 KiB page the decompressor is reading */
static int      g_cache_id = -1;                               /* (entry << 4) | page-in-entry of g_cache */

void data_rom_init(uint8_t *window) { g_window = window; }

/* even[i] / odd[i] -> out[2i], out[2i+1] */
static void interleave(uint32_t *out, const uint8_t *even, const uint8_t *odd, unsigned bytes)
{
    const uint32_t *e = (const uint32_t *)even, *o = (const uint32_t *)odd;
    for (unsigned i = 0; i < bytes / 4; i++) {
        const uint32_t a = e[i], b = o[i];
        out[2 * i]     = (a & 0xffu) | (b & 0xffu) << 8 | (a & 0xff00u) << 8 | (b & 0xff00u) << 16;
        out[2 * i + 1] = (a >> 16 & 0xffu) | (b >> 16 & 0xffu) << 8 | (a >> 24) << 16 | (b >> 24) << 24;
    }
}

/* 64 KiB page `page` (0..15) of ROM entry `entry` -> dst (4-byte aligned) */
static int load_page(int entry, unsigned page, uint8_t *dst)
{
    const unsigned pair = (unsigned)entry >> 2;
    const size_t at = (size_t)(entry & 3) * (DATA_ROM_SLOT_SIZE / 2) + (size_t)page * CHUNK;
    if (rom_read_range(k_even[pair], at, CHUNK, g_even) || rom_read_range(k_odd[pair], at, CHUNK, g_odd)) {
        de_log("[data_rom] entry %d page %u: %s", entry, page, rom_error()); return -1; }
    interleave((uint32_t *)dst, g_even, g_odd, CHUNK);
    return 0;
}

int data_rom_select(unsigned slot, uint32_t reg_value)
{
    if (slot >= DATA_ROM_SLOTS || !g_window) return -1;
    const int entry = (int)(((reg_value & 0xc0u) >> 4) + (reg_value & 3u));
    if (g_entry[slot] == entry) return 0;
    g_entry[slot] = entry;
    de_log("[rom] data ROM slot %u -> entry %d (register value %02x)", slot, entry, (unsigned)reg_value);
    /* Directories the game reads with plain loads: guest 0x1f000000 (slot 0 page 0, model/SC loaders) and 0x1f150000 (slot 1 page 5, motion loader). */
    if (slot > 1) return 0;                                   /* other slots are streamed on demand */
    const unsigned page = slot == 0 ? 0u : 5u;
    gme_wait();                                               /* queued model jobs read guest memory */
    const int perf_prev = perf_enter(PB_ROM);
    const int rc = load_page(entry, page, g_window + (slot == 0 ? 0u : 0x150000u));
    perf_leave(perf_prev);
    return rc;
}

/* ---- the game's LZ unpacker (guest 0x8001961c) ------------------------------------------------------------------------------------- */
static uint32_t g_src_off;                                    /* next byte of the data-ROM window when the source is the window */

static uint8_t window_byte(void)
{
    const uint32_t off = g_src_off++, slot = off >> 20;
    if (slot >= DATA_ROM_SLOTS || g_entry[slot] < 0) trace_fatal("data ROM read from a bank slot the game never selected", 0, 0, 0);
    const int entry = g_entry[slot];
    const unsigned page = (off & (DATA_ROM_SLOT_SIZE - 1u)) >> 16;
    const int id = entry << 4 | (int)page;
    if (id != g_cache_id) {
        const int perf_prev = perf_enter(PB_ROM);
        if (load_page(entry, page, g_cache)) trace_fatal("data ROM page could not be read from the ROM zip", 0, 0, 0);
        g_cache_id = id;
        perf_leave(perf_prev);
    }
    return g_cache[off & (PAGE - 1u)];
}

static inline void put_byte(uint8_t *d, uint8_t v) { d[0] = v; if (!((uintptr_t)d & 1u)) d[1] = 0; }   /* the original stores halfwords on even bytes: the next byte is cleared */

/* Token stream: control byte (0 = end, 1 = skip), then 1 bit per token, LSB first, consumed while the control value stays >= 2:
 * bit 1 = literal byte; bit 0 = 16-bit match big-endian: distance = (w & 0x7ff or 2048), length = ((w >> 11) & 31 or 32), copied byte by byte. */
uint8_t *guest_lz_decompress(const uint8_t *src, uint8_t *dst)
{
    const uint32_t w0 = (uint32_t)(uintptr_t)g_window;
    const int streamed = (uint32_t)(uintptr_t)src - w0 < DATA_ROM_SLOTS * DATA_ROM_SLOT_SIZE;
    if (streamed) g_src_off = (uint32_t)(uintptr_t)src - w0;
#define NEXT() (streamed ? window_byte() : *src++)
    gme_wait();                                               /* queued model jobs read guest memory */
    for (;;) {
        int ctrl = NEXT();
        if (ctrl == 0) return dst;
        while (ctrl >= 2) {
            if (ctrl & 1) { put_byte(dst, NEXT()); dst++; }
            else {
                const unsigned hi = NEXT(), lo = NEXT(), w = hi << 8 | lo;
                unsigned dist = w & 0x7ffu, len = (w >> 11) & 0x1fu;
                if (!dist) dist = 2048;
                if (!len) len = 32;
                const uint8_t *from = dst - dist;
                while (len--) { put_byte(dst, *from++); dst++; }
            }
            ctrl >>= 1;
        }
    }
#undef NEXT
}

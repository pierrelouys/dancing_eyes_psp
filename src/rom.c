#include "memory_meter.h"
#include "rom.h"
#include "rom_codec.h"
#include "de_log.h"
#include <stdio.h>
#include <stdlib.h>
#if defined(__has_include)
# if __has_include(<miniz.h>)
#  include <miniz.h>
# else
#  include <miniz/miniz.h>
# endif
#else
# include <miniz.h>
#endif
static mz_zip_archive g_zip;
static FILE *g_fp;            /* second handle on the zip: direct reads of members stored without compression */
static int  g_open;
static char g_err[192];
const char *rom_error(void) { return g_err; }
int rom_open(const char *path)
{
    rom_close();
    mz_zip_zero_struct(&g_zip);
    if (!mz_zip_reader_init_file(&g_zip, path, 0)) {
        snprintf(g_err, sizeof g_err, "cannot open %s: %s", path, mz_zip_get_error_string(mz_zip_get_last_error(&g_zip)));
        return -1;
    }
    g_fp = fopen(path, "rb");
    g_open = 1;
    de_log("[rom] opened %s: %u members, direct handle %s", path, (unsigned)mz_zip_reader_get_num_files(&g_zip), g_fp ? "ok" : "FAILED (stored members will be inflated)");
    return 0;
}
static void range_streams_free(void);
void rom_close(void) { range_streams_free(); if (g_fp) { fclose(g_fp); g_fp = NULL; } if (g_open) { mz_zip_reader_end(&g_zip); g_open = 0; } }
uint8_t *rom_read(const char *name, size_t *len)
{
    if (!g_open) { snprintf(g_err, sizeof g_err, "ROM zip not open"); return NULL; }
    void *p = mz_zip_reader_extract_file_to_heap(&g_zip, name, len, 0);   /* verifies the member's CRC-32 */
    if (!p) snprintf(g_err, sizeof g_err, "%s: %s", name, mz_zip_get_error_string(mz_zip_get_last_error(&g_zip)));
    return (uint8_t *)p;
}
uint8_t *rom_read_pair(const char *even, const char *odd, size_t *len)
{
    size_t a = 0, b = 0; uint8_t *ea = rom_read(even, &a), *ob = NULL, *r = NULL;
    if (!ea) return NULL;
    ob = rom_read(odd, &b);
    if (ob && a == b) r = rc_interleave(ea, ob, a);
    else if (ob) snprintf(g_err, sizeof g_err, "%s / %s: size mismatch", even, odd);
    mz_free(ea); if (ob) mz_free(ob);
    if (r) *len = a * 2;
    return r;
}

/* Open inflate streams, kept between calls: the data ROM bank loads read each chip file front to back in 64 KiB steps, so a stream that is
 * still positioned at or before the requested offset just continues (re-inflating from the member start on every call made each step slower
 * than the last).  A request before the stream's position restarts that stream.  Four streams, replaced round-robin. */
typedef struct { mz_zip_reader_extract_iter_state *it; int idx; size_t pos; } RangeStream;
static RangeStream g_streams[4];
static unsigned g_stream_next;
static void range_stream_drop(RangeStream *rs) { if (rs->it) mz_zip_reader_extract_iter_free(rs->it); rs->it = NULL; rs->idx = -1; rs->pos = 0; }
static void range_streams_free(void) { for (unsigned i = 0; i < 4; i++) range_stream_drop(&g_streams[i]); }
static RangeStream *range_stream_for(const char *name, int idx, size_t off)
{
    (void)name;
    for (unsigned i = 0; i < 4; i++) if (g_streams[i].it && g_streams[i].idx == idx) {
        if (g_streams[i].pos <= off) return &g_streams[i];
        range_stream_drop(&g_streams[i]);
        break;
    }
    RangeStream *rs = NULL;
    for (unsigned i = 0; i < 4; i++) if (!g_streams[i].it) { rs = &g_streams[i]; break; }
    if (!rs) { rs = &g_streams[g_stream_next++ & 3u]; range_stream_drop(rs); }
    rs->it = mz_zip_reader_extract_iter_new(&g_zip, (mz_uint)idx, 0);
    if (!rs->it) return NULL;
    rs->idx = idx; rs->pos = 0;
    return rs;
}

/* Bytes [off, off+len) of a member, without loading the member.  A member stored uncompressed is read with one seek; a deflated one
 * is inflated from its start up to the range (CRC of the member is not checked for a partial read). */
static int rom_read_range_locked(const char *name, size_t off, size_t len, uint8_t *dst);
int rom_read_range(const char *name, size_t off, size_t len, uint8_t *dst)
{
    memory_meter_probe_lock();
    const int rc = rom_read_range_locked(name, off, len, dst);
    memory_meter_probe_unlock();
    return rc;
}
static int rom_read_range_locked(const char *name, size_t off, size_t len, uint8_t *dst)
{
    if (!g_open) { snprintf(g_err, sizeof g_err, "ROM zip not open"); return -1; }
    const int idx = mz_zip_reader_locate_file(&g_zip, name, NULL, 0);
    mz_zip_archive_file_stat st;
    if (idx < 0 || !mz_zip_reader_file_stat(&g_zip, (mz_uint)idx, &st)) { snprintf(g_err, sizeof g_err, "%s: not in the zip", name); return -1; }
    if (off > st.m_uncomp_size || len > st.m_uncomp_size - off) { snprintf(g_err, sizeof g_err, "%s: range %zu+%zu beyond %llu", name, off, len, (unsigned long long)st.m_uncomp_size); return -1; }
    de_trace(LC_ROM, "read_range %s off=%08x len=%08x method=%u (0 = stored: direct read, else inflate from the start)", (uint32_t)(uintptr_t)name, (uint32_t)off, (uint32_t)len, (uint32_t)st.m_method, 0, 0);
    if (st.m_method == 0 && g_fp) {
        uint8_t h[30];
        if (fseek(g_fp, (long)st.m_local_header_ofs, SEEK_SET) || fread(h, 1, sizeof h, g_fp) != sizeof h) { snprintf(g_err, sizeof g_err, "%s: local header unreadable", name); return -1; }
        const long data = (long)st.m_local_header_ofs + 30 + (h[26] | h[27] << 8) + (h[28] | h[29] << 8);
        if (fseek(g_fp, data + (long)off, SEEK_SET) || fread(dst, 1, len, g_fp) != len) { snprintf(g_err, sizeof g_err, "%s: short read", name); return -1; }
        return 0;
    }
    RangeStream *rs = range_stream_for(name, idx, off);
    if (!rs) { snprintf(g_err, sizeof g_err, "%s: cannot start inflate", name); return -1; }
    size_t skip = off - rs->pos, got = 0; int ok = 1;
    while (skip && ok) { const size_t n = skip < len ? skip : len, r = mz_zip_reader_extract_iter_read(rs->it, dst, n); if (!r) ok = 0; skip -= r; rs->pos += r; }   /* dst is scratch while skipping */
    while (ok && got < len) { const size_t r = mz_zip_reader_extract_iter_read(rs->it, dst + got, len - got); if (!r) ok = 0; got += r; rs->pos += r; }
    if (!ok) { range_stream_drop(rs); snprintf(g_err, sizeof g_err, "%s: inflate ended early", name); return -1; }
    return 0;
}

/* Interleave two chip files into dst in ONE pass over each (no whole-member buffers): out[2i] = even[off/2+i], out[2i+1] = odd[off/2+i].
 * off and len are byte positions in the interleaved image (both even).  Used for the program ROM so the load needs only 2 x 64 KiB of heap. */
static mz_zip_reader_extract_iter_state *open_at(const char *name, size_t pos, uint8_t *scratch, size_t scratch_len)
{
    const int idx = mz_zip_reader_locate_file(&g_zip, name, NULL, 0);
    mz_zip_reader_extract_iter_state *it = idx < 0 ? NULL : mz_zip_reader_extract_iter_new(&g_zip, (mz_uint)idx, 0);
    while (it && pos) { const size_t n = pos < scratch_len ? pos : scratch_len, r = mz_zip_reader_extract_iter_read(it, scratch, n); if (!r) { mz_zip_reader_extract_iter_free(it); return NULL; } pos -= r; }
    return it;
}
static int rom_read_pair_range_locked(const char *even, const char *odd, size_t off, size_t len, uint8_t *dst);
int rom_read_pair_range(const char *even, const char *odd, size_t off, size_t len, uint8_t *dst)
{
    memory_meter_probe_lock();
    const int rc = rom_read_pair_range_locked(even, odd, off, len, dst);
    memory_meter_probe_unlock();
    return rc;
}
static int rom_read_pair_range_locked(const char *even, const char *odd, size_t off, size_t len, uint8_t *dst)
{
    enum { CH = 0x10000 };
    if (!g_open) { snprintf(g_err, sizeof g_err, "ROM zip not open"); return -1; }
    uint8_t *e = malloc(CH), *o = malloc(CH);
    int rc = -1;
    if (e && o) {
        mz_zip_reader_extract_iter_state *ie = open_at(even, off / 2, e, CH), *io = open_at(odd, off / 2, o, CH);
        if (ie && io) {
            rc = 0;
            for (size_t done = 0; done < len / 2 && !rc; ) {
                const size_t n = len / 2 - done < CH ? len / 2 - done : CH;
                size_t a = 0, b = 0;
                while (a < n) { const size_t r = mz_zip_reader_extract_iter_read(ie, e + a, n - a); if (!r) break; a += r; }
                while (b < n) { const size_t r = mz_zip_reader_extract_iter_read(io, o + b, n - b); if (!r) break; b += r; }
                if (a < n || b < n) { snprintf(g_err, sizeof g_err, "%s / %s: ended early", even, odd); rc = -1; break; }
                for (size_t i = 0; i < n; i++) { dst[(done + i) * 2] = e[i]; dst[(done + i) * 2 + 1] = o[i]; }
                done += n;
            }
        } else snprintf(g_err, sizeof g_err, "%s / %s: cannot read", even, odd);
        if (ie) mz_zip_reader_extract_iter_free(ie);
        if (io) mz_zip_reader_extract_iter_free(io);
    } else snprintf(g_err, sizeof g_err, "out of memory");
    free(e); free(o);
    return rc;
}

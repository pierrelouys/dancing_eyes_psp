/* rom.c - see rom.h.  miniz reads the zip directories and does the one-time unpacking; run-time reads are plain file reads. */
#include "memory_meter.h"
#include "rom.h"
#include "rom_codec.h"
#include "de_log.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#if defined(__has_include)
# if __has_include(<miniz.h>)
#  include <miniz.h>
# else
#  include <miniz/miniz.h>
# endif
#else
# include <miniz.h>
#endif

#define CACHE_DIR  "romcache"
#define PATH_LEN   256
#define HANDLES    4

/* the Japan set (MAME danceyes 0.289 = danceyesj 0.139u1) */
typedef struct { const char *name; uint32_t size, crc; } Chip;
static const Chip k_chips[] = {
    { "dc1rom0l.ic5", 0x200000, 0x8b5b4b13u }, { "dc1rom0u.ic6", 0x200000, 0x93ca9bd0u },
    { "dc1rom1l.ic3", 0x200000, 0x380e0282u }, { "dc1rom1u.ic8", 0x200000, 0x47d966a7u },
    { "dc1rom2l.ic4", 0x200000, 0x8f130220u }, { "dc1rom2u.ic7", 0x200000, 0x24514dc6u },
    { "dc1rom3l.ic1", 0x200000, 0xa76bcd4cu }, { "dc1rom3u.ic9", 0x200000, 0x1405d123u },
    { "dc1sprog.6d",  0x040000, 0x96cd7788u }, { "dc1wave.8k",   0x400000, 0x8ba0f6a7u },
    { "dc1vera.2f",   0x100000, 0x25a2f06fu }, { "dc1vera.2j",   0x100000, 0x28e4cb3du },
    { "dc1vera.2k",   0x100000, 0xbdd9484eu }, { "dc1vera.2l",   0x100000, 0xb164ad67u },
};
#define CHIPS ((int)(sizeof k_chips / sizeof k_chips[0]))

typedef struct {
    char path[PATH_LEN];      /* the file that holds the chip's bytes: a zip (stored member) or a cache file */
    char zip[PATH_LEN];       /* where it was found */
    uint32_t base, crc, index, header;
    uint8_t found, exact, method;
} Where;
static Where    g_at[CHIPS];
static struct { FILE *fp; char path[PATH_LEN]; uint32_t used; } g_h[HANDLES];
static uint32_t g_tick;
static int      g_open;
static char     g_err[512];
static RomNotice g_notice;

const char *rom_error(void) { return g_err; }
void rom_set_notice(RomNotice notice) { g_notice = notice; }

void rom_close(void)
{
    for (int i = 0; i < HANDLES; i++) if (g_h[i].fp) { fclose(g_h[i].fp); g_h[i].fp = NULL; }
    memset(g_at, 0, sizeof g_at);
    g_open = 0;
}

static const char *base_name(const char *path) { const char *s = strrchr(path, '/'); return s ? s + 1 : path; }

/* note every needed chip this zip holds; a CRC match beats a name match */
static void index_zip(const char *path)
{
    mz_zip_archive zip;
    mz_zip_zero_struct(&zip);
    if (!mz_zip_reader_init_file(&zip, path, 0)) { de_log("[rom] %s: not a readable zip, skipped", path); return; }
    const mz_uint n = mz_zip_reader_get_num_files(&zip);
    unsigned used = 0;
    for (mz_uint i = 0; i < n; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory) continue;
        for (int c = 0; c < CHIPS; c++) {
            const int exact = st.m_crc32 == k_chips[c].crc;
            if (st.m_uncomp_size != k_chips[c].size || (!exact && strcasecmp(base_name(st.m_filename), k_chips[c].name))) continue;
            if (g_at[c].found && (g_at[c].exact || !exact)) continue;
            Where *w = &g_at[c];
            snprintf(w->zip, sizeof w->zip, "%s", path);
            w->found = 1; w->exact = (uint8_t)exact; w->crc = st.m_crc32; w->index = i;
            w->method = (uint8_t)st.m_method; w->header = (uint32_t)st.m_local_header_ofs;
            used++;
        }
    }
    mz_zip_reader_end(&zip);
    de_log("[rom] %s: %u members, %u chips taken", path, (unsigned)n, used);
}

static size_t write_chunk(void *file, mz_uint64 ofs, const void *buf, size_t n) { (void)ofs; return fwrite(buf, 1, n, (FILE *)file); }

/* compressed member -> romcache/<crc>.bin, written under a temporary name so that an interrupted run cannot leave a short file behind */
static int unpack(int c)
{
    Where *w = &g_at[c];
    char tmp[PATH_LEN];
    snprintf(w->path, sizeof w->path, CACHE_DIR "/%08x.bin", (unsigned)w->crc);
    w->base = 0;
    struct stat st;
    if (!stat(w->path, &st) && (uint32_t)st.st_size == k_chips[c].size) return 0;
    char line[96];
    snprintf(line, sizeof line, "Unpacking %s (first start only)", k_chips[c].name);
    if (g_notice) g_notice(line);
    de_log("[rom] %s from %s -> %s", k_chips[c].name, w->zip, w->path);
    mkdir(CACHE_DIR, 0777);
    snprintf(tmp, sizeof tmp, CACHE_DIR "/%08x.tmp", (unsigned)w->crc);
    mz_zip_archive zip;
    mz_zip_zero_struct(&zip);
    if (!mz_zip_reader_init_file(&zip, w->zip, 0)) { snprintf(g_err, sizeof g_err, "cannot reopen %s", w->zip); return -1; }
    FILE *fp = fopen(tmp, "wb");
    int ok = fp && mz_zip_reader_extract_to_callback(&zip, w->index, write_chunk, fp, 0);   /* verifies the CRC-32 */
    if (fp && fclose(fp)) ok = 0;
    if (!ok) snprintf(g_err, sizeof g_err, "cannot unpack %s from %s (%s; %u MB free needed)", k_chips[c].name, w->zip,
                      mz_zip_get_error_string(mz_zip_get_last_error(&zip)), 24u);
    mz_zip_reader_end(&zip);
    if (ok) { remove(w->path); if (rename(tmp, w->path)) { snprintf(g_err, sizeof g_err, "cannot rename %s", tmp); ok = 0; } }
    if (!ok) remove(tmp);
    return ok ? 0 : -1;
}

/* stored member: the data starts after its local header */
static int locate_stored(int c)
{
    Where *w = &g_at[c];
    uint8_t h[30];
    FILE *fp = fopen(w->zip, "rb");
    const int ok = fp && !fseek(fp, (long)w->header, SEEK_SET) && fread(h, 1, sizeof h, fp) == sizeof h;
    if (fp) fclose(fp);
    if (!ok) { snprintf(g_err, sizeof g_err, "%s: header of %s unreadable", w->zip, k_chips[c].name); return -1; }
    snprintf(w->path, sizeof w->path, "%s", w->zip);
    w->base = w->header + 30u + (h[26] | h[27] << 8) + (h[28] | h[29] << 8);
    return 0;
}

int rom_open(const char *path)
{
    rom_close();
    DIR *d = opendir(path);
    if (d) {
        for (struct dirent *e; (e = readdir(d)) != NULL; ) {
            const size_t len = strlen(e->d_name);
            if (len < 4 || strcasecmp(e->d_name + len - 4, ".zip")) continue;
            char full[PATH_LEN];
            if (!strcmp(path, ".")) snprintf(full, sizeof full, "%s", e->d_name);
            else snprintf(full, sizeof full, "%s/%s", path, e->d_name);
            index_zip(full);
        }
        closedir(d);
    } else index_zip(path);

    size_t at = (size_t)snprintf(g_err, sizeof g_err, "ROM chips missing:");
    int missing = 0;
    for (int c = 0; c < CHIPS; c++) if (!g_at[c].found) {
        missing++;
        if (at < sizeof g_err) at += (size_t)snprintf(g_err + at, sizeof g_err - at, " %s", k_chips[c].name);
    }
    if (missing) return -1;
    for (int c = 0; c < CHIPS; c++) {
        if (!g_at[c].exact) de_log("[rom] %s: CRC %08x, the Japan set has %08x - untested data", k_chips[c].name, (unsigned)g_at[c].crc, (unsigned)k_chips[c].crc);
        if (g_at[c].method ? unpack(c) : locate_stored(c)) return -1;
    }
    g_open = 1;
    de_log("[rom] all %d chips ready", CHIPS);
    return 0;
}

static int chip_of(const char *name)
{
    for (int c = 0; c < CHIPS; c++) if (!strcmp(k_chips[c].name, name)) return c;
    return -1;
}

static FILE *handle_for(const char *path)          /* a few files stay open; the least recently used makes room */
{
    int slot = 0;
    for (int i = 0; i < HANDLES; i++) {
        if (g_h[i].fp && !strcmp(g_h[i].path, path)) { g_h[i].used = ++g_tick; return g_h[i].fp; }
        if (!g_h[i].fp) slot = i;
        else if (g_h[slot].fp && g_h[i].used < g_h[slot].used) slot = i;
    }
    if (g_h[slot].fp) fclose(g_h[slot].fp);
    g_h[slot].fp = fopen(path, "rb");
    if (g_h[slot].fp) { snprintf(g_h[slot].path, sizeof g_h[slot].path, "%s", path); g_h[slot].used = ++g_tick; }
    return g_h[slot].fp;
}

int rom_read_range(const char *name, size_t off, size_t len, uint8_t *dst)
{
    const int c = chip_of(name);
    if (!g_open || c < 0) { snprintf(g_err, sizeof g_err, "%s: not available", name); return -1; }
    if (off > k_chips[c].size || len > k_chips[c].size - off) { snprintf(g_err, sizeof g_err, "%s: range %zu+%zu out of bounds", name, off, len); return -1; }
    memory_meter_probe_lock();                        /* also serialises the handles: game and sound threads both read */
    FILE *fp = handle_for(g_at[c].path);
    const int ok = fp && !fseek(fp, (long)(g_at[c].base + off), SEEK_SET) && fread(dst, 1, len, fp) == len;
    if (!ok) snprintf(g_err, sizeof g_err, "%s: read failed (%s)", name, g_at[c].path);
    memory_meter_probe_unlock();
    return ok ? 0 : -1;
}

uint8_t *rom_read(const char *name, size_t *len)
{
    const int c = chip_of(name);
    if (!g_open || c < 0) { snprintf(g_err, sizeof g_err, "%s: not available", name); return NULL; }
    uint8_t *p = (uint8_t *)malloc(k_chips[c].size);
    if (!p) { snprintf(g_err, sizeof g_err, "%s: out of memory", name); return NULL; }
    if (rom_read_range(name, 0, k_chips[c].size, p)) { free(p); return NULL; }
    if ((uint32_t)mz_crc32(MZ_CRC32_INIT, p, k_chips[c].size) != g_at[c].crc) { snprintf(g_err, sizeof g_err, "%s: CRC mismatch", name); free(p); return NULL; }
    *len = k_chips[c].size;
    return p;
}

uint8_t *rom_read_pair(const char *even, const char *odd, size_t *len)
{
    size_t a = 0, b = 0;
    uint8_t *e = rom_read(even, &a), *o = e ? rom_read(odd, &b) : NULL, *r = NULL;
    if (o && a == b) r = rc_interleave(e, o, a);
    free(e); free(o);
    if (r) *len = a * 2;
    return r;
}

/* out[2i] = even[off/2+i], out[2i+1] = odd[off/2+i]; off and len are byte positions in the interleaved image (both even) */
int rom_read_pair_range(const char *even, const char *odd, size_t off, size_t len, uint8_t *dst)
{
    enum { CH = 0x10000 };
    uint8_t *e = (uint8_t *)malloc(CH), *o = (uint8_t *)malloc(CH);
    int rc = e && o ? 0 : -1;
    if (rc) snprintf(g_err, sizeof g_err, "out of memory");
    for (size_t done = 0; !rc && done < len / 2; ) {
        const size_t n = len / 2 - done < CH ? len / 2 - done : CH;
        if (rom_read_range(even, off / 2 + done, n, e) || rom_read_range(odd, off / 2 + done, n, o)) { rc = -1; break; }
        for (size_t i = 0; i < n; i++) { dst[(done + i) * 2] = e[i]; dst[(done + i) * 2 + 1] = o[i]; }
        done += n;
    }
    free(e); free(o);
    return rc;
}

/* hiscore.c - keeps the RANKING table in hiscore.dat next to the game.
 * The arcade board does not: the game rebuilds its default table at every boot (guest 0x80060d7c, called once from 0x8005c308) and the
 * EEPROM block (0x802b56b0, 232 bytes) ends below it.  So the table itself is saved: guest 0x802b57a0, six 8-byte rows of
 * { u32 score, u8 round-1, u8 initials[3] }.  No game code is patched: once the defaults appear the file is copied over them, and
 * from then on a change is written after it has stayed still for a second (initials are entered letter by letter). */
#include "hiscore.h"
#include "loader.h"
#include "de_log.h"
#include <pspiofilemgr.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define TABLE_GUEST   0x802b57a0u
#define ROWS          6
#define TABLE_BYTES   (ROWS * 8)
#define SETTLE_FRAMES 60
#define MAGIC         0x31534844u   /* "DHS1" */

typedef struct { uint32_t magic, sum; uint8_t table[TABLE_BYTES]; } HiFile;

static char    g_path[280], g_tmp[280];
static uint8_t g_saved[TABLE_BYTES], g_seen[TABLE_BYTES];
static int     g_ready, g_still;

static uint32_t checksum(const uint8_t *p)
{
    uint32_t s = 2166136261u;                       /* FNV-1a */
    for (int i = 0; i < TABLE_BYTES; i++) s = (s ^ p[i]) * 16777619u;
    return s;
}

static int defaults_present(const uint8_t *t)
{
    static const uint32_t score[ROWS] = { 100000, 80000, 60000, 40000, 20000, 10000 };
    for (int i = 0; i < ROWS; i++) {
        uint32_t s; memcpy(&s, t + i * 8, 4);
        if (s != score[i] || t[i * 8 + 4] != ROWS - 1 - i) return 0;
    }
    return 1;
}

static int read_file(const char *path, uint8_t *out)
{
    HiFile f;
    const SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0) return 0;
    const int n = sceIoRead(fd, &f, sizeof f);
    sceIoClose(fd);
    if (n != (int)sizeof f || f.magic != MAGIC || f.sum != checksum(f.table)) { de_log("[hiscore] %s is damaged, ignored", path); return 0; }
    memcpy(out, f.table, TABLE_BYTES);
    return 1;
}

/* written to a temporary file first, so a power-off cannot leave only half a table */
static void write_file(const uint8_t *table)
{
    HiFile f = { MAGIC, checksum(table), { 0 } };
    memcpy(f.table, table, TABLE_BYTES);
    const SceUID fd = sceIoOpen(g_tmp, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) { de_log("[hiscore] cannot create %s: 0x%08x", g_tmp, (unsigned)fd); return; }
    const int n = sceIoWrite(fd, &f, sizeof f);
    sceIoClose(fd);
    if (n != (int)sizeof f) { de_log("[hiscore] write failed: %d", n); return; }
    sceIoRemove(g_path);
    const int rc = sceIoRename(g_tmp, g_path);
    if (rc < 0) de_log("[hiscore] rename failed: 0x%08x", (unsigned)rc);
}

static const uint8_t *table_ptr(void) { return (const uint8_t *)(uintptr_t)loader_guest_to_host(TABLE_GUEST); }

static void save_if_changed(const uint8_t *t)
{
    uint8_t now[TABLE_BYTES];
    memcpy(now, t, TABLE_BYTES);
    if (!memcmp(now, g_saved, TABLE_BYTES)) return;
    write_file(now);
    memcpy(g_saved, now, TABLE_BYTES);              /* also after a failure: no retry every frame */
}

void hiscore_vblank(void)
{
    uint8_t *t = (uint8_t *)table_ptr();
    if (!g_ready) {
        if (!defaults_present(t)) return;
        /* full paths: the exit callback thread has its own working directory */
        char dir[256];
        if (!getcwd(dir, sizeof dir)) strcpy(dir, ".");
        const char *sep = dir[0] && dir[strlen(dir) - 1] == '/' ? "" : "/";
        snprintf(g_path, sizeof g_path, "%s%shiscore.dat", dir, sep);
        snprintf(g_tmp, sizeof g_tmp, "%s%shiscore.tmp", dir, sep);
        if (read_file(g_path, t) || read_file(g_tmp, t)) de_log("[hiscore] table loaded");
        memcpy(g_saved, t, TABLE_BYTES);
        memcpy(g_seen, t, TABLE_BYTES);
        g_ready = 1;
        return;
    }
    if (memcmp(t, g_seen, TABLE_BYTES)) { memcpy(g_seen, t, TABLE_BYTES); g_still = 0; return; }
    if (g_still < SETTLE_FRAMES && ++g_still == SETTLE_FRAMES) save_if_changed(t);
}

void hiscore_flush(void)
{
    if (g_ready) save_if_changed(table_ptr());
}

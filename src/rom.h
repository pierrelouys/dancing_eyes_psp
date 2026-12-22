/* rom.h - read-only access to the original ROM chips (MAME dumps inside zip files).
 * Zip names do not matter: every *.zip in the game folder is indexed and each chip the game needs is found by its CRC-32 (or, failing
 * that, by its file name).  Merged, split and non-merged sets all work.  A chip stored uncompressed is read in place; a compressed
 * one is unpacked once to romcache/<crc>.bin, so that every later read at run time is one seek and read.
 * The folder is relative to the working directory: the PSPSDK start-up code sets that to the folder of the EBOOT/PRX. */
#ifndef ROM_H
#define ROM_H
#include <stddef.h>
#include <stdint.h>
typedef void (*RomNotice)(const char *text);             /* progress lines while chips are unpacked */
void         rom_set_notice(RomNotice notice);
int          rom_open(const char *path);                 /* a folder of zips, or one zip; 0 = every chip found and ready */
void         rom_close(void);
const char  *rom_error(void);                            /* text of the last failure */
uint8_t     *rom_read(const char *name, size_t *len);    /* whole chip, CRC-checked, malloc'd (NULL on error) */
uint8_t     *rom_read_pair(const char *even, const char *odd, size_t *len);   /* interleaved image, malloc'd */
int          rom_read_range(const char *name, size_t off, size_t len, uint8_t *dst);   /* part of a chip into dst; 0 = ok */
int          rom_read_pair_range(const char *even, const char *odd, size_t off, size_t len, uint8_t *dst);   /* interleaved bytes [off,off+len) of a chip pair, 128 KiB of heap */
void de_enter_game_dir(void);    /* main.c: set the calling thread's working directory to the game folder */
#endif

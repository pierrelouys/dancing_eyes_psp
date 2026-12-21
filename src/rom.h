/* rom.h - read-only access to the original ROM set (danceyes.zip, MAME layout).
 * The zip is opened by a path relative to the working directory. The PSPSDK start-up code sets that to the folder
 * of the EBOOT/PRX (libcglue __init_cwd(argv[0])), so no device name or install path is ever hard-coded. */
#ifndef ROM_H
#define ROM_H
#include <stddef.h>
#include <stdint.h>
#define ROM_ZIP_NAME "danceyes.zip"
int          rom_open(const char *path);                 /* 0 = ok */
void         rom_close(void);
const char  *rom_error(void);                            /* text of the last failure */
uint8_t     *rom_read(const char *name, size_t *len);    /* whole member, CRC-checked, malloc'd (NULL on error) */
uint8_t     *rom_read_pair(const char *even, const char *odd, size_t *len);   /* interleaved image, malloc'd */
int          rom_read_range(const char *name, size_t off, size_t len, uint8_t *dst);   /* part of a member into dst; 0 = ok (fast when the member is stored uncompressed) */
int          rom_read_pair_range(const char *even, const char *odd, size_t off, size_t len, uint8_t *dst);   /* interleaved bytes [off,off+len) of a chip pair, one pass, 128 KiB of heap */
#endif

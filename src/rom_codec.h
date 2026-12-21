/* rom_codec.h - pure-C decoders for the Dancing Eyes ROM formats. No platform or zip dependencies, so the
 * same code is exercised on the host by tools/host/romtest (byte-compared against the Python tools). */
#ifndef ROM_CODEC_H
#define ROM_CODEC_H
#include <stddef.h>
#include <stdint.h>
uint32_t rc_u32(const uint8_t *p);                 /* little-endian reads, alignment-safe */
uint16_t rc_u16(const uint8_t *p);
/* Merge two ROM chip dumps (even bytes, odd bytes) into one image of 2*n bytes (malloc'd, NULL on OOM). */
uint8_t *rc_interleave(const uint8_t *even, const uint8_t *odd, size_t n);
/* Game resource decompressor (game code 0x8001961c, see tools/lz.py). 0 = ok; *out is malloc'd. */
int rc_lz_unpack(const uint8_t *src, size_t n, uint8_t **out, size_t *outlen);
/* PlayStation TIM image. Pointers refer into the caller's buffer. */
typedef struct {
    int mode;                       /* 0 = 4bpp, 1 = 8bpp, 2 = 16bpp, 3 = 24bpp */
    int x, y;                       /* VRAM position (halfwords) */
    int w, h;                       /* picture size in pixels */
    const uint8_t *raw; size_t rawlen;
    const uint8_t *clut; int clut_n;   /* clut_n little-endian u16 entries (all rows, row-major) */
} RcTim;
int rc_tim_parse(const uint8_t *b, size_t len, size_t off, RcTim *t);   /* 0 = ok */
#endif

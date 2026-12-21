#include "rom_codec.h"
#include <stdlib.h>
#include <string.h>
uint32_t rc_u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
uint16_t rc_u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
uint8_t *rc_interleave(const uint8_t *even, const uint8_t *odd, size_t n)
{
    uint8_t *o = (uint8_t *)malloc(n * 2);
    if (!o) return NULL;
    for (size_t i = 0; i < n; i++) { o[2 * i] = even[i]; o[2 * i + 1] = odd[i]; }
    return o;
}
static int put(uint8_t **o, size_t *len, size_t *cap, uint8_t b)
{
    if (*len == *cap) {
        uint8_t *g = (uint8_t *)realloc(*o, *cap * 2);
        if (!g) return -1;
        *o = g; *cap *= 2;
    }
    (*o)[(*len)++] = b;
    return 0;
}
/* Stream: control byte (0 = end), consumed LSB first while ctrl >= 2 (bit 7 is the stop sentinel, so 7 flags per byte).
 * flag 1 = literal byte; flag 0 = 16-bit big-endian token: offset = tok & 0x7ff (0 -> 2048), length = (tok >> 11) & 0x1f (0 -> 32). */
int rc_lz_unpack(const uint8_t *src, size_t n, uint8_t **out, size_t *outlen)
{
    size_t cap = 1u << 18, len = 0, pos = 0;
    uint8_t *o = (uint8_t *)malloc(cap);
    if (!o) return -1;
    while (pos < n) {
        unsigned c = src[pos++];
        if (c == 0) break;
        while (c >= 2) {
            if (c & 1) {
                if (pos >= n || put(&o, &len, &cap, src[pos++])) goto bad;
            } else {
                if (pos + 1 >= n) goto bad;
                unsigned t = (unsigned)src[pos] << 8 | src[pos + 1]; pos += 2;
                unsigned off = t & 0x7ff, ln = (t >> 11) & 0x1f;
                if (!off) off = 2048;
                if (!ln) ln = 32;
                if (off > len) goto bad;
                for (unsigned k = 0; k < ln; k++) if (put(&o, &len, &cap, o[len - off])) goto bad;
            }
            c >>= 1;
        }
    }
    *out = o; *outlen = len;
    return 0;
bad:
    free(o);
    return -2;
}
int rc_tim_parse(const uint8_t *b, size_t len, size_t off, RcTim *t)
{
    memset(t, 0, sizeof *t);
    if (off + 8 > len || rc_u32(b + off) != 0x10) return -1;
    uint32_t fl = rc_u32(b + off + 4);
    size_t p = off + 8;
    t->mode = (int)(fl & 3);
    if (fl & 8) {
        if (p + 12 > len) return -2;
        uint32_t bn = rc_u32(b + p); int w = rc_u16(b + p + 8), h = rc_u16(b + p + 10);
        if (p + 12 + (size_t)w * h * 2 > len || bn < 12) return -3;
        t->clut = b + p + 12; t->clut_n = w * h;
        p += bn;
    }
    if (p + 12 > len) return -4;
    uint32_t bn = rc_u32(b + p); int w = rc_u16(b + p + 8);
    t->x = rc_u16(b + p + 4); t->y = rc_u16(b + p + 6); t->h = rc_u16(b + p + 10);
    if (bn < 12 || p + bn > len) return -5;
    t->raw = b + p + 12; t->rawlen = bn - 12;
    t->w = t->mode == 0 ? w * 4 : t->mode == 1 ? w * 2 : t->mode == 2 ? w : w * 2 / 3;
    return 0;
}

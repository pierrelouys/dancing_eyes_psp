/* reloc_apply.c - applies image_relocs[] to the program image: the whole "load-time relocation" of the native-execution
 * design. One pass over the table; every site is checked to be what the table says before it is touched. */
#include "reloc_apply.h"
#include <string.h>

static inline uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline void     wr32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

int reloc_apply(uint8_t *image, size_t len, const RelocBases *b, uint32_t *bad_off)
{
    if ((b->ram | b->win | b->dev | b->rom | b->flash) & 0xffffu || (b->ram >> 28) != (b->win >> 28)) return -1;
    const uint32_t region = b->ram >> 28;
    for (uint32_t i = 0; i < image_reloc_count; i++) {
        const uint32_t e = image_relocs[i], off = RK_OFFSET(e), kind = RK_KIND(e);
        if (bad_off) *bad_off = off;
        if (off + 4 > len || (off & 3)) return -2;
        uint32_t w = rd32(image + off), host;
        switch (kind) {
        case RK_LUI_RAM: case RK_LUI_ALIAS: case RK_LUI_SCRATCH: {
            if ((w >> 26) != 0x0f) return -3;                               /* lui rt, imm */
            const uint32_t v = (w & 0xffffu) << 16;
            host = kind == RK_LUI_RAM   ? b->ram + (v & 0x1fffffffu)
                 : kind == RK_LUI_ALIAS ? b->win + (v - GUEST_ROMWIN_BASE)
                 :                        PSP_SCRATCHPAD + (v & 0x3ffu);
            if (kind != RK_LUI_SCRATCH && (host & 0xffffu)) return -3;      /* hi16 only works for 64 KiB multiples */
            w = (w & 0xffff0000u) | (host >> 16);
            break; }
        case RK_LUI_DEV: {
            if ((w >> 26) != 0x0f) return -3;
            const uint32_t imm = w & 0xffffu;
            if (imm == GUEST_SCRATCH_LUI)                          host = PSP_SCRATCHPAD;
            else if (imm - GUEST_DEV_LUI_FIRST < GUEST_DEV_WINDOWS) host = b->dev + (imm - GUEST_DEV_LUI_FIRST) * 0x10000u;
            else if (imm == GUEST_WATCHDOG_LUI)                    host = b->dev + GUEST_DEV_WINDOWS * 0x10000u;
            else if (imm - GUEST_FLASH_LUI < GUEST_FLASH_WINDOWS)  host = b->flash + (imm - GUEST_FLASH_LUI) * 0x10000u;
            else if (imm - GUEST_DATAROM_LUI < GUEST_DATAROM_WINDOWS) host = b->rom + (imm - GUEST_DATAROM_LUI) * 0x10000u;
            else return -3;
            w = (w & 0xffff0000u) | (host >> 16);
            break; }
        case RK_BIOS_STUB: {
            if (w != 0x01400008u) return -3;                                 /* jr t2 */
            if ((b->bios_tramp & 3u) || (b->bios_tramp >> 28) != region) return -4;
            w = 0x08000000u | ((b->bios_tramp >> 2) & 0x03ffffffu);          /* j bios_trampoline; the delay slot (addiu t1,zero,N) stays */
            break; }
        case RK_JUMP_RAM: case RK_JUMP_ALIAS: {
            if ((w >> 26) != 2 && (w >> 26) != 3) return -3;                /* j / jal */
            const uint32_t t = (w & 0x03ffffffu) << 2;
            host = kind == RK_JUMP_RAM ? b->ram + (t & 0x1fffffffu) : b->win + ((t & 0x0fffffffu) - (GUEST_ROMWIN_BASE & 0x0fffffffu));
            if ((host >> 28) != region || (host & 3)) return -4;
            w = (w & 0xfc000000u) | ((host >> 2) & 0x03ffffffu);
            break; }
        case RK_WORD_RAM:   w = b->ram + (w & 0x1fffffffu); break;
        case RK_WORD_ALIAS: w = b->win + (w - GUEST_ROMWIN_BASE); break;
        case RK_WORD_SCRATCH: w = PSP_SCRATCHPAD + (w & 0x3fffu); break;
        default: return -3;
        }
        wr32(image + off, w);
    }
    if (bad_off) *bad_off = 0;
    return 0;
}

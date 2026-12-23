/* reloc_apply.h - load-time relocation of the original game image (pure C, no platform deps; checked on the host by
 * tools/host/reloc_test.sh against tools/mkreloc.py).  The image is ROM 0x20000.. = guest 0x80008000..; the table
 * image_relocs[] (generated, addresses + kinds only) says which words move.  Rules: see tools/mkreloc.py / docs/LOADER.md. */
#ifndef RELOC_APPLY_H
#define RELOC_APPLY_H
#include <stddef.h>
#include <stdint.h>

#define GUEST_IMAGE_BASE   0x80008000u     /* guest address of image offset 0 */
#define GUEST_ROMWIN_BASE  0x1fc20000u     /* the same image as seen through the program-ROM window */
#define GUEST_RAM_SIZE     0x00400000u     /* System 11 main RAM, guest 0x80000000..0x803fffff */
#define PSP_SCRATCHPAD     0x00010000u     /* host address of the 16 KiB scratchpad (replaces the guest 1 KiB at 0x1f800000) */

/* Device windows (unit hw:base): a `lui` of a System 11 device window base moves to a host window.  Each window is 64 KiB so
 * only the lui changes.  The device models (src/devices.c) read and write these windows; native loads/stores reach them directly. */
#define GUEST_SCRATCH_LUI     0x1f80u    /* 0x1f800000: scratchpad (+0x1000 memctrl, +0x2000 post port live in the PSP's larger scratchpad) */
#define GUEST_DEV_LUI_FIRST   0x1fa0u    /* 0x1fa00000 sysio + shared sound RAM, 0x1fa10000 control/rombank, 0x1fa20000 key chip, 0x1fa30000 EEPROM */
#define GUEST_DEV_WINDOWS     4u
#define GUEST_DATAROM_LUI     0x1f00u    /* 0x1f000000..0x1f7fffff data-ROM window: 8 banks of 1 MiB. The game adds table offsets (up to 8 MiB) to a lui 0x1f00 base, so ALL 128 pages exist */
#define GUEST_DATAROM_WINDOWS 0x80u
#define GUEST_WATCHDOG_LUI    0x1fb0u    /* 0x1fb00000: board watchdog kick (write-only); a fifth 64 KiB window behind the four above */
#define GUEST_FLASH_LUI       0x1fe0u    /* 0x1fe00000..0x1fffffff: flash ROM = dc1vera.2k/.2f interleaved, 2 MiB (font/UI TIM bank in the first 0x70000 bytes; model/motion tables and data up to 0x1ff0xxxx). Host window sits right after the data-ROM window */
/* Inside the resident data-ROM block only the pages at 0 and 0x150000 are ever loaded (data_rom.c).  The port keeps its own data in the
 * space between: nothing the guest reads or writes belongs there. */
#define DATAROM_HOLE_OFFSET   0x10000u
#define DATAROM_HOLE_BYTES    (0x150000u - DATAROM_HOLE_OFFSET)
#define GUEST_FLASH_WINDOWS   0x20u      /* 32 pages of 64 KiB = 2 MiB */
#define FLASH_BLOCK_SIZE      (GUEST_FLASH_WINDOWS * 0x10000u)
#define DEV_BLOCK_SIZE        ((GUEST_DEV_WINDOWS + 1u) * 0x10000u)
#define DATAROM_BLOCK_SIZE    (GUEST_DATAROM_WINDOWS * 0x10000u)   /* virtual size of the data-ROM window (8 MiB): only page 0 is backed by memory */
#define DATAROM_RESIDENT_SIZE 0x160000u    /* backed pages: slot 0 page 0 (guest 0x1f000000) and slot 1 page 5 (guest 0x1f150000), the two directories the game reads with plain loads; everything between is unused backing */

enum { RK_LUI_RAM, RK_LUI_ALIAS, RK_LUI_SCRATCH, RK_JUMP_RAM, RK_JUMP_ALIAS, RK_WORD_RAM, RK_WORD_ALIAS, RK_LUI_DEV,
       RK_BIOS_STUB,   /* `jr t2` at the end of a Sony BIOS call stub (t2 = table 0xa0/0xb0/0xc0, t1 = function) -> `j bios_trampoline` (guest_call.S) */
       RK_WORD_SCRATCH, /* data word holding a guest 0x1f80xxxx device address read through a pointer (I_STAT/I_MASK/timers): -> PSP scratchpad + (w & 0x3fff) */
       RK_COUNT };
#define RK_KIND(e)    ((e) & 15u)
#define RK_OFFSET(e)  ((e) >> 4)

extern const uint32_t image_relocs[];       /* generated: src/image_relocs.c */
extern const uint32_t image_reloc_count;

typedef struct {
    uint32_t ram;       /* host address of guest 0x80000000; 64 KiB aligned */
    uint32_t win;       /* host address of the ROM-window mirror (= image offset 0 = ROM 0x20000); 64 KiB aligned */
    uint32_t dev;       /* host address of the 4 device windows (guest 0x1fa00000..0x1fa3ffff), DEV_BLOCK_SIZE, 64 KiB aligned */
    uint32_t rom;       /* host address of the data-ROM window pages (guest 0x1f000000..), DATAROM_BLOCK_SIZE, 64 KiB aligned */
    uint32_t bios_tramp; /* host address of bios_trampoline (guest_call.S): word aligned, same 256 MiB region as the image */
    uint32_t flash;     /* host address of the 2 MiB flash-ROM window (guest 0x1fe00000..) (required) */
} RelocBases;

/* Patch image[0..len) in place. Returns 0, or a negative code: -1 bad bases, -2 site outside the image,
 * -3 site is not the instruction/word kind it should be, -4 jump target leaves the 256 MiB region of the code.
 * *bad_off (optional) receives the failing image offset. */
int reloc_apply(uint8_t *image, size_t len, const RelocBases *b, uint32_t *bad_off);

/* Host address of a guest KSEG0/KSEG1/KUSEG RAM address (the rule LUI_RAM / JUMP_RAM / WORD_RAM apply). */
static inline uint32_t reloc_ram_addr(const RelocBases *b, uint32_t guest) { return b->ram + (guest & 0x1fffffffu); }
#endif

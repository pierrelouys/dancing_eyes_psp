/* loader.c - load-time half of the native-execution design (docs/LOADER.md).
 *
 * The game image is the program ROM from 0x20000 (guest 0x80008000).  Its first 0x8000 bytes are the Sony crt0, linked for
 * the ROM window and run in place; the crt0 clears RAM from 0x80010000 and copies ROM 0x28000.. to 0x80010000, then calls
 * the game.  We do exactly that on the PSP: the image is mirrored into a "ROM window" buffer, relocated ONCE there
 * (so the copy the crt0 makes is already relocated), and the crt0 itself runs natively from the mirror.
 *
 * @service loader
 * @shim reloc
 * @shim reloc:data
 * @shim bios:stub        every BIOS call stub tail (`jr t2`) -> `j bios_trampoline` (RK_BIOS_STUB)
 * @shim hw:base:*          device window bases: lui 0x1f80/0x1fa0-3/0x1f00.. -> host windows (RK_LUI_DEV in reloc_apply.c)
 */
#include "loader.h"
#include "rom.h"
#include "hwtrap.h"
#include "kernel_traps.h"
#include "gpu.h"
#include "data_rom.h"
#include "devices.h"
#include "de_log.h"
#include "trace.h"
#include "bios_calls.h"
#include <pspkernel.h>
#include <psputils.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IMAGE_ROM_OFFSET  0x20000u                         /* program image start inside JP program ROM (dc1vera.2l/2j) */
#define BOOT_ENTRY_OFF    0x38u                            /* entry word of the image header (ROM 0x20038) */
#define PROGRAM_ROM_SIZE  0x200000u                         /* dc1vera.2l + dc1vera.2j interleaved */
#define WIN_SIZE          0x310000u                        /* crt0 copy reads 0x8000 + 0x300000 bytes from the window */
#define HOST_STACK_BYTES  0x20000u                         /* C frames above guest RAM on the game thread's stack */
#define GUEST_GP          0xa0012ff0u                      /* set by the Sony kernel before it jumps to the game */

extern unsigned guest_call(unsigned entry, unsigned guest_gp, unsigned guest_sp);
extern void     bios_trampoline(void);          /* guest_call.S: target of every patched BIOS stub */

static GuestMap g_map;
static SceUID   g_block = -1;
static char     g_err[160];

const char     *loader_error(void) { return g_err; }
const GuestMap *loader_map(void)   { return &g_map; }

uint32_t loader_guest_to_host(uint32_t guest)
{
    const uint32_t p = guest & 0x1fffffffu;
    if (p >= GUEST_RAM_SIZE) return 0;
    return (uint32_t)(uintptr_t)g_map.ram + p;
}

static int fail(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static int fail(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); vsnprintf(g_err, sizeof g_err, fmt, ap); va_end(ap);
    de_log("[loader] %s", g_err);
    return -1;
}

static uint32_t ms_now(void) { return sceKernelGetSystemTimeLow() / 1000u; }

int loader_load(void)
{
    const uint32_t t_begin = ms_now();
    bios_names_init();
    if (g_block >= 0) return 0;
    de_log("[loader] user memory: %u KiB free, largest block %u KiB", (unsigned)sceKernelTotalFreeMemSize() / 1024, (unsigned)sceKernelMaxFreeMemSize() / 1024);
    const size_t image_len = PROGRAM_ROM_SIZE - IMAGE_ROM_OFFSET;       /* the program is read straight into the window: no whole-ROM buffer */

    /* Guest RAM lives INSIDE the calling thread's stack: the PSP hangs on a syscall made with sp outside the thread stack, and the game
     * keeps its stacks in its own RAM.  Host frames stay at the top of the stack, guest RAM sits below them.  One 16 MiB window (checked):
     * libgpu ordering-table links keep only the low 24 bits of a pointer. */
    SceKernelThreadInfo ti; memset(&ti, 0, sizeof ti); ti.size = sizeof ti;
    if (sceKernelReferThreadStatus(sceKernelGetThreadId(), &ti) < 0) return fail("cannot read the game thread's stack bounds");
    volatile char here = 0;
    const uint32_t ram = (uint32_t)((uintptr_t)&here - HOST_STACK_BYTES - GUEST_RAM_SIZE) & ~0xffffu;
    if (ram < (uint32_t)(uintptr_t)ti.stack + 0x1000u) return fail("game thread stack too small for guest RAM (stack %08x size %x)", (unsigned)(uintptr_t)ti.stack, (unsigned)ti.stackSize);
    if ((ram & 0xff000000u) != ((ram + GUEST_RAM_SIZE - 1) & 0xff000000u)) return fail("guest RAM %08x straddles a 16 MiB window", (unsigned)ram);
    const uint32_t total = WIN_SIZE + DEV_BLOCK_SIZE + FLASH_BLOCK_SIZE + DATAROM_RESIDENT_SIZE + 0x10000u;   /* the data ROM is streamed: only the directory pages the game reads directly (0x1f000000 and 0x1f150000) are resident */
    g_block = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "guest", PSP_SMEM_Low, total, NULL);
    if (g_block < 0) { return fail("cannot allocate %u bytes for guest memory (0x%08x)", total, g_block); }
    uint8_t *base = (uint8_t *)(((uintptr_t)sceKernelGetBlockHeadAddr(g_block) + 0xffffu) & ~(uintptr_t)0xffffu);
    g_map.ram = (uint8_t *)(uintptr_t)ram;
    g_map.win = base;
    g_map.win_size = WIN_SIZE;
    g_map.dev = g_map.win + WIN_SIZE;                      /* guest 0x1fa00000..0x1fa3ffff: sysio+shared RAM, control, key chip, EEPROM */
    g_map.flash = g_map.dev + DEV_BLOCK_SIZE;              /* guest 0x1fe00000..0x1fffffff flash ROM */
    g_map.datarom = g_map.flash + FLASH_BLOCK_SIZE;        /* guest 0x1f000000: resident page 0 only; the rest of the 8 MiB window is virtual (see data_rom.c) */
    memset(g_map.ram, 0, GUEST_RAM_SIZE);
    memset(g_map.win, 0, WIN_SIZE);
    memset(g_map.dev, 0, DEV_BLOCK_SIZE);
    memset(g_map.flash, 0, FLASH_BLOCK_SIZE + DATAROM_RESIDENT_SIZE);
    de_log("[loader] blocks: guest RAM %08x (+%x), window block %08x (win %08x +%x, dev +%x, datarom +%x)", (unsigned)(uintptr_t)g_map.ram, GUEST_RAM_SIZE, (unsigned)(uintptr_t)sceKernelGetBlockHeadAddr(g_block), (unsigned)(uintptr_t)g_map.win, (unsigned)WIN_SIZE, (unsigned)DEV_BLOCK_SIZE, (unsigned)DATAROM_RESIDENT_SIZE);
    /* The device window is used uncached from here on, by the game and by us: the Media Engine reads and writes the sound mailbox
     * in the same RAM, and the two CPUs' caches are not coherent. */
    sceKernelDcacheWritebackInvalidateRange(g_map.dev, DEV_BLOCK_SIZE);
    g_map.dev = (void *)((uintptr_t)g_map.dev | 0x40000000u);
    trace_region_add("image-window", (uint32_t)(uintptr_t)g_map.win, WIN_SIZE, GUEST_IMAGE_BASE, TRACE_REGION_CODE);
    trace_region_add("guest-ram", (uint32_t)(uintptr_t)g_map.ram, GUEST_RAM_SIZE, 0x80000000u, TRACE_REGION_CODE);
    trace_region_add("dev-1fa0", (uint32_t)(uintptr_t)g_map.dev, GUEST_DEV_WINDOWS * 0x10000u, 0x1fa00000u, 0);
    trace_region_add("dev-1fb0", (uint32_t)(uintptr_t)g_map.dev + GUEST_DEV_WINDOWS * 0x10000u, 0x10000u, 0x1fb00000u, 0);
    trace_region_add("data-rom", (uint32_t)(uintptr_t)g_map.datarom, DATAROM_RESIDENT_SIZE, 0x1f000000u, 0);
    trace_region_add("flash-rom", (uint32_t)(uintptr_t)g_map.flash, FLASH_BLOCK_SIZE, 0x1fe00000u, 0);
    trace_region_add("scratchpad", PSP_SCRATCHPAD, 0x4000u, 0x1f800000u, 0);
    memset((void *)(uintptr_t)PSP_SCRATCHPAD, 0, 0x4000u);      /* I_STAT/I_MASK/timer words read through relocated pointers start at 0: no interrupt pending */
    de_log("[loader] code addresses: guest_call=%08x bios_trampoline=%08x", (unsigned)(uintptr_t)guest_call, (unsigned)(uintptr_t)bios_trampoline);
    const uint32_t t_rom = ms_now();
    if (rom_read_pair_range("dc1vera.2l", "dc1vera.2j", IMAGE_ROM_OFFSET, image_len, g_map.win)) return fail("program ROM: %s", rom_error());   /* even/odd chips interleaved */
    de_log("[loader] program ROM read: %u bytes in %u ms", (unsigned)image_len, (unsigned)(ms_now() - t_rom));

    if (rom_read_pair_range("dc1vera.2k", "dc1vera.2f", 0, FLASH_BLOCK_SIZE, g_map.flash)) return fail("flash ROM (dc1vera): %s", rom_error());   /* 0x1fe00000..0x1fffffff: the whole 2 MiB flash ROM (font/UI TIMs, model and motion tables) */
    const RelocBases b = { (uint32_t)(uintptr_t)g_map.ram, (uint32_t)(uintptr_t)g_map.win, (uint32_t)(uintptr_t)g_map.dev, (uint32_t)(uintptr_t)g_map.datarom, (uint32_t)(uintptr_t)bios_trampoline, (uint32_t)(uintptr_t)g_map.flash };
    uint32_t bad = 0;
    const int rc = reloc_apply(g_map.win, image_len < WIN_SIZE ? image_len : WIN_SIZE, &b, &bad);
    if (rc) return fail("relocation failed (%d) at image offset 0x%x (guest %08x)", rc, (unsigned)bad, (unsigned)(GUEST_IMAGE_BASE + bad));
    de_log("[loader] relocation applied: %u entries, %u ms since start", (unsigned)image_reloc_count, (unsigned)(ms_now() - t_begin));

    if (kernel_traps_install(g_map.win, image_len < WIN_SIZE ? image_len : WIN_SIZE)) return fail("kernel-trap patches did not match the ROM image (see the [traps] line above)");
    hwtrap_set_windows(b.dev, b.rom, b.flash);
    const int hrc = hwtrap_install(g_map.win, image_len < WIN_SIZE ? image_len : WIN_SIZE, b.win, b.ram);
    if (hrc) return fail("hardware-access traps failed (%d)", hrc);

    { const uint32_t w0 = (uint32_t)(uintptr_t)g_map.datarom, w1 = w0 + DATAROM_BLOCK_SIZE, r0 = (uint32_t)(uintptr_t)g_map.ram;
      if (w0 < r0 + GUEST_RAM_SIZE && r0 < w1) return fail("virtual data-ROM window %08x..%08x overlaps guest RAM %08x by %u KiB: source pointers would be ambiguous", (unsigned)w0, (unsigned)w1, (unsigned)r0, (unsigned)(w1 - r0) / 1024u);
      de_log("[loader] data-ROM window ends %u KiB below guest RAM", (unsigned)(r0 - w1) / 1024u); }
    data_rom_init(g_map.datarom);
    devices_init(b.dev);
    gpu_init();                                                              /* native renderer: image store + GE */
    g_map.boot_entry = b.win + BOOT_ENTRY_OFF;
    g_map.guest_gp   = b.ram + (GUEST_GP & 0x1fffffffu);
    sceKernelDcacheWritebackInvalidateAll();                                /* patched code/data -> RAM, then drop stale I-cache */
    sceKernelIcacheInvalidateAll();
    de_log("[loader] guest RAM %08x, ROM window %08x, %u relocations, boot %08x; load took %u ms", (unsigned)b.ram, (unsigned)b.win, (unsigned)image_reloc_count, (unsigned)g_map.boot_entry, (unsigned)(ms_now() - t_begin));
    trace_dump_memory_state();
    return 0;
}

int loader_run_boot(void)
{
    if (g_block < 0) return fail("loader_run_boot before loader_load");
    de_log("[loader] entering the crt0 natively: entry %08x gp %08x (guest %08x); every BIOS call / device access / GP0 packet from here on is traced", (unsigned)g_map.boot_entry, (unsigned)g_map.guest_gp, (unsigned)trace_guest_pc(g_map.boot_entry));
    return (int)guest_call(g_map.boot_entry, g_map.guest_gp, 0);
}

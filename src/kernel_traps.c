/* kernel_traps.c - the privileged R3000 instructions of the game code that have no meaning on the PSP (docs/LOADER.md).
 * There are no interrupts or exceptions on the PSP side (vblank and the GPU are driven by the engine), so the critical-section
 * syscalls (a flag that holds off the vblank interrupt, see devices.c) and the COP0 status accesses become plain register moves.  Each patch is a single in-place word, checked against the
 * word the ROM must hold there.  All four sites are at image offset >= 0x8000, i.e. patched before the crt0 copies the image.
 *
 * @shim sys:0    EnterCriticalSection / ExitCriticalSection (syscall with a0 = 1 / 2)
 * @shim rcnt     GetRCnt / ResetRCnt (native, devices.c: root counters driven by PSP system time)
 * @shim cop0     mfc0/mtc0 of the status register (the game only sets the GTE-enable bit)
 * (the other syscall/break/COPX entries of the coverage list are string data after 0x8007e090, not code)
 */
#include "kernel_traps.h"
#include "de_log.h"
#include "loader.h"

#define NOP         0x00000000u
#define MOVE_V0_0   0x00001025u         /* or    v0, zero, zero   (status reads as 0) */
extern void critical_enter(void), critical_exit(void), vsync_wait_hook(void), getrcnt_hook(void), resetrcnt_hook(void), lz_decompress_hook(void), load_image_hook(void), store_image_hook(void), clear_image_hook(void), move_image_hook(void), draw_otag_hook(void), draw_env_send_hook(void), ops_gpu_cw_hook(void), ops_send_words_hook(void), ops_start_otag_hook(void), ops_clear_otag_hook(void), ops_get_info_hook(void), ops_get_status_hook(void), ops_reset_hook(void), ops_sync_hook(void), ops_addque_hook(void), ops_addque2_hook(void), ops_exeque_hook(void);          /* guest_call.S: set / clear g_irq_masked */
#define JAL_HOST(f) (0x0c000000u | ((((uint32_t)(uintptr_t)(f)) >> 2) & 0x03ffffffu))
#define J_HOST(f)   (0x08000000u | ((((uint32_t)(uintptr_t)(f)) >> 2) & 0x03ffffffu))
static struct { uint32_t guest, was, now; } patches[] = {
    { 0x80075014u, 0x40026000u, MOVE_V0_0 },    /* mfc0 v0,SR */
    { 0x80075020u, 0x40826000u, NOP },          /* mtc0 v0,SR */
    { 0x8007dbb0u, 0x24040001u, 0 },            /* EnterCriticalSection: li a0,1  ->  j critical_enter  (filled in at install) */
    { 0x8007dbb4u, 0x0000000cu, NOP },          /*                       syscall  ->  nop (delay slot) */
    { 0x8007cdf4u, 0x27bdffe0u, 0 },            /* libapi VSync wait loop (addiu sp,sp,-32)  ->  j vsync_wait_hook (native C, devices.c) */
    { 0x8007dbe0u, 0x24040002u, 0 },            /* ExitCriticalSection:  li a0,2  ->  j critical_exit */
    { 0x8007dbe4u, 0x0000000cu, NOP },          /*                       syscall  ->  nop (delay slot) */
    { 0x8007da8cu, 0x3083ffffu, 0 },            /* libapi GetRCnt (andi v1,a0,0xffff)  ->  j getrcnt_hook (native C, devices.c) */
    { 0x8007db28u, 0x3083ffffu, 0 },            /* libapi ResetRCnt (andi v1,a0,0xffff)  ->  j resetrcnt_hook */
    { 0x8001961cu, 0x27bdffc8u, 0 },            /* LZ unpacker (addiu sp,sp,-56)  ->  j lz_decompress_hook (native C, data_rom.c) */
    { 0x80019620u, 0xafb20020u, NOP },          /*                       sw s2,32(sp) (delay slot, sp not yet adjusted: it would overwrite the CALLER's saved ra at sp+32)  ->  nop */
    { 0x80077f18u, 0x27bdffe0u, 0 },            /* libgpu LoadImage (addiu sp,sp,-32)  ->  j load_image_hook (native C, gpu_libgpu.c) */
    { 0x80077f1cu, 0xafb00010u, NOP },          /*                       sw s0,16(sp) (delay slot, sp not yet adjusted: it would overwrite the caller's frame)  ->  nop */
    { 0x80077f74u, 0x27bdffe0u, 0 },            /* libgpu StoreImage -> j store_image_hook */
    { 0x80077f78u, 0xafb00010u, NOP },          /*   delay slot sw s0,16(sp) -> nop */
    { 0x80077e8cu, 0x27bdffd8u, 0 },            /* libgpu ClearImage -> j clear_image_hook */
    { 0x80077e90u, 0xafb3001cu, NOP },          /*   delay slot sw s3,28(sp) -> nop */
    { 0x80077fd0u, 0x27bdffc8u, 0 },            /* libgpu MoveImage -> j move_image_hook */
    { 0x80077fd4u, 0xafb20030u, NOP },          /*   delay slot sw s2,48(sp) -> nop */
    { 0x800781f4u, 0x27bdffe8u, 0 },            /* libgpu DrawOTag (after its verbosity load; entry lui is relocated) -> j draw_otag_hook (walks the table natively) */
    { 0x800781f8u, 0xafb00010u, NOP },          /*   delay slot sw s0,16(sp) -> nop */
    { 0x800782d8u, 0x0040f809u, 0 },            /* libgpu PutDrawEnv: jalr (DMA-send of the DR_ENV packet in a1) -> jal draw_env_send_hook (walks the packet natively, no DMA2 write) */
};

/* libgpu driver routines (ops table at guest 0x800b8730): every one that touched GP0/GP1/DMA is replaced at its ENTRY by `j native; nop`, so
 * both table calls and direct jals reach the native routine and no guest code reads or writes a GPU register.  `op` is the class of the
 * original first word (relocated lui, or addiu sp), checked before patching. */
enum { OP_LUI = 0x0f, OP_ADDIU = 0x09 };
static struct { uint32_t guest; uint32_t op; void (*hook)(void); const char *what; } const driver_entries[] = {
    { 0x80078fa8u, OP_LUI,   ops_get_status_hook, "GetGPUstat" },
    { 0x80078fc0u, OP_ADDIU, ops_clear_otag_hook, "ClearOTag core" },
    { 0x80079790u, OP_LUI,   ops_gpu_cw_hook,     "GP1 write" },
    { 0x800797c4u, OP_LUI,   ops_send_words_hook, "GP0 word array" },
    { 0x80079810u, OP_LUI,   ops_start_otag_hook, "start ordering table" },
    { 0x80079854u, OP_LUI,   ops_get_info_hook,   "GetGPUinfo" },
    { 0x80079884u, OP_ADDIU, ops_addque2_hook,    "queue (no data)" },
    { 0x800798a8u, OP_ADDIU, ops_addque_hook,     "queue" },
    { 0x80079b0cu, OP_ADDIU, ops_exeque_hook,     "queue executor" },
    { 0x80079dacu, OP_ADDIU, ops_reset_hook,      "reset" },
    { 0x80079f64u, OP_ADDIU, ops_sync_hook,       "DrawSync" },
    { 0x800794f0u, OP_ADDIU, store_image_hook,    "StoreImage body" },
    { 0x800792a0u, OP_ADDIU, load_image_hook,     "LoadImage body" },
};
static int driver_entries_install(uint8_t *image, size_t len)
{
    for (unsigned i = 0; i < sizeof driver_entries / sizeof driver_entries[0]; i++) {
        const uint32_t off = driver_entries[i].guest - 0x80008000u;
        if (off + 8 > len) return -3;
        uint32_t *w = (uint32_t *)(image + off);
        if ((w[0] >> 26) != driver_entries[i].op) { de_log("[traps] driver entry %08x (%s) holds %08x: unexpected opcode", driver_entries[i].guest, driver_entries[i].what, w[0]); return -4; }
        w[0] = J_HOST(driver_entries[i].hook); w[1] = NOP;
        de_log("[traps] libgpu %s %08x -> native", driver_entries[i].what, driver_entries[i].guest);
    }
    return 0;
}

int kernel_traps_install(uint8_t *image, size_t len)
{
    patches[2].now = J_HOST(critical_enter); patches[4].now = J_HOST(vsync_wait_hook); patches[5].now = J_HOST(critical_exit);
    patches[7].now = J_HOST(getrcnt_hook); patches[8].now = J_HOST(resetrcnt_hook); patches[9].now = J_HOST(lz_decompress_hook); patches[11].now = J_HOST(load_image_hook); patches[13].now = J_HOST(store_image_hook); patches[15].now = J_HOST(clear_image_hook); patches[17].now = J_HOST(move_image_hook); patches[19].now = J_HOST(draw_otag_hook); patches[21].now = JAL_HOST(draw_env_send_hook);
    for (unsigned i = 0; i < sizeof patches / sizeof patches[0]; i++) {
        const uint32_t off = patches[i].guest - 0x80008000u;
        if (off + 4 > len) return -1;
        uint32_t *w = (uint32_t *)(image + off);
        if (*w != patches[i].was) { de_log("[traps] site %08x holds %08x, expected %08x", patches[i].guest, *w, patches[i].was); return -2; }
        de_log("[traps] guest %08x: %08x -> %08x", (unsigned)patches[i].guest, (unsigned)*w, (unsigned)patches[i].now);
        *w = patches[i].now;
    }
    return driver_entries_install(image, len);
}

/* devices.c - host side of the System 11 board devices.
 *
 * postport    guest 0x1f802041, write-only diagnostic byte (the boot code counts its stages there).  Nothing on the board reacts
 *             to it, so the guest's own `sb` into the window IS the device; the last value is read back for the log.
 * memctrl     guest 0x1f801008/100c/1010/1060, bus-timing registers written once at boot and never read.  The arcade board has no
 *             timing to configure on the PSP, so the guest's `sw` into the window is the whole model; the image is readable here.
 * Both windows sit in the PSP scratchpad (16 KiB) behind the guest's 1 KiB scratchpad, reached through RK_LUI_DEV (lui 0x1f80).
 *
 * The loads/stores the lui scan found (catalog/sites.tsv, trapped by hwtrap.c) land in the models below:
 * sharedram   guest 0x1fa04000..0x1fa0ffff, RAM shared with the sound CPU (C76).  Plain memory in the device window: the guest's own accesses
 *             through its lui bases and the trapped ones see the same bytes.  The C76 and its internal BIOS are not emulated (sound is the
 *             SAS's job); the words the BIOS would have filled are given their idle value here: the input mailbox 0xbd02..0xbd0e = 0xffff
 *             (arcade inputs are active low: nothing pressed, switches off).
 * rombank     guest 0x1fa10020..0x1fa1002f, eight bank registers -> data_rom_select() (data_rom.c).
 * keycus      guest 0x1fa20000..0x1fa2001f, Namco key chip C431: two challenges at boot, then binary-to-decimal for the on-screen clocks.
 *
 * @shim hw:postport:*
 * @shim hw:memctrl:*
 * @shim hw:sharedram:*
 * @shim hw:keycus:*
 */
#include "perf.h"
#include "input.h"
#include "hiscore.h"
#include "devices.h"
#include "data_rom.h"
#include "de_log.h"
#include "hwtrap.h"
#include "reloc_apply.h"
#include "trace.h"
#include "loader.h"
#include <pspdisplay.h>
#include <pspkernel.h>

#define MEMCTRL_REG_COUNT 4
static const uint32_t memctrl_offsets[MEMCTRL_REG_COUNT] = { 0x1008, 0x100c, 0x1010, 0x1060 };
#define POST_PORT_OFFSET 0x2041

uint8_t device_post_code(void) { return *(volatile uint8_t *)(uintptr_t)(PSP_SCRATCHPAD + POST_PORT_OFFSET); }

uint32_t device_memctrl_reg(uint32_t offset) { return *(volatile uint32_t *)(uintptr_t)(PSP_SCRATCHPAD + offset); }

void devices_log_state(void)
{
    de_log("[devices] POST %02x  memctrl 1008=%08x 100c=%08x 1010=%08x 1060=%08x", device_post_code(),
           device_memctrl_reg(memctrl_offsets[0]), device_memctrl_reg(memctrl_offsets[1]),
           device_memctrl_reg(memctrl_offsets[2]), device_memctrl_reg(memctrl_offsets[3]));
}

/* ---- device window access (little endian, the width the guest used) ---- */
static uint32_t g_dev_host;
static uint32_t window_read(uint32_t off, int bytes)
{
    const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)(g_dev_host + off);
    return bytes == 1 ? *p : bytes == 2 ? *(const volatile uint16_t *)p : *(const volatile uint32_t *)p;
}
static void window_write(uint32_t off, int bytes, uint32_t v)
{
    volatile uint8_t *p = (volatile uint8_t *)(uintptr_t)(g_dev_host + off);
    if (bytes == 1) *p = (uint8_t)v; else if (bytes == 2) *(volatile uint16_t *)p = (uint16_t)v; else *(volatile uint32_t *)p = v;
}

/* ---- shared RAM with the sound CPU ---- */
#define SHARED_LO  0x1fa04000u
#define SHARED_HI  0x1fa10000u
#define INPUT_MAILBOX 0x1fa0bd02u
static uint32_t sharedram_read(uint32_t g, int bytes)           { return window_read(g - 0x1fa00000u, bytes); }
static void     sharedram_write(uint32_t g, int bytes, uint32_t v) { window_write(g - 0x1fa00000u, bytes, v); }

/* ---- bank registers ---- */
#define BANK_LO 0x1fa10020u
#define BANK_HI 0x1fa10030u
static uint32_t rombank_read(uint32_t g, int bytes) { (void)g; (void)bytes; return 0; }       /* write-only registers */
static void rombank_write(uint32_t g, int bytes, uint32_t v)
{
    if (bytes != 2) { de_log("[dev] rombank: %d-byte write at %08x ignored (only 16-bit writes are bank selects)", bytes, g); return; }
    const int rc = data_rom_select((g - BANK_LO) >> 1, v);
    de_log("[dev] rombank register %u <- %04x: data_rom_select rc=%d", (unsigned)((g - BANK_LO) >> 1), (unsigned)v, rc);
}

/* ---- key chip C431 ---- */
#define KEY_LO 0x1fa20000u
#define KEY_HI 0x1fa20020u
#define KEY_ID            431u      /* answer to the first boot challenge */
#define KEY_UNLOCK        0x9e61u   /* p1 value that switches the chip to number conversion */
/* Parameters: p1 = +0x00, p2 = +0x08, p3 = +0x18.  Answer: the five decimal digits of a value, two per 16-bit word
 * (+0x00 = tens:units, +0x08 = thousands:hundreds, +0x10 = ten-thousands).  Unlocked, the value is p3: the game shows its clocks
 * through this (guest 0x80060354 writes the seconds to +0x18 and reads the digits back).  Behaviour as MAME's keycus_c431. */
static struct { uint16_t p1, p2, p3; } g_key;
static uint32_t keycus_digits(uint32_t offset)
{
    const int unlocked = g_key.p1 == KEY_UNLOCK;
    if (g_key.p2 || !(unlocked || ((g_key.p1 == 0 || g_key.p1 == 0xab50u) && g_key.p3 == 0x7fffu))) return 0;
    const uint32_t v = unlocked ? g_key.p3 : KEY_ID;
    if (offset == 0x00) return (v % 10u) | ((v / 10u % 10u) << 8);
    if (offset == 0x08) return (v / 100u % 10u) | ((v / 1000u % 10u) << 8);
    if (offset == 0x10) return v / 10000u % 10u;
    return 0;
}
static uint32_t keycus_read(uint32_t g, int bytes)
{
    const uint32_t o = g - KEY_LO, h = keycus_digits(o & ~1u);
    return bytes == 1 ? (o & 1 ? h >> 8 : h & 0xffu) : h;
}
static void keycus_write(uint32_t g, int bytes, uint32_t v)
{
    const uint32_t o = g - KEY_LO;
    if (bytes == 2 && o == 0x00) g_key.p1 = (uint16_t)v;
    else if (bytes == 2 && o == 0x08) g_key.p2 = (uint16_t)v;
    else if (bytes == 2 && o == 0x18) g_key.p3 = (uint16_t)v;
    else de_log("[keycus] unexpected %d-byte write of %x at +%02x", bytes, (unsigned)v, (unsigned)o);
}

/* ---- interrupt controller (I_STAT 0x1f801070, I_MASK 0x1f801074) --------------------------------------------------------------------
 * The game reaches both through pointer words, so they are trapped devices (a plain-memory I_STAT would turn the dispatcher's
 * "write ~bit to acknowledge" into "set every other bit").  The only interrupt source is vblank, taken from the PSP's display vcount.
 * An interrupt is delivered synchronously on the game thread at the next trapped device access: the game's own libapi dispatcher
 * (guest 0x8007d120) runs natively, exactly as the BIOS exception exit would have entered it.  Not delivered inside the game's
 * EnterCriticalSection / ExitCriticalSection region (g_irq_masked, set by the stubs in guest_call.S) or from inside the dispatcher. */
#define IRQ_LO 0x1f801070u
#define IRQ_HI 0x1f801078u
#define IRQ_DISPATCHER 0x8007d120u
extern volatile uint32_t g_irq_masked;
extern uint32_t guest_host_ctx[2];
extern unsigned guest_call(unsigned entry, unsigned guest_gp, unsigned guest_sp);
#ifdef DE_PROF_EXITS
void prof_game_code(void); void __cyg_profile_func_enter(void *fn, void *site); void __cyg_profile_func_exit(void *fn, void *site);
#endif
static uint32_t g_istat, g_imask;
static int      g_in_irq;
static int      g_vcount_valid;
static unsigned g_vcount_last, g_vblank_delivered;
static uint32_t irq_read(uint32_t g, int bytes) { (void)bytes; return (g & 4u) ? g_imask : g_istat; }
static void irq_write(uint32_t g, int bytes, uint32_t v)
{
    if (g & 4u) { g_imask = v & 0x7ffu; de_log("[irq] I_MASK <- %03x", (unsigned)g_imask); }
    else g_istat &= v;
    (void)bytes;
}
int devices_in_irq(void) { return g_in_irq; }
void devices_irq_poll(void)
{
    if (g_in_irq || g_irq_masked) return;
    const unsigned vc = (unsigned)sceDisplayGetVcount();
    if (!g_vcount_valid) { g_vcount_valid = 1; g_vcount_last = vc; }
    else if (vc != g_vcount_last) { g_vcount_last = vc; g_istat |= 1u; input_vblank(); hiscore_vblank(); }          /* vblank; missed ones coalesce, as on hardware */
    if (!(g_istat & g_imask)) return;
    const GuestMap *m = loader_map();
    const uint32_t save[2] = { guest_host_ctx[0], guest_host_ctx[1] };
    g_in_irq = 1;
    const int perf_prev = perf_enter(PB_IRQ);
#ifdef DE_PROF_EXITS
    __cyg_profile_func_enter((void *)prof_game_code, 0);     /* game code called from C: don't charge it to this function */
#endif
    guest_call(loader_guest_to_host(IRQ_DISPATCHER), m->guest_gp, 0);
#ifdef DE_PROF_EXITS
    __cyg_profile_func_exit((void *)prof_game_code, 0);
#endif
    perf_leave(perf_prev);
    g_in_irq = 0;
    guest_host_ctx[0] = save[0]; guest_host_ctx[1] = save[1];
    if (++g_vblank_delivered <= 3 || (g_vblank_delivered % 600) == 0) de_log("[irq] interrupt dispatcher ran (%u so far), I_STAT=%03x I_MASK=%03x", g_vblank_delivered, (unsigned)g_istat, (unsigned)g_imask);
}

/* libapi's VSync wait loop (guest 0x8007cdf4): spins on the vblank counter at guest 0x800b9360, which only the vblank callback inside the
 * dispatcher increments.  The spin reads guest memory only, so no trapped access would ever deliver the interrupt: the whole wait is native C.
 * Timeout like the original (shift << 15 polls ~ a few frames): waits at most 4 * max(shift,1) vblanks, then logs the same message. */
#define VSYNC_COUNTER 0x800b9360u
void guest_vsync_wait(int target, unsigned shift)
{
    volatile const int *counter = (volatile const int *)loader_guest_to_host(VSYNC_COUNTER);
    unsigned budget = 4u * (shift ? shift : 1u);
    const int perf_prev = perf_enter(PB_VSYNC);
    devices_irq_poll();
    while (*counter < target) {
        if (budget-- == 0) { de_log("[irq] VSync wait timed out: counter %d target %d I_STAT=%03x I_MASK=%03x", *counter, target, (unsigned)g_istat, (unsigned)g_imask); break; }
        sceDisplayWaitVblankStart();
        devices_irq_poll();
    }
    perf_leave(perf_prev);
}

/* libapi root counters (guest GetRCnt 0x8007da8c / ResetRCnt 0x8007db28).  The counter registers at guest 0x1f801100.. are plain scratchpad
 * memory here and nothing ever counted in them, so the game's frame-pacing loop at 0x800101c4 (waits until GetRCnt(1) > target, VSync(0) per
 * pass) never ended: black screen.  Both routines are native C: a counter reads the elapsed time at its hardware rate, minus the value at the
 * last reset, as a 16-bit register.  Rates: counter 0 dot clock (640 wide: 53.693175 MHz / 4), counter 1 hblank (NTSC line rate),
 * counter 2 system clock / 8. */
static const uint32_t rcnt_hz[3] = { 13423294u, 15734u, 4233600u };
static uint32_t rcnt_raw(unsigned idx)
{
    const uint64_t us = (uint64_t)sceKernelGetSystemTimeWide();
    return (uint32_t)((us * rcnt_hz[idx]) / 1000000u);
}
static uint32_t g_rcnt_base[3];
void devices_skip_time(uint32_t us)          /* the game stood still this long: its counters did too */
{
    for (unsigned i = 0; i < 3; i++) g_rcnt_base[i] += (uint32_t)(((uint64_t)us * rcnt_hz[i]) / 1000000u);
}
uint32_t guest_get_rcnt(uint32_t a0)
{
    const unsigned idx = a0 & 0xffffu;
    if (idx >= 3) return 0;
    const int perf_prev = perf_enter(PB_HW);
    const uint32_t v = (rcnt_raw(idx) - g_rcnt_base[idx]) & 0xffffu;
    perf_leave(perf_prev);
    return v;
}
/* The game's frame-pacing loops (guest 0x80010174 and 0x800101c0): `while (!(target < GetRCnt(1))) DrawSync(0);` with target = word at guest 0x802157d4.
 * DrawSync is a no-op here, so the original only burned the game thread polling.  The loops are replaced at their entry by pacing_wait_hook,
 * which sleeps until hblank counter 1 passes the target (waking every <= 1 ms to deliver vblank interrupts) and resumes at the loop exit. */
#define PACING_TARGET 0x802157d4u
void guest_wait_pacing(void)
{
    const int32_t target = *(volatile const int32_t *)loader_guest_to_host(PACING_TARGET);
    g_perf_site = 0x800101c4u;
    const int perf_prev = perf_enter(PB_VSYNC);
    for (;;) {
        devices_irq_poll();
        const int32_t cur = (int32_t)((rcnt_raw(1) - g_rcnt_base[1]) & 0xffffu);
        if (target < cur) break;
        const uint32_t us = (uint32_t)(((uint64_t)(uint32_t)(target + 1 - cur) * 1000000u) / 15734u);
        if (us > 600u) sceKernelDelayThread(us > 1200u ? 1000u : us - 200u);
    }
    perf_leave(perf_prev);
}
uint32_t guest_reset_rcnt(uint32_t a0)
{
    const unsigned idx = a0 & 0xffffu;
    if (idx >= 3) return 0;
    g_rcnt_base[idx] = rcnt_raw(idx);
    return 1;
}

volatile void *device_shared_ptr(void) { return (volatile void *)(uintptr_t)(g_dev_host + 0x4000u); }
uint32_t device_shared_read16(uint32_t guest) { return window_read(guest - 0x1fa00000u, 2); }
void     device_shared_write16(uint32_t guest, uint32_t v) { window_write(guest - 0x1fa00000u, 2, v); }

void devices_init(uint32_t dev_host)
{
    g_dev_host = dev_host;
    /* The mailbox is ACTIVE HIGH: the game bit-reverses it through tables (0x80083d30/0x80083d50 map 0 -> 0), detects coin/start by rising edges
       (nor/and at 0x800578d0) and its "press any button" waits (0x8005bc50) end on a non-zero word.  Idle = 0 (it was 0xffff = everything held down). */
    for (uint32_t a = INPUT_MAILBOX; a < INPUT_MAILBOX + 14; a += 2) window_write(a - 0x1fa00000u, 2, 0u);
    input_init();
    hw_register_device("sharedram", SHARED_LO, SHARED_HI, sharedram_read, sharedram_write);
    hw_register_device("rombank",   BANK_LO,   BANK_HI,   rombank_read,   rombank_write);
    hw_register_device("keycus",    KEY_LO,    KEY_HI,    keycus_read,    keycus_write);
    hw_register_device("irq",       IRQ_LO,    IRQ_HI,    irq_read,       irq_write);
    de_log("[dev] devices ready: dev window %08x; sharedram %08x..%08x (input mailbox %08x idle 0), rombank %08x..%08x, keycus %08x..%08x",
           (unsigned)dev_host, SHARED_LO, SHARED_HI, INPUT_MAILBOX, BANK_LO, BANK_HI, KEY_LO, KEY_HI);
}

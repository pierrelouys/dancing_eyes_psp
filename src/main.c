/* main.c - Dancing Eyes (Namco System 11, 1996) on the PSP.
 * The original R3000 game code is loaded from the program ROM, relocated once, and RUN NATIVELY on the Allegrex (loader.c).
 * Everything hardware-facing is C written for the PSP: GPU -> GE, GTE -> VFPU, BIOS and board devices -> C.
 * This file only sets up the module, loads the ROM set and enters the game's boot code; it draws nothing itself.
 * NOT compiled yet (no PSP toolchain in the authoring sandbox) - see WORKLOG.md. */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspdebug.h>
#include <pspiofilemgr.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "rom.h"
#include <psppower.h>
#include "sound.h"
#include "loader.h"
#include "memory_meter.h"
#include "de_log.h"
#include "fault.h"
#include "monitor.h"
#include "kernel_bridge.h"
#include "perf.h"
#include "hiscore.h"

PSP_MODULE_INFO("DancingEyesPSP", 0, 1, 0);   /* USER mode; kernel-only calls go through the embedded dekernel.prx (kernel_bridge.c) */
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);
PSP_MAIN_THREAD_STACK_SIZE_KB(64);
#define GAME_STACK_BYTES (GUEST_RAM_SIZE + 0x40000u)     /* guest RAM + 64 KiB alignment + host frames */
/* The C heap must NOT swallow all user memory: the loader allocates guest RAM and the guest windows from the user partition afterwards. */
PSP_HEAP_SIZE_KB(2048);     /* largest user: the main-CPU sound fallback (about 600 KB).  The heap, like the program, sits below the guest block: growing either moves that
                             * block up and the virtual data-ROM window behind it runs into guest RAM (loader.c).  Large or one-off buffers: partition blocks. */

static int exit_cb(int a, int b, void *c) { (void)a; (void)b; (void)c; de_log("[exit] HOME: saving"); hiscore_flush(); de_log("[exit] stopping sound"); sound_shutdown(); de_log("[exit] sceKernelExitGame"); sceKernelExitGame(); return 0; }
static int power_cb(int a, int flags, void *c)
{
    (void)a; (void)c;
    if (flags & PSP_POWER_CB_SUSPENDING) sound_suspend();
    if (flags & PSP_POWER_CB_RESUME_COMPLETE) sound_resume();
    return 0;
}
static int cb_thread(SceSize args, void *argp)
{ (void)args; (void)argp; int id = sceKernelCreateCallback("exit", exit_cb, NULL); sceKernelRegisterExitCallback(id); scePowerRegisterCallback(-1, sceKernelCreateCallback("power", power_cb, NULL)); sceKernelSleepThreadCB(); return 0; }
static void setup_callbacks(void)
{ int id = sceKernelCreateThread("cb", cb_thread, 0x11, 0x4000, PSP_THREAD_ATTR_USER, 0); if (id >= 0) sceKernelStartThread(id, 0, 0); }

/* Start-up failure (ROM missing / unreadable, no memory): say exactly why, on screen and in the log, and wait for HOME. */
static void fatal(const char *why)
{
    char cwd[256];
    if (!getcwd(cwd, sizeof cwd)) strcpy(cwd, "(unknown)");
    de_log("FATAL: %s (cwd=%s)", why, cwd);
    pspDebugScreenInit();
    pspDebugScreenPrintf("Dancing Eyes PSP\n\n%s\n\nLooked in: %s\n"
                         "Put the zipped MAME ROM set (Japan) in the same folder as the game (EBOOT/PRX).\n\nPress HOME to quit.\n",
                         why, cwd);
    for (;;) sceKernelDelayThread(100 * 1000);
}

/* progress while compressed chips are unpacked (first start only) */
static void rom_notice(const char *text)
{
    static int shown;
    if (!shown) { pspDebugScreenInit(); pspDebugScreenPrintf("Dancing Eyes PSP\n\n"); shown = 1; }
    pspDebugScreenPrintf("%s\n", text);
}

extern void call_on_stack(uint32_t sp, void (*fn)(void));   /* guest_call.S */
static void guest_stack_probe(void) { de_log("[probe] 2: log written from the guest stack"); }

/* the PSP keeps the working directory per thread: every thread that opens files calls this first */
static char g_game_dir[256];
void de_enter_game_dir(void)
{
    if (!g_game_dir[0]) return;
    const int rc = sceIoChdir(g_game_dir);
    if (rc < 0) de_log("[main] sceIoChdir(%s) failed: 0x%08x", g_game_dir, (unsigned)rc);
}

/* the whole game runs here: this thread's stack holds guest RAM (loader.c) */
static int game_thread(SceSize args, void *argp)
{
    (void)args;
    const char *argv0 = *(const char **)argp;
    de_enter_game_dir();
    { char cwd[256]; if (!getcwd(cwd, sizeof cwd)) strcpy(cwd, "(unknown)");
      de_log("[main] argv0=%s cwd=%s firmware=%08x", argv0, cwd, (unsigned)sceKernelDevkitVersion()); }
    de_log("[main] user memory: %u KiB free, largest block %u KiB; main thread id %x", (unsigned)sceKernelTotalFreeMemSize() / 1024u, (unsigned)sceKernelMaxFreeMemSize() / 1024u, (unsigned)sceKernelGetThreadId());
    if (kernel_bridge_start()) fatal("kernel bridge (dekernel.prx) failed to load - needs CFW and a writable game folder");
    if (de_fault_install() < 0) fatal("could not register the exception handler through the kernel bridge");

    DE_STEP("find the ROM chips in the folder's zips (unpacks compressed ones once)");
    rom_set_notice(rom_notice);
    if (rom_open(".")) fatal(rom_error());
    DE_STEP("load + relocate the original game image");
    if (loader_load()) fatal(loader_error());
    if (g_log_on) memory_meter_start();
    if (sound_start()) de_log("[main] sound driver did not start");
    if (g_log_on) monitor_start(sceKernelGetThreadId());
    if (g_log_on) perf_start(sceKernelGetThreadId());
    /* probe 2: the last "[probe]" line in de_log.txt names the step that hangs the console */
    de_log("[probe] 2: syscalls with sp in guest RAM");
    call_on_stack((uint32_t)(uintptr_t)loader_map()->ram + 0x3ffff0u, guest_stack_probe);
    de_log("[probe] 2 passed");
    DE_STEP("enter the game's boot code natively");
    const int rc = loader_run_boot();                       /* returns only if the game itself returns */
    de_log("[main] the game code RETURNED %d to the loader (it should never return: that is the crt0 falling off the end or a longjmp-style exit)", rc);
    de_log_ring_dump(300, "after the game returned"); de_log_commit();
    sceKernelExitGame();
    return 0;
}

int main(int argc, char **argv)
{
    setup_callbacks();
    de_log_init();
    de_log("==== Dancing Eyes PSP trace %s %s ====", __DATE__, __TIME__);
    const char *argv0 = argc > 0 && argv[0] ? argv[0] : "";
    snprintf(g_game_dir, sizeof g_game_dir, "%s", argv0);
    { char *slash = strrchr(g_game_dir, '/'); if (slash) slash[1] = 0; else g_game_dir[0] = 0; }
    const int th = sceKernelCreateThread("de_game", game_thread, 0x20, GAME_STACK_BYTES, PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, NULL);
    if (th < 0 || sceKernelStartThread(th, sizeof argv0, &argv0) < 0) { de_log("FATAL: cannot start the game thread (0x%08x)", (unsigned)th); sceKernelDelayThread(3 * 1000 * 1000); }
    else sceKernelWaitThreadEnd(th, NULL);
    sceKernelExitGame();
    return 0;
}

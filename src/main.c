/* main.c - Dancing Eyes (Namco System 11, 1996) on the PSP.
 * The original R3000 game code is loaded from the program ROM, relocated once, and RUN NATIVELY on the Allegrex (loader.c).
 * Everything hardware-facing is C written for the PSP: GPU -> GE, GTE -> VFPU, BIOS and board devices -> C.
 * This file only sets up the module, loads the ROM set and enters the game's boot code; it draws nothing itself.
 * NOT compiled yet (no PSP toolchain in the authoring sandbox) - see WORKLOG.md. */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspdebug.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "rom.h"
#include "sound_sas.h"
#include "loader.h"
#include "memory_meter.h"
#include "de_log.h"
#include "fault.h"
#include "monitor.h"
#include "kernel_bridge.h"
#include "perf.h"

PSP_MODULE_INFO("DancingEyesPSP", 0, 1, 0);   /* USER mode; kernel-only calls go through the embedded dekernel.prx (kernel_bridge.c) */
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);
PSP_MAIN_THREAD_STACK_SIZE_KB(256);
/* The C heap must NOT swallow all user memory: the loader allocates guest RAM and the guest windows from the user partition afterwards. */
PSP_HEAP_SIZE_KB(4608);     /* GE vertex pool/batch + miniz.  Image texels are partition blocks (gpu_partition_alloc): a bigger heap would move the guest block up and the virtual data-ROM window would run into guest RAM */

static int exit_cb(int a, int b, void *c) { (void)a; (void)b; (void)c; sceKernelExitGame(); return 0; }
static int cb_thread(SceSize args, void *argp)
{ (void)args; (void)argp; int id = sceKernelCreateCallback("exit", exit_cb, NULL); sceKernelRegisterExitCallback(id); sceKernelSleepThreadCB(); return 0; }
static void setup_callbacks(void)
{ int id = sceKernelCreateThread("cb", cb_thread, 0x11, 0xFA0, PSP_THREAD_ATTR_USER, 0); if (id >= 0) sceKernelStartThread(id, 0, 0); }

/* Start-up failure (ROM missing / unreadable, no memory): say exactly why, on screen and in the log, and wait for HOME. */
static void fatal(const char *why)
{
    char cwd[256];
    if (!getcwd(cwd, sizeof cwd)) strcpy(cwd, "(unknown)");
    de_log("FATAL: %s (cwd=%s)", why, cwd);
    pspDebugScreenInit();
    pspDebugScreenPrintf("Dancing Eyes PSP\n\n%s\n\nLooked for: %s/%s\n"
                         "Put the MAME ROM set %s in the same folder as the game (EBOOT/PRX).\n\nPress HOME to quit.\n",
                         why, cwd, ROM_ZIP_NAME, ROM_ZIP_NAME);
    for (;;) sceKernelDelayThread(100 * 1000);
}

int main(int argc, char **argv)
{
        setup_callbacks();
    de_log_init();
    de_log("==== Dancing Eyes PSP trace %s %s ====", __DATE__, __TIME__);
    { char cwd[256]; if (!getcwd(cwd, sizeof cwd)) strcpy(cwd, "(unknown)");
      de_log("[main] argc=%d argv0=%s cwd=%s firmware=%08x", argc, argc > 0 && argv[0] ? argv[0] : "(none)", cwd, (unsigned)sceKernelDevkitVersion()); }
    de_log("[main] user memory: %u KiB free, largest block %u KiB; main thread id %x", (unsigned)sceKernelTotalFreeMemSize() / 1024u, (unsigned)sceKernelMaxFreeMemSize() / 1024u, (unsigned)sceKernelGetThreadId());
    if (kernel_bridge_start()) fatal("kernel bridge (dekernel.prx) failed to load - needs CFW and a writable game folder");
    if (de_fault_install() < 0) fatal("could not register the exception handler through the kernel bridge");
    monitor_start(sceKernelGetThreadId());
    DE_STEP("open the ROM zip (stays open: the data ROM is read from it at run time)");
    if (rom_open(ROM_ZIP_NAME)) fatal(rom_error());
    DE_STEP("load + relocate the original game image");
    if (loader_load()) fatal(loader_error());
    memory_meter_start();
    if (sound_sas_start()) de_log("[main] sound driver did not start");
    perf_start(sceKernelGetThreadId());
    DE_STEP("enter the game's boot code natively");
    const int rc = loader_run_boot();                       /* returns only if the game itself returns */
    de_log("[main] the game code RETURNED %d to the loader (it should never return: that is the crt0 falling off the end or a longjmp-style exit)", rc);
    de_log_ring_dump(300, "after the game returned"); de_log_commit();
    sceKernelExitGame();
    return 0;
}

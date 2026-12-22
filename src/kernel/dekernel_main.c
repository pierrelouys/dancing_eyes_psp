/* dekernel_main.c - kernel-mode helper module ("dekernel.prx"), the kernel bridge of the user-mode game (same scheme as the Links / ME-core
 * kcall.prx and kirkrng.prx helpers).  It is embedded in the EBOOT, written next to it, and loaded into the kernel partition by
 * kernel_bridge.c.  Anything that needs kernel privilege lives here and is exported to the game as the "dekernel" library. */
#include <pspkernel.h>
#include <pspsdk.h>
#include <pspdebug.h>        /* PspDebugRegBlock / PspDebugErrorHandler types only: libpspdebug is NOT linked */
#include <psputilsforkernel.h>
#include "../kernel_bridge.h"

PSP_MODULE_INFO("dekernel", 0x1006, 1, 1);
PSP_NO_CREATE_MAIN_THREAD();

/* ExceptionManagerForKernel import: unusable from a user module, so the registration happens here.  The exception stub
 * (dekernel_exception_asm.S, the SDK's own) saves the registers in _pspDebugExceptRegs and enters _pspDebugTrapEntry, which calls the game's
 * handler (de_fault_thunk) with a pointer to them. */
int sceKernelRegisterDefaultExceptionHandler(void *func);
void _pspDebugExceptionHandler(void);
PspDebugRegBlock _pspDebugExceptRegs;
/* read by dekernel_exception_asm.S: the game's handler and a user-memory copy of the registers */
void *g_user_handler;
PspDebugRegBlock *g_user_regs;

int de_kernel_install_error_handler(void *handler, void *user_regs)
{
    g_user_handler = handler;
    g_user_regs = (PspDebugRegBlock *)user_regs;
    return sceKernelRegisterDefaultExceptionHandler((void *)((unsigned)_pspDebugExceptionHandler | 0x80000000u));
}

/* Run a game function with kernel privilege (the syscall into this module already switched to kernel mode). */
int de_kernel_call(DeKernelFn fn)
{
    sceKernelIcacheInvalidateAll();
    return fn();
}

int de_kernel_call_param(DeKernelParamFn fn, void *param)
{
    sceKernelIcacheInvalidateAll();
    return fn(param);
}

int module_start(SceSize args, void *argp) { (void)args; (void)argp; return 0; }
int module_stop(void) { return 0; }

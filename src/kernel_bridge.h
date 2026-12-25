/* kernel_bridge.h - the game is a USER-mode module; everything that needs kernel privilege goes through the embedded kernel helper
 * (src/kernel/dekernel_main.c).  kernel_bridge_start() writes dekernel.prx next to the EBOOT and loads it into the kernel partition. */
#ifndef KERNEL_BRIDGE_H
#define KERNEL_BRIDGE_H
typedef int (*DeKernelFn)(void);
typedef int (*DeKernelParamFn)(void *);

/* ---- exported by dekernel.prx (library "dekernel") ---- */
int de_kernel_install_error_handler(void *handler, void *user_regs);   /* sceKernelRegisterDefaultExceptionHandler via the SDK exception stub */
int de_kernel_call(DeKernelFn fn);                    /* run fn with kernel privilege */
int de_kernel_call_param(DeKernelParamFn fn, void *param);
int de_kernel_hold_pll(int on);                        /* 1: refuse PLL clock changes (while the ME sound task runs), 0: allow */

/* ---- game side ---- */
int kernel_bridge_start(void);                        /* 0 = module loaded and started; <0 = failure (already logged) */
int kernel_bridge_ready(void);
#endif

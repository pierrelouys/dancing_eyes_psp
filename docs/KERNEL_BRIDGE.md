# Kernel bridge
The game module is user mode. Kernel-only calls live in `src/kernel/dekernel_main.c` -> `dekernel.prx` (built by src/Makefile, embedded with `xxd -i`, written next to the EBOOT at start, loaded with `pspSdkLoadStartModule(..., PSP_MEMORY_PARTITION_KERNEL)`; needs CFW and a writable game folder).
Exports (library `dekernel`, declared in `src/kernel_bridge.h`): `de_kernel_install_error_handler` (registers the exception handler), `de_kernel_call` / `de_kernel_call_param` (run a function with kernel privilege).
Add new kernel-only needs as exports there, not by making the game kernel mode.

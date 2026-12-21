/* kernel_bridge.c - extracts the embedded kernel helper next to the EBOOT and loads it into the kernel partition (CFW), like Links does. */
#include <pspkernel.h>
#include <pspsdk.h>
#include "kernel_bridge.h"
#include "de_log.h"

#define KERNEL_PRX_FILE "./dekernel.prx"

extern unsigned char dekernel_prx[];
extern unsigned int dekernel_prx_len;

static int g_ready;

int kernel_bridge_ready(void) { return g_ready; }

int kernel_bridge_start(void)
{
    if (g_ready) return 0;
    de_log("[kbridge] writing %u byte kernel helper to %s", dekernel_prx_len, KERNEL_PRX_FILE);
    const SceUID fd = sceIoOpen(KERNEL_PRX_FILE, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) { de_log("[kbridge] sceIoOpen(%s) failed: 0x%08x", KERNEL_PRX_FILE, (unsigned)fd); return -1; }
    const int written = sceIoWrite(fd, dekernel_prx, (int)dekernel_prx_len);
    sceIoClose(fd);
    if (written != (int)dekernel_prx_len) { de_log("[kbridge] short write: %d of %u bytes", written, dekernel_prx_len); return -2; }
    const SceUID mod = pspSdkLoadStartModule(KERNEL_PRX_FILE, PSP_MEMORY_PARTITION_KERNEL);
    if (mod < 0) { de_log("[kbridge] pspSdkLoadStartModule(kernel partition) failed: 0x%08x", (unsigned)mod); return -3; }
    g_ready = 1;
    de_log("[kbridge] dekernel module started, uid=%x", (unsigned)mod);
    return 0;
}

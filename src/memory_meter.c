/* memory_meter.c - same method and timing as the Links PSP port (psp_memory.c): the largest block malloc() accepts is found by binary search,
 * held, and the search repeated until nothing is left; the held blocks' total (plus the pointer table) is the allocatable heap.  Own thread
 * (priority 32, 16 KiB stack), first sample after 2 s, then 3 s apart by start time (immediately if a probe takes longer).
 * Each sample goes to de_log.txt as one "[MEMORY]" line.  The kernel's own user-partition numbers are appended: the guest RAM and windows are
 * partition allocations, not heap, so the malloc probe alone cannot see them. */
#include <stdint.h>
#include <stdlib.h>
#include <pspkernel.h>
#include "memory_meter.h"
#include "de_log.h"

#define MIB (1024U * 1024U)
#define POINTER_BATCH 10U
#define MEASUREMENT_INTERVAL_US (3U * 1000U * 1000U)
#define SHUTDOWN_POLL_US (250U * 1000U)
#define INITIAL_DELAY_US (2U * 1000U * 1000U)

static volatile unsigned int g_generation, g_shutdown_requested;
static SceUID g_thread = -1, g_probe_sema = -1;

void memory_meter_probe_lock(void)   { if (g_probe_sema >= 0) sceKernelWaitSema(g_probe_sema, 1, NULL); }
void memory_meter_probe_unlock(void) { if (g_probe_sema >= 0) sceKernelSignalSema(g_probe_sema, 1); }

static uint32_t find_largest_block(void)
{
    uint32_t accepted = 0, step = MIB;
    while (step) {
        const uint32_t candidate = accepted + step;
        void *volatile block = malloc((size_t)candidate);   /* volatile + -fno-builtin-malloc (Makefile): GCC otherwise deletes the malloc/free pair and the loop never ends */
        if (block) { accepted = candidate; free(block); } else step >>= 1;
    }
    return accepted;
}

static uint32_t measure_total_available(void)
{
    void **blocks = NULL;
    uint32_t count = 0, capacity = 0, total = 0;
    for (;;) {
        if (count == capacity) {
            const uint32_t next = capacity + POINTER_BATCH;
            void **grown = (void **)realloc(blocks, (size_t)next * sizeof(*blocks));
            if (!grown) break;
            total += (next - capacity) * (uint32_t)sizeof(*blocks);
            blocks = grown; capacity = next;
        }
        const uint32_t largest = find_largest_block();
        if (!largest) break;
        void *volatile block = malloc((size_t)largest);
        if (!block) break;
        blocks[count++] = block;
        total += largest;
        if ((count & 63u) == 0) sceKernelDelayThread(1000);   /* the PSP kernel does not time-slice equal priorities: without this sleep the probe starved the game thread (same priority 32) for as long as it ran */
    }
    while (count) free(blocks[--count]);
    free(blocks);
    return total;
}

static int delay_unless_stopping(unsigned int delay_us)
{
    while (delay_us && !g_shutdown_requested) {
        const unsigned int slice = delay_us > SHUTDOWN_POLL_US ? SHUTDOWN_POLL_US : delay_us;
        sceKernelDelayThread(slice);
        delay_us -= slice;
    }
    return !g_shutdown_requested;
}

static int measurement_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    if (!delay_unless_stopping(INITIAL_DELAY_US)) return 0;
    while (!g_shutdown_requested) {
        const unsigned int started = sceKernelGetSystemTimeLow();
        memory_meter_probe_lock();
        const unsigned int available = measure_total_available();
        memory_meter_probe_unlock();
        const unsigned int elapsed = sceKernelGetSystemTimeLow() - started;
        const unsigned int tenths = (available * 10U + MIB / 2U) / MIB;
        g_generation++;
        de_log("[MEMORY] total_available=%u.%u MB bytes=%u probe_ms=%u sample=%u | user partition free=%u KiB largest=%u KiB",
               tenths / 10U, tenths % 10U, available, elapsed / 1000U, g_generation,
               (unsigned)sceKernelTotalFreeMemSize() / 1024u, (unsigned)sceKernelMaxFreeMemSize() / 1024u);
        if (elapsed < MEASUREMENT_INTERVAL_US && !delay_unless_stopping(MEASUREMENT_INTERVAL_US - elapsed)) break;
    }
    return 0;
}

void memory_meter_start(void)
{
    if (g_thread >= 0) return;
    g_shutdown_requested = 0;
    g_probe_sema = sceKernelCreateSema("de_mem_probe", 0, 1, 1, NULL);
    g_thread = sceKernelCreateThread("de_ram_meter", measurement_thread, 32, 0x4000, PSP_THREAD_ATTR_USER, NULL);
    if (g_thread < 0) { de_log("[MEMORY] sampler thread creation failed result=%d", g_thread); return; }
    de_log("[MEMORY] sampler started refresh_ms=%u initial_delay_ms=%u method=malloc-probe", MEASUREMENT_INTERVAL_US / 1000U, INITIAL_DELAY_US / 1000U);
    const int r = sceKernelStartThread(g_thread, 0, NULL);
    if (r < 0) { de_log("[MEMORY] sampler thread start failed result=%d", r); sceKernelDeleteThread(g_thread); g_thread = -1; }
}

void memory_meter_stop(void)
{
    if (g_thread < 0) return;
    g_shutdown_requested = 1;
    sceKernelWaitThreadEnd(g_thread, NULL);
    sceKernelDeleteThread(g_thread); g_thread = -1;
    de_log("[MEMORY] sampler stopped samples=%u", g_generation);
}

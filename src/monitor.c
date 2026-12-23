/* monitor.c - the game runs natively on the main thread and can hang without ever returning to C.  This thread (higher priority, so it
 * preempts a spinning guest) keeps writing what it can see from outside:
 *   - every 2 s (and whenever the POST code changes): thread state, counters of every category, last device access, last BIOS call, free memory;
 *   - a STALL notice when no BIOS/device/GPU event happened for 3 s, with the length of the current polling run, followed by the newest
 *     flight-recorder events: the last event before the stall tells where the guest went quiet (pc= / ra= are guest addresses);
 *   - the file is closed/reopened each beat so nothing sits in a buffer if the PSP then locks up. */
#include <pspkernel.h>
#include <stdio.h>
#include <string.h>
#include "monitor.h"
#include "de_log.h"
#include "hwtrap.h"
#include "bios_calls.h"
#include "devices.h"
#include "pause.h"

static int g_game_thread = -1;

static const char *state_name(int st)
{
    switch (st) { case 1: return "RUNNING"; case 2: return "READY"; case 4: return "WAITING"; case 8: return "SUSPENDED"; case 0x10: return "WAIT+SUSPEND"; case 0x20: return "DORMANT"; case 0x40: return "DEAD"; default: return "?"; }
}

static int monitor_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    uint32_t last_activity = 0, quiet_beats = 0, beat = 0, last_post = 0xffffffffu;
    for (;;) {
        sceKernelDelayThread(250 * 1000);
        beat++;
        const uint8_t post = device_post_code();
        const uint32_t activity = de_log_count[LC_HW] + de_log_count[LC_BIOS] + de_log_count[LC_GPU] + de_log_count[LC_DMA] + hw_repeat_count();
        if (post != last_post) { if (last_post != 0xffffffffu) de_log("[mon] POST code %02x -> %02x", (unsigned)last_post, (unsigned)post); last_post = post; }
        if (activity == last_activity && !g_pause_open) quiet_beats++; else quiet_beats = 0;
        last_activity = activity;

        SceKernelThreadInfo ti; memset(&ti, 0, sizeof ti); ti.size = sizeof ti;
        const int trc = sceKernelReferThreadStatus(g_game_thread, &ti);
        if (trc == 0 && (ti.status & 0x60)) { de_log("[mon] GAME THREAD IS GONE (status %s): it exited or was killed without a report", state_name(ti.status)); de_log_ring_dump(200, "game thread ended"); de_log_commit(); }

        if ((beat & 7) == 0) {
            char hw[140], bios[120];
            hw_last_summary(hw, sizeof hw); bios_last_summary(bios, sizeof bios);
            de_log("[mon] up %us  game thread %s (wait type %x id %x, preempted %u+%u)  POST %02x  free %u KiB", (unsigned)de_log_seconds(), trc == 0 ? state_name(ti.status) : "?", trc == 0 ? (unsigned)ti.waitType : 0u, trc == 0 ? (unsigned)ti.waitId : 0u,
                   trc == 0 ? (unsigned)ti.intrPreemptCount : 0u, trc == 0 ? (unsigned)ti.threadPreemptCount : 0u, (unsigned)post, (unsigned)sceKernelTotalFreeMemSize() / 1024u);
            de_log("[mon] counts: " "main=%u loader=%u rom=%u bios=%u hw=%u dev=%u gpu=%u dma=%u ge(frames)=%u gte=%u", (unsigned)de_log_count[LC_MAIN], (unsigned)de_log_count[LC_LOADER], (unsigned)de_log_count[LC_ROM], (unsigned)de_log_count[LC_BIOS], (unsigned)de_log_count[LC_HW],
                   (unsigned)de_log_count[LC_DEV], (unsigned)de_log_count[LC_GPU], (unsigned)de_log_count[LC_DMA], (unsigned)de_log_count[LC_GE], (unsigned)de_log_count[LC_GTE]);
            de_log("[mon] last hw:   %s", hw);
            de_log("[mon] last bios: %s", bios);
            de_log_commit();
        }
        if (quiet_beats == 12 || (quiet_beats > 12 && quiet_beats % 80 == 0)) {
            de_log("[mon] STALL: %u s without a BIOS call, device access, GPU or DMA event. The guest is spinning in native code that touches no trapped device, blocked in a host call, or dead. Current repeat run of one device access: %u", quiet_beats / 4, (unsigned)hw_repeat_count());
            de_log_ring_dump(60, "stall");
            de_log_commit();
        } else if (hw_repeat_count() && (hw_repeat_count() & 0xfffu) == 0) {
            de_log("[mon] polling loop: the same device access has repeated %u times (see 'last hw' - the guest is waiting for that register to change)", (unsigned)hw_repeat_count());
        }
    }
    return 0;
}

void monitor_start(int game_thread_id)
{
    g_game_thread = game_thread_id;
    const int id = sceKernelCreateThread("de_monitor", monitor_thread, 0x10, 0x4000, PSP_THREAD_ATTR_USER, 0);
    if (id >= 0) sceKernelStartThread(id, 0, 0);
    de_log("[mon] monitor thread %s (id %x), watching game thread %x", id >= 0 ? "started" : "FAILED to start", (unsigned)id, (unsigned)game_thread_id);
}

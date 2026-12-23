/*
 * PSP Software Development Kit - https://github.com/pspdev
 * -----------------------------------------------------------------------
 * Licensed under the BSD license, see LICENSE in PSPSDK root for details.
 *
 * prof.c - Main profiler code
 *
 * Copyright (c) 2005 urchin <c64psp@gmail.com>
 *
 */
#include <stdlib.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>

#include <pspsuspend.h>
#include <pspprof.h>

/* Changed from PSPSDK's prof.c (BSD, see PSPSDK LICENSE): the tables live in volatile memory (partition 5, 4 MiB), not the C heap.
 * The game needs that heap for its own tables.  Locked once and kept; every capture reuses it. */
static unsigned char *g_vol;
static int g_vol_size;

#define	GMON_PROF_ON	0
#define	GMON_PROF_BUSY	1
#define	GMON_PROF_ERROR	2
#define	GMON_PROF_OFF	3

#define GMONVERSION	0x00051879

#include <pspthreadman.h>

/** gmon.out file header */
struct gmonhdr 
{
        int lpc;        /* lowest pc address */
        int hpc;        /* highest pc address */
        int ncnt;       /* size of samples + size of header */
        int version;    /* version number */
        int profrate;   /* profiling clock rate */
        int resv[3];    /* reserved */
};

/** frompc -> selfpc graph */
struct rawarc 
{
        unsigned int frompc;
        unsigned int selfpc;
        unsigned int count;
};

/** context */
struct gmonparam 
{
        int state;
        unsigned int lowpc;         /* runtime text start (for range checks) */
        unsigned int highpc;        /* runtime text end (for range checks) */
        unsigned int lowpc_link;    /* link-time text start (for output) */
        unsigned int highpc_link;   /* link-time text end (for output) */
        unsigned int textsize;
        unsigned int hashfraction;

        int narcs;
        struct rawarc *arcs;

        int nsamples;
        unsigned int *samples;

        int timer;
        
        unsigned int pc;
};

/// holds context statistics
static struct gmonparam gp;

#ifdef DE_PROF_EXITS
/* make PROF_EXITS=1: -finstrument-functions reports returns too, so a tick goes to the function that is running NOW, not to the last one
 * entered.  Only the game thread is followed.  An empty stack means no instrumented C function is running: the game's own code (and
 * the assembly stubs), charged to the symbol prof_game_code.  The thread is told apart by where $sp points (no syscall per call). */
#include "loader.h"
#define STACK_MAX 64
#define NOINSTR __attribute__((no_instrument_function))
static unsigned int g_stack[STACK_MAX];
static volatile int g_depth;
static unsigned int g_sp_lo, g_sp_size, g_ram_lo;

__attribute__((used, noinline, no_instrument_function)) void prof_game_code(void) { __asm__ volatile("nop"); }

static inline NOINSTR int on_game_thread(void)
{
        register unsigned int sp __asm__("$29");
        return sp - g_sp_lo < g_sp_size || sp - g_ram_lo < GUEST_RAM_SIZE || (g_sp_size && sp - 0x00010000u < 0x4000u);
}
NOINSTR void __cyg_profile_func_enter(void *fn, void *site)
{
        (void)site;
        if (!on_game_thread()) return;
        const int d = g_depth;
        if (d < STACK_MAX) g_stack[d] = (unsigned int)fn;
        g_depth = d + 1;
}
NOINSTR void __cyg_profile_func_exit(void *fn, void *site)
{
        (void)site;
        if (!on_game_thread()) return;
        int d = g_depth;
        if (d > STACK_MAX) { g_depth = d - 1; return; }
        while (d > 0) if (g_stack[--d] == (unsigned int)fn) { g_depth = d; return; }   /* entered before the capture: not found, ignored */
}
static NOINSTR void follow_this_thread(void)
{
        SceKernelThreadInfo ti;
        memset(&ti, 0, sizeof(ti));
        ti.size = sizeof(ti);
        g_sp_size = 0;
        g_ram_lo = 0x80000000u;
        g_depth = 0;
        if (sceKernelReferThreadStatus(sceKernelGetThreadId(), &ti) != 0) return;
        g_sp_lo = (unsigned int)ti.stack;
        g_ram_lo = (unsigned int)loader_map()->ram;
        g_sp_size = ti.stackSize;
}
#endif

/// one histogram per four bytes of text space
#define	HISTFRACTION	4

/// define sample frequency - 1000 hz = 1ms
#define SAMPLE_FREQ     1000

/// have we allocated memory and registered already
static int initialized = 0;

/// defined by linker
extern int _ftext;
extern int _etext;

/// _start is the entry point defined in both crt0.c and crt0_prx.c
extern int _start;

/// module_start is only defined in PRX startup code (crt0_prx.c) as an alias for _start
/// Using weak reference allows us to detect PRX vs PBP at runtime
/// We also verify module_start == _start to handle the case where a PBP defines its own module_start
extern int module_start __attribute__((weak));

/// relocation offset: runtime_address - link_address (for PRX)
static unsigned int reloc_offset;

/* forward declarations */
__attribute__((__no_instrument_function__, __no_profile_instrument_function__))
void __gprof_cleanup(void);
__attribute__((__no_instrument_function__, __no_profile_instrument_function__))
void __mcount(unsigned int, unsigned int);
__attribute__((__no_instrument_function__, __no_profile_instrument_function__))
static SceUInt timer_handler(SceUID uid, SceKernelSysClock *c1, SceKernelSysClock *c2, void *common);

/** Initializes pg library

    After calculating the text size, initialize() allocates enough
    memory to allow fastest access to arc structures, and some more
    for sampling statistics. Note that this also installs a timer that
    runs at 1000 hert.
*/
__attribute__((__no_instrument_function__, __no_profile_instrument_function__))
static void initialize()
{
        initialized = 1;

        memset(&gp, '\0', sizeof(gp));
        gp.state = GMON_PROF_ON;

        /* Detect PRX vs PBP using the module_start symbol.
           In crt0_prx.c, module_start is defined as an alias for _start,
           so they share the same address. We check both conditions:
           1. module_start exists (not NULL)
           2. module_start and _start are at the same address
           This handles edge cases where a PBP defines its own module_start function.

           For PRX (relocatable modules):
           - Linked at address 0 (or small offset like 0x20 for C++)
           - Relocated at load time to a PAGE-ALIGNED address (e.g., 0x08804000)
           - reloc_offset = page-aligned load base
           - link_addr = runtime_addr - reloc_offset

           For PBP (standard executables):
           - Linked at address 0x08804000 + offset (typically _ftext = 0x0880403c)
           - Loaded at same address (no relocation)
           - reloc_offset = 0
           - link_addr = runtime_addr
        */
        gp.lowpc = (unsigned int)&_ftext;
        gp.highpc = (unsigned int)&_etext;

        unsigned int runtime_base = (unsigned int)&_ftext & 0x0FFFFFFF;

        if (&module_start != NULL && (void *)&module_start == (void *)&_start) {
                /* PRX: code was relocated from near-zero to runtime address.
                   The load base is page-aligned, so we can compute it by masking
                   off the page offset. The link-time _ftext is the page offset. */
                unsigned int page_offset = runtime_base & 0xFFF;
                reloc_offset = runtime_base - page_offset;  /* Page-aligned load base */
                gp.lowpc_link = page_offset;                /* Link-time _ftext */
                gp.highpc_link = (gp.highpc - gp.lowpc) + page_offset;
        } else {
                /* PBP: no relocation, addresses match ELF */
                reloc_offset = 0;
                gp.lowpc_link = runtime_base;
                gp.highpc_link = (unsigned int)&_etext & 0x0FFFFFFF;
        }
        gp.textsize = gp.highpc - gp.lowpc;
        gp.hashfraction = HISTFRACTION;

        gp.narcs = (gp.textsize + gp.hashfraction - 1) / gp.hashfraction;
        gp.nsamples = gp.narcs;
        if (!g_vol)
        {
                void *ptr = NULL;
                if (sceKernelVolatileMemTryLock(0, &ptr, &g_vol_size) == 0)
                        g_vol = ptr;
        }
        if (g_vol && gp.narcs * (int)(sizeof(struct rawarc) + sizeof(unsigned int)) <= g_vol_size)
                gp.arcs = (struct rawarc *)g_vol;
        else
                gp.arcs = NULL;
        if (gp.arcs == NULL)
        {
                gp.state = GMON_PROF_ERROR;
                return;
        }

        gp.samples = (unsigned int *)(gp.arcs + gp.narcs);

        memset((void *)gp.arcs, '\0', gp.narcs * (sizeof(struct rawarc)));
        memset((void *)gp.samples, '\0', gp.nsamples * (sizeof(unsigned int )));

        gp.timer = sceKernelCreateVTimer("gprof timer", NULL);
        if (gp.timer < 0)
        {
                gp.arcs = 0;
                gp.samples = 0;
                gp.state = GMON_PROF_ERROR;
                return;
        }

        SceKernelSysClock sc;
        sc.hi = 0;
        sc.low = SAMPLE_FREQ;
        
        int thid = sceKernelGetThreadId();
        
        SceKernelThreadInfo info;
        memset(&info, 0, sizeof(info));
        info.size = sizeof(info);
        int ret = sceKernelReferThreadStatus(thid, &info);
        
        if(ret == 0)
        {
            void* timer_addr = timer_handler;
            if((info.attr & PSP_THREAD_ATTR_USER) == 0)
            {
                timer_addr += 0x80000000;
            }
        
            ret = sceKernelSetVTimerHandler(gp.timer, &sc, timer_addr, NULL);
        }
        
        if(ret == 0)
        {
            sceKernelStartVTimer(gp.timer);
        }
}

__attribute__((__no_instrument_function__, __no_profile_instrument_function__))
void gprof_start(void) {
        // There is already a profiling session running, let's stop it and ignore the result
        if (gp.state == GMON_PROF_ON) {
                gprof_stop(NULL, 0);
        }
        initialize();
#ifdef DE_PROF_EXITS
        follow_this_thread();
#endif
}

__attribute__((__no_instrument_function__, __no_profile_instrument_function__))
void gprof_stop(const char* filename, int should_dump)
{
        FILE *fp;
        int i;
        struct gmonhdr hdr;

        if (gp.state != GMON_PROF_ON)
        {
                /* profiling was disabled anyway */
                return;
        }

        /* disable profiling before we make plenty of libc calls */
        gp.state = GMON_PROF_OFF;

        // Delete timer
        sceKernelStopVTimer(gp.timer);
        sceKernelDeleteVTimer(gp.timer);

        if (should_dump) {
                fp = fopen(filename, "wb");

                /* Header uses link-time addresses so psp-gprof can match ELF symbols */
                hdr.lpc = gp.lowpc_link;
                hdr.hpc = gp.highpc_link;
                hdr.ncnt = sizeof(hdr) + (sizeof(unsigned int) * gp.nsamples);
                hdr.version = GMONVERSION;
                hdr.profrate = SAMPLE_FREQ;
                hdr.resv[0] = 0;
                hdr.resv[1] = 0;
                hdr.resv[2] = 0;
                fwrite(&hdr, 1, sizeof(hdr), fp);
                fwrite(gp.samples, gp.nsamples, sizeof(unsigned int), fp);

                /* Arcs already store link-time addresses (converted in __mcount) */
                for (i=0; i<gp.narcs; i++)
                {
                        if (gp.arcs[i].count > 0)
                        {
                                fwrite(gp.arcs + i, sizeof(struct rawarc), 1, fp);
                        }
                }

                fclose(fp);
        }

}

/** Writes gmon.out dump file and stops profiling
    Called from atexit() handler; will dump out a gmon.out file 
    at cwd with all collected information.
*/
__attribute__((__no_instrument_function__, __no_profile_instrument_function__))
void __gprof_cleanup()
{
        gprof_stop("gmon.out", 1);
}

/** Internal C handler for _mcount()
    @param frompc    pc address of caller
    @param selfpc    pc address of current function

    Called from mcount.S to make life a bit easier. __mcount is called
    right before a function starts. GCC generates a tiny stub at the very
    beginning of each compiled routine, which eventually brings the 
    control to here. 
*/
__attribute__((__no_instrument_function__, __no_profile_instrument_function__))
void __mcount(unsigned int frompc, unsigned int selfpc)
{ 
        int e;
        struct rawarc *arc;

        if (initialized == 0)
        {
                initialize();
        }

        if (gp.state != GMON_PROF_ON)
        {
                /* returned off for some reason */
                return;
        }

        /* Mask upper bits to normalize cached/uncached addresses,
           then subtract relocation offset to get link-time addresses. */
        frompc = (frompc & 0x0FFFFFFF) - reloc_offset;
        selfpc = (selfpc & 0x0FFFFFFF) - reloc_offset;

        /* Check if within text section (using link-time addresses) */
        if (frompc >= gp.lowpc_link && frompc < gp.highpc_link)
        {
                gp.pc = selfpc;
                /* Arc index is based on offset within text section */
                e = (frompc - gp.lowpc_link) / gp.hashfraction;
                arc = gp.arcs + e;
                arc->frompc = frompc;
                arc->selfpc = selfpc;
                arc->count++;
        }
}

/** Internal timer handler
*/
__attribute__((__no_instrument_function__, __no_profile_instrument_function__))
static SceUInt timer_handler(SceUID uid, SceKernelSysClock *requested, SceKernelSysClock *actual, void *common)
{
#ifdef DE_PROF_EXITS
        const int d = g_depth;
        const unsigned int fn = d > 0 ? g_stack[(d < STACK_MAX ? d : STACK_MAX) - 1] : (unsigned int)prof_game_code;
        unsigned int pc = (fn & 0x0FFFFFFF) - reloc_offset;
#else
        unsigned int pc = gp.pc;  /* Already converted to link-time address by __mcount */
#endif

        if (gp.state == GMON_PROF_ON)
        {
                /* Check if within text section (using link-time addresses) */
                if (pc >= gp.lowpc_link && pc < gp.highpc_link)
                {
                        /* Sample index is based on offset within text section */
                        int e = (pc - gp.lowpc_link) / gp.hashfraction;
                        gp.samples[e]++;
                }
        }

        return SAMPLE_FREQ;
}

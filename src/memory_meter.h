/* memory_meter.h - free-memory meter (port of the Links PSP port's psp_memory.c: malloc probe on its own thread, one sample every 3 s). */
#ifndef MEMORY_METER_H
#define MEMORY_METER_H
void memory_meter_start(void);    /* once the loader is done: first sample after 2 s, then one every 3 s by start time; each sample is a line in de_log.txt */
void memory_meter_stop(void);
void memory_meter_probe_lock(void);     /* game-thread runtime mallocs (ROM streaming) hold this so a probe never starves them */
void memory_meter_probe_unlock(void);
#endif

/* de_log.h - logging and flight recorder (docs/TRACE.md).
 *  de_log()    one line, always written: file (flushed per line), PSPLINK console, on-screen tail (used by the fatal screen).
 *  de_trace()  hot-path event: ALWAYS goes into the flight recorder ring (last DE_RING_EVENTS events, dumped on a crash / stall / fatal stop),
 *              and is also written live while its category still has budget, then sampled (1 in 256) so a loop never floods the file.
 *              fmt must be a string literal with at most 6 integer conversions; %s only with pointers to static strings.
 * Every line starts with  <seconds.millis> #<global sequence>  so the file, the ring dump and the monitor lines interleave exactly. */
#ifndef DE_LOG_H
#define DE_LOG_H
#include <stdint.h>

typedef enum { LC_MAIN, LC_LOADER, LC_ROM, LC_BIOS, LC_HW, LC_DEV, LC_GPU, LC_DMA, LC_GE, LC_GTE, LC_FAULT, LC_MON, LC_COUNT } LogCat;
#define DE_RING_EVENTS 3072

extern int g_log_on;                                     /* build flag LOG: 1 = all logging on */
void de_log_init(void);                                  /* truncates de_log.txt, opens it, starts timing */
void de_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void de_trace(LogCat cat, const char *fmt, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f);
void de_log_commit(void);                                /* no-op marker: lines are written unbuffered to the fd opened at init; kept at the call sites that mark a report boundary */
void de_log_ring_dump(unsigned max_events, const char *why);   /* newest max_events events, oldest first */
void de_log_set_budget(LogCat cat, uint32_t live_events);
void de_log_unlocked(void);                              /* crash path: stop taking the log lock (the faulting thread may hold it) */
unsigned de_log_tail(char *out, unsigned out_size, unsigned lines);   /* last lines of the log as text, for the fatal screen */
uint32_t de_log_seconds(void);
const char *de_log_cat_name(LogCat cat);
extern volatile uint32_t de_log_count[LC_COUNT];         /* events seen per category (live or not) */

#define DE_STEP(msg) de_log("[step] %s (%s:%d)", msg, __FILE__, __LINE__)
#endif

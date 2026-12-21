/* hwtrap.h - native loads/stores that touch board devices are patched into traps that land in the C device models. */
#ifndef HWTRAP_H
#define HWTRAP_H
#include <stddef.h>
#include <stdint.h>
typedef uint32_t (*HwReadFn)(uint32_t guest_addr, int bytes);
typedef void     (*HwWriteFn)(uint32_t guest_addr, int bytes, uint32_t value);
void hw_register_device(const char *name, uint32_t guest_lo, uint32_t guest_hi, HwReadFn read, HwWriteFn write);   /* [lo, hi) */
void hwtrap_set_windows(uint32_t dev_host, uint32_t datarom_host, uint32_t flash_host);   /* host windows -> guest 0x1fa00000 / 0x1f000000 (the scratchpad is fixed) */
int  hwtrap_install(uint8_t *image, size_t len, uint32_t win_base, uint32_t ram_base);   /* image = the relocated ROM-window mirror */   /* patch every image_hw_sites[] entry; 0 = ok */
void     hw_last_summary(char *out, size_t n);     /* monitor: last device access */
uint32_t hw_repeat_count(void);             /* monitor: length of the current run of identical accesses (a polling loop) */
int      hwtrap_hot_sites(char *out, size_t cap, unsigned frames);   /* perf: top trapped sites, entries per frame since the last call */
extern const uint32_t image_hw_sites[];
extern const uint32_t image_hw_site_count;
#endif

/* devices.h - System 11 board devices behind the device windows (see reloc_apply.h: RK_LUI_DEV).  The game's own loads and stores
 * reach the windows directly; the functions here are the host side that reads or reacts to them. */
#ifndef DEVICES_H
#define DEVICES_H
#include <stdint.h>
volatile void *device_shared_ptr(void);                 /* host address of guest 0x1fa04000 (uncached: the sound ME reads it) */
uint32_t device_shared_read16(uint32_t guest);          /* shared RAM with the sound CPU (guest 0x1fa04000..0x1fa0ffff) */
void     device_shared_write16(uint32_t guest, uint32_t v);
uint8_t  device_post_code(void);               /* last diagnostic code the game wrote to the POST port (guest 0x1f802041) */
uint32_t device_memctrl_reg(uint32_t offset);  /* memory-control register image, offset 0x1008 / 0x100c / 0x1010 / 0x1060 from guest 0x1f800000 */
void     devices_log_state(void);              /* POST code and memory-control registers to the log (boot diagnostics) */
void     devices_init(uint32_t dev_host);      /* register sharedram / rombank / keycus with the hardware-access traps; dev_host = host address of guest 0x1fa00000 */
void     guest_vsync_wait(int target, unsigned shift);   /* native replacement of the game's VSync spin loop (guest 0x8007cdf4) */
uint32_t guest_get_rcnt(uint32_t counter);       /* native GetRCnt (guest 0x8007da8c): elapsed counter value, 16 bit */
uint32_t guest_reset_rcnt(uint32_t counter);     /* native ResetRCnt (guest 0x8007db28) */
void     devices_skip_time(uint32_t us);       /* move the root counters on: time the game did not run */
void     devices_irq_poll(void);               /* deliver a pending vblank interrupt to the game's own libapi dispatcher (game thread, from the hardware-access trap) */
int      devices_in_irq(void);                 /* 1 while the game's interrupt dispatcher is running (its ReturnFromException is then a no-op) */
#endif

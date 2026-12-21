/* gte_fast.h - GTE commands that run directly on the VFPU-resident register file (no register sync, lean trampoline). */
#ifndef GTE_FAST_H
#define GTE_FAST_H
#include <stdint.h>
int  gte_fast_handles(uint32_t ins);      /* load time: 1 if this cop2 command word is implemented by gte_fast_command */
void gte_fast_command(uint32_t ins);      /* called by gte_fast_trampoline (guest_call.S); compiled with the guest's scratch registers fixed */
#endif

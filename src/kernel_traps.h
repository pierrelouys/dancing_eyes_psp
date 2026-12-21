#ifndef KERNEL_TRAPS_H
#define KERNEL_TRAPS_H
#include <stddef.h>
#include <stdint.h>
int kernel_traps_install(uint8_t *image, size_t len);   /* 0 = ok; patches the relocated ROM-window mirror in place */
#endif

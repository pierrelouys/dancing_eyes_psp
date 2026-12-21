/* loader.h - brings the original R3000 game image into PSP memory so it can run natively (docs/LOADER.md). */
#ifndef LOADER_H
#define LOADER_H
#include <stdint.h>
#include "reloc_apply.h"

typedef struct {
    uint8_t  *ram;            /* guest RAM, guest 0x80000000..0x803fffff (4 MiB), 64 KiB aligned */
    uint8_t  *win;            /* program-ROM window mirror: image offset 0 = ROM 0x20000 = guest 0x1fc20000; relocated */
    uint8_t  *dev;            /* 4 device windows 64 KiB each: guest 0x1fa00000 (sysio+shared RAM), 0x1fa10000 (control), 0x1fa20000 (key chip), 0x1fa30000 (EEPROM) */
    uint8_t  *flash;          /* flash-ROM window, guest 0x1fe00000.. (2 MiB, resident) */
    uint8_t  *datarom;        /* data-ROM window pages, guest 0x1f000000.. (filled by the rombank device) */
    uint32_t  win_size;       /* bytes of the mirror (covers everything the crt0 copy loop reads) */
    uint32_t  boot_entry;     /* host address of the Sony crt0 entry (image offset 0x38, runs in place in the mirror) */
    uint32_t  guest_gp;       /* gp the kernel hands to the game (guest 0xa0012ff0) */
} GuestMap;

int              loader_load(void);        /* 0 = ok; text of a failure in loader_error() */
const char      *loader_error(void);
const GuestMap  *loader_map(void);         /* valid after loader_load() */
uint32_t         loader_guest_to_host(uint32_t guest);   /* guest RAM/scratch address -> host address (0 = not RAM) */
int              loader_run_boot(void);    /* enters the crt0; returns only if the game returns */
#endif

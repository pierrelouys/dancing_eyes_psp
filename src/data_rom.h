/* data_rom.h - the System 11 banked data ROM (dc1rom0-3, 16 MiB) seen through the guest window 0x1f000000..0x1f7fffff.
 * The board has eight 1 MiB banks; the game picks which of the sixteen 1 MiB ROM entries each bank shows by writing the bank
 * registers 0x1fa10020..0x1fa1002e.  The window is NOT resident: only the directory pages (0x1f000000 and 0x1f150000, 64 KiB each) are memory.
 * is memory.  Everything else is streamed from the ROM zip by the native LZ decompressor (guest 0x8001961c, data_rom.c). */
#ifndef DATA_ROM_H
#define DATA_ROM_H
#include <stdint.h>
#define DATA_ROM_SLOTS      8u
#define DATA_ROM_SLOT_SIZE  0x100000u
void data_rom_init(uint8_t *window);                         /* window = host address of guest 0x1f000000 (64 KiB of backing) */
int  data_rom_select(unsigned slot, uint32_t reg_value);     /* bank register `slot` := reg_value; 0 = ok, <0 = the zip could not be read */
uint8_t *guest_lz_decompress(const uint8_t *src, uint8_t *dst);   /* guest 0x8001961c: the game's LZ unpacker; returns the end of the output */
#endif

/* databank_test.c - host check of src/data_rom.c + rom_read_range: select entries, dump the window slot to a file.
 * usage: databank_test ROM.zip SLOT:VALUE... OUT.bin   (the slots are dumped in order, 1 MiB each) */
#include <stdio.h>
#include <stdlib.h>
#include "rom.h"
#include "data_rom.h"
void de_log(const char *f, ...) { (void)f; }
int main(int argc, char **argv)
{
    if (argc < 4 || rom_open(argv[1])) { fprintf(stderr, "open: %s\n", argc < 4 ? "usage" : rom_error()); return 2; }
    uint8_t *win = calloc(DATA_ROM_SLOTS, DATA_ROM_SLOT_SIZE); data_rom_init(win);
    FILE *o = fopen(argv[argc - 1], "wb");
    for (int i = 2; i < argc - 1; i++) {
        unsigned slot, val; if (sscanf(argv[i], "%u:%x", &slot, &val) != 2) return 2;
        if (data_rom_select(slot, val)) { fprintf(stderr, "select: %s\n", rom_error()); return 1; }
        fwrite(win + slot * DATA_ROM_SLOT_SIZE, 1, DATA_ROM_SLOT_SIZE, o);
    }
    fclose(o); return 0;
}

/* progread_test.c - rom_read_pair_range (streamed program ROM) must equal rom_read_pair (whole-ROM interleave) from byte 0x20000. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rom.h"
void de_log(const char *f, ...) { (void)f; }
void memory_meter_probe_lock(void) {}
void memory_meter_probe_unlock(void) {}
int main(int argc, char **argv)
{
    if (argc < 2 || rom_open(argv[1])) return 2;
    size_t len = 0; uint8_t *ref = rom_read_pair("dc1vera.2l", "dc1vera.2j", &len);
    const size_t n = len - 0x20000; uint8_t *got = malloc(n);
    if (!ref || rom_read_pair_range("dc1vera.2l", "dc1vera.2j", 0x20000, n, got)) { fprintf(stderr, "%s\\n", rom_error()); return 1; }
    puts(memcmp(ref + 0x20000, got, n) ? "[progread_test] FAIL" : "[progread_test] OK"); return 0;
}

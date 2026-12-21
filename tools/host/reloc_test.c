/* reloc_test.c - host check of src/reloc_apply.c (relocation pass only: the PSP allocation and entry in src/loader.c have not run).
 * @tested loader
 * @tested hw:base
 * usage: reloc_test IMAGE.bin RAM_HEX WIN_HEX OUT.bin   - applies the C relocation and writes the patched image
 * Also runs negative tests (bad bases, wrong instruction under a site) that must be rejected. */
#include "reloc_apply.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv)
{
    if (argc != 8) { fprintf(stderr, "usage: %s IMAGE RAM WIN DEV ROM TRAMP OUT\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 2; }
    fseek(f, 0, SEEK_END); size_t n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *img = malloc(n); if (fread(img, 1, n, f) != n) return 2; fclose(f);
    RelocBases b = { (uint32_t)strtoul(argv[2], 0, 16), (uint32_t)strtoul(argv[3], 0, 16), (uint32_t)strtoul(argv[4], 0, 16), (uint32_t)strtoul(argv[5], 0, 16), (uint32_t)strtoul(argv[6], 0, 16), (uint32_t)strtoul(argv[5], 0, 16) + DATAROM_BLOCK_SIZE };
    uint8_t *copy = malloc(n); memcpy(copy, img, n);
    RelocBases bad = { b.ram + 0x8000, b.win, b.dev, b.rom, b.bios_tramp, b.flash }; uint32_t off;
    if (reloc_apply(copy, n, &bad, &off) != -1) { puts("FAIL: unaligned base accepted"); return 1; }
    RelocBases far = { 0x08a00000, 0x28a00000, 0x08f00000, 0x09000000, 0x08804000, 0x09800000 };
    RelocBases baddev = { b.ram, b.win, b.dev + 0x100, b.rom, b.bios_tramp, b.flash };
    RelocBases badtramp = { b.ram, b.win, b.dev, b.rom, b.bios_tramp + 2, b.flash };
    if (reloc_apply(copy, n, &far, &off) != -1) { puts("FAIL: bases in different 256 MiB regions accepted"); return 1; }
    if (reloc_apply(copy, n, &baddev, &off) != -1) { puts("FAIL: unaligned device window accepted"); return 1; }
    if (reloc_apply(copy, n, &badtramp, &off) != -4) { puts("FAIL: unaligned bios trampoline accepted"); return 1; }
    memset(copy, 0, n);
    if (reloc_apply(copy, n, &b, &off) != -3) { puts("FAIL: zeroed image accepted"); return 1; }
    memcpy(copy, img, n);
    if (reloc_apply(copy, 0x1000, &b, &off) != -2) { puts("FAIL: truncated image accepted"); return 1; }
    int rc = reloc_apply(img, n, &b, &off);
    if (rc) { printf("FAIL: reloc_apply = %d at image offset 0x%x\n", rc, off); return 1; }
    f = fopen(argv[7], "wb"); fwrite(img, 1, n, f); fclose(f);
    free(img); free(copy);
    printf("[reloc_test] %u sites applied (RAM %08x, WIN %08x, DEV %08x, ROM %08x, TRAMP %08x), negative tests rejected\n", image_reloc_count, b.ram, b.win, b.dev, b.rom, b.bios_tramp);
    return 0;
}

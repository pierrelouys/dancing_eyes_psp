/* romtest.c - HOST-SIDE TEST TOOL (not part of the PSP build). Runs the engine's real ROM loader (src/rom.c,
 * rom_codec.c, assets.c, dpk.c) on a PC and dumps the resulting image packs, so they can be compared byte for
 * byte with the Python reference (tools/mkpak.py).  usage: romtest ROM.zip OUTDIR */
#include <stdio.h>
#include <stdlib.h>
#include "../../src/assets.h"
static int dump(const char *dir, const char *name, const Dpk *p)
{
    char path[512]; snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb"); if (!f) return -1;
    fwrite(p->data, 1, p->size, f); fclose(f);
    printf("%s: %u images, %zu bytes\n", name, (unsigned)p->count, p->size);
    return 0;
}
int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: romtest ROM.zip OUTDIR\n"); return 2; }
    Dpk ui, ita;
    if (assets_load(argv[1], &ui, &ita)) { fprintf(stderr, "assets_load failed: %s\n", assets_error()); return 1; }
    int rc = dump(argv[2], "UI.DPK", &ui) | dump(argv[2], "ITA.DPK", &ita);
    dpk_free(&ui); dpk_free(&ita);
    return rc ? 1 : 0;
}

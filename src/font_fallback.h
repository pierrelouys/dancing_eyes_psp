/* font_fallback.h - sceLibFont text for when intraFont cannot open its font file. */
#ifndef FONT_FALLBACK_H
#define FONT_FALLBACK_H
#include <stdint.h>

int font_fallback_open(void);                               /* 0 = ready */
void font_fallback_close(void);
float font_fallback_width(const char *utf8, float scale);
void font_fallback_print(float x, float baseline, float scale, uint32_t color, const char *utf8);   /* inside an open GU list */
#endif

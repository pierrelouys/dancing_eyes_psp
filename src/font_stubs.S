/* font_stubs.S - weak sceLibFont imports (attribute 0x4009, -lpspfont has 0x4001): a real PSP loads the game
 * although libfont.prx is not loaded. font_fallback.c calls these on PPSSPP only. */
	.set noreorder
#include "pspimport.s"

	IMPORT_START "sceLibFont",0x40090000
	IMPORT_FUNC "sceLibFont",0x3AEA8CB6,sceFontClose
	IMPORT_FUNC "sceLibFont",0x574B6FBC,sceFontDoneLib
	IMPORT_FUNC "sceLibFont",0x099EF33C,sceFontFindOptimumFont
	IMPORT_FUNC "sceLibFont",0xCA1E6945,sceFontGetCharGlyphImage_Clip
	IMPORT_FUNC "sceLibFont",0xDCC80C2F,sceFontGetCharInfo
	IMPORT_FUNC "sceLibFont",0x67F17ED7,sceFontNewLib
	IMPORT_FUNC "sceLibFont",0xA834319D,sceFontOpen

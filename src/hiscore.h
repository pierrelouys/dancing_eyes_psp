/* hiscore.h - keeps the RANKING table in hiscore.dat next to the game. */
#ifndef HISCORE_H
#define HISCORE_H
void hiscore_vblank(void);   /* game thread, once per delivered vblank: loads the file once the game has built its table, saves later changes */
void hiscore_flush(void);    /* save a pending change now (exit paths) */
#endif

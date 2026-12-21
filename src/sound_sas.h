/* sound_sas.h - the board's sound CPU answered natively: the sequencer in c76_*.c on SAS voices. */
#ifndef SOUND_SAS_H
#define SOUND_SAS_H
int sound_sas_start(void);   /* after loader_load (shared RAM must exist); 0 = ok */
#endif

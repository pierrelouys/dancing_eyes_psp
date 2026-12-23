/* sound.h - the board's sound CPU answered natively (snd_engine.c), on the Media Engine. */
#ifndef SOUND_H
#define SOUND_H
void sound_pause(int on);       /* 1: silence, nothing advances */
void sound_stop_all(void);      /* ends every sequencer track */
int  sound_start(void);         /* after loader_load (shared RAM must exist); 0 = ok */
void sound_suspend(void);       /* power callback: stop the ME before sleep */
void sound_resume(void);
void sound_shutdown(void);      /* before the game exits */
#endif

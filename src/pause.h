/* pause.h - the port's pause menu (the arcade board has none): START during a player's game. */
#ifndef PAUSE_H
#define PAUSE_H
int  pause_request(void);      /* START pressed: 1 = a game is being played, the menu opens at the next present (the press is not the game's) */
void pause_frame(void);        /* game thread, right after each present; runs the menu if one was asked for and returns when it closes */
extern volatile int g_pause_open;
extern volatile int g_exit_to_title;
void pause_reset_to_title(uint32_t task);   /* from guest_call.S sequence_task_hook */
#endif

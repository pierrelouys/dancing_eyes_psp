/* input.h - PSP pad -> the arcade inputs the game reads from the sound CPU's shared-RAM mailbox. */
#ifndef INPUT_H
#define INPUT_H
void input_init(void);
void input_vblank(void);     /* once per display vblank, on the game thread */
void input_resync(void);     /* after something else owned the pad: what is held now is not a new press */
#endif

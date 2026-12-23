/* me_audio.h - runs snd_engine on the Media Engine as one MIST task that loops until told to stop, and writes the audio hardware
 * itself.  me_audio.c is the main-CPU side, me_audio_task.c the ME side. */
#ifndef ME_AUDIO_H
#define ME_AUDIO_H
#include "snd_engine.h"
extern SndMail me_audio_mail;
#define ME_MAIL ((volatile SndMail *)(0x40000000u | (uint32_t)&me_audio_mail))

int  me_audio_start(const uint8_t *sprog, volatile uint16_t *shared, uint8_t *staging);   /* 0 = the ME runs the sound; <0 = not available */
void me_audio_stop(int release);   /* release = give the eDRAM back (0 on exit) */
#endif

/* snd_engine.h - the whole sound board: sequencer (c76_*.c), software mixer and wave cache.  One copy of the code: it runs on the Media
 * Engine (me_audio_task.c), and on the main CPU only if the ME cannot be started (sound.c).  All its state is in one block the caller
 * provides (ME eDRAM).  No syscalls, no libc I/O: the one thing it cannot do is read the ROM file, which it asks for through SndMail. */
#ifndef SND_ENGINE_H
#define SND_ENGINE_H
#include <stddef.h>
#include <stdint.h>

#define SND_RATE         44100u
#define SND_STAGE_BYTES  0x10000u          /* largest single wave */
#define SND_SPROG_BYTES  0x40000u
#define SND_ALIVE        0x5A0D1E01u

/* Words shared with the main CPU: each has one writer.  On the ME path both sides use the uncached alias. */
typedef struct {
    /* main CPU writes */
    uint32_t stop, paused, ack_seq, ack_ok;
    uint32_t sprog, shared, staging, ed_base, cache_bytes;
    /* engine writes */
    uint32_t state, stopped, beat;
    uint32_t req_seq, req_at, req_len;
    uint32_t loads, evictions, rejected, late_frames;
    uint32_t quiet[6];          /* 0xBCC00000 +00/30/40 before and after (me_audio_task.c) */
} __attribute__((aligned(64))) SndMail;

size_t   snd_engine_bytes(uint32_t cache_bytes);    /* size of the block for snd_engine_init (sprog not included) */
/* mem: 64-byte aligned.  pump (may be NULL) is called often enough to keep an output FIFO fed during long work. */
void     snd_engine_init(void *mem, uint32_t cache_bytes, const uint8_t *sprog, volatile SndMail *mail, void (*pump)(void));
uint32_t snd_engine_frame(void);                    /* one stereo sample (left in the low half); advances the sequencer at 120 Hz */
#endif

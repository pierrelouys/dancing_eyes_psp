/* c76.h - native replacement of the board's sound program: reads the game's own sequence data (dc1sprog.6d) and drives up to
 * 32 PCM voices. No M7700 or C352 emulation. Portable C: the platform supplies the shared RAM and the voices.
 * c76_track.c: mailbox + sequencer.  c76_voice.c: per-voice pitch / envelope / pan.  Both run once per 1/120 s in c76_tick(). */
#ifndef C76_H
#define C76_H
#include <stddef.h>
#include <stdint.h>
#define C76_VOICES  32
#define C76_TRACKS  32
#define C76_TICK_HZ 120

typedef struct { uint32_t start, end; int32_t loop; uint8_t flags; } C76Wave;   /* wave ROM byte addresses, end inclusive, loop -1 = one-shot */
#define C76_W_MULAW  0x08
#define C76_W_NOISE  0x10
#define C76_W_PHASE_R 0x80

typedef struct {
    uint16_t (*read16)(uint32_t off);                 /* shared RAM, byte offset from its start (0 = mailbox slot 0) */
    void (*write16)(uint32_t off, uint16_t v);
    void (*voice_start)(int v, const C76Wave *w);     /* (re)start voice v; voice_set follows in the same tick */
    void (*voice_set)(int v, uint32_t freq, int left, int right);   /* source rate = freq * 88200 / 65536; volumes -255..255 */
    void (*voice_stop)(int v);
    int  (*voice_busy)(int v);                        /* 0 once a one-shot sample has played out */
} C76Host;

void c76_init(const uint8_t *sprog /* 256 KB, kept */, const C76Host *host);
void c76_tick(void);

/* ---- shared between the two halves ---- */
typedef struct { uint16_t time, rec, param; uint8_t cls, key; } C76Event;
/* All sequencer state is reached through pointers, so it can live in main RAM (default) or in the Media Engine's eDRAM (me_audio_task.c).
 * The pointers have cache lines of their own: the ME writes them. */
typedef struct { const uint8_t *sprog; C76Host host; uint16_t time; int pan_law; } C76Common;
typedef struct { C76Common *com; void *track; } __attribute__((aligned(64))) C76Ptr;
extern C76Ptr c76_ptr;
#define c76_sprog   (c76_ptr.com->sprog)
#define c76_host    (c76_ptr.com->host)
#define c76_time    (c76_ptr.com->time)
#define c76_pan_law (c76_ptr.com->pan_law)
size_t c76_state_bytes(void);
void c76_state_attach(void *mem);                     /* mem: c76_state_bytes(), 64-byte aligned, zeroed.  Call c76_init() next */
size_t c76_voice_state_bytes(void);
void c76_voice_attach(void *mem);
uint8_t  c76_rd8(uint16_t a);                         /* sound CPU addresses 0x4000..0xbfff */
uint16_t c76_rd16(uint16_t a);
void     c76_wr8(uint16_t a, uint8_t v);
void     c76_wr16(uint16_t a, uint16_t v);
static inline uint8_t  c76_d8(uint16_t o)  { return c76_sprog[0x10000u + o]; }          /* the data bank of the tables */
static inline uint16_t c76_d16(uint16_t o) { return (uint16_t)(c76_d8(o) | c76_d8((uint16_t)(o + 1)) << 8); }
void c76_voice_reset(void);
void c76_voice_event(int v, const C76Event *e);
void c76_voice_drop_events(int v);
void c76_voice_end(int v, int release_flag);          /* the owning track ends */
void c76_voices_tick(void);
#endif

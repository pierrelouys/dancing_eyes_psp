/* c76_track.c - mailbox scan, track scheduler and script interpreter (behaviour of BIOS d62b..e2ae, rewritten in C).
 * State stays at the original addresses (tracks 0x4500+0x50*slot, channels 0x5000+0x100*slot, instruments 0x9000+16*n)
 * because the scripts address it directly. Opcode numbers and operand formats: docs/C76_SCRIPT_VM.md. */
#include <string.h>
#include "c76.h"
#ifdef C76_TRACE
#include <stdio.h>
#define C76_TRACE_OP(s, bk, y, b, a0, a1, a2, a3, a4, a5) printf("t%u s%d %02x:%04x op %02d (%02x) %02x %02x %02x %02x %02x %02x\n", c76_time / 64, s, bk, y, (b) & 63, b, a0, a1, a2, a3, a4, a5)
#endif

typedef struct {
    C76Common com;
    uint8_t  ram[0x8000];                              /* 0x4000..0xbfff; mailbox and parameter words live in shared RAM instead */
    uint8_t  owner[C76_TRACKS];
    uint8_t  prio[C76_VOICES][C76_TRACKS], prio_ch[C76_VOICES][C76_TRACKS];
    uint16_t voice_owner[C76_VOICES];                  /* channel address that currently plays on the voice */
    uint16_t seen[C76_TRACKS];
    uint16_t rng;
    uint8_t  flags;                                    /* bit 0 carry, bit 7 negative: last arithmetic op */
} __attribute__((aligned(64))) TrackState;

static TrackState g_main_state = { .rng = 0x5555 };
C76Ptr c76_ptr = { &g_main_state.com, &g_main_state };
#define TS            ((TrackState *)c76_ptr.track)
#define g_ram         (TS->ram)
#define g_owner       (TS->owner)
#define g_prio        (TS->prio)
#define g_prio_ch     (TS->prio_ch)
#define g_voice_owner (TS->voice_owner)
#define g_seen        (TS->seen)
#define g_rng         (TS->rng)
#define g_flags       (TS->flags)

size_t c76_state_bytes(void) { return sizeof(TrackState) + c76_voice_state_bytes(); }
void c76_state_attach(void *mem)
{
    TrackState *t = (TrackState *)mem;
    t->rng = 0x5555;
    c76_ptr.com = &t->com; c76_ptr.track = t;
    c76_voice_attach(t + 1);
}

#define IS_SHARED(a) ((a) >= 0x4000u && (a) < 0x4500u)

uint8_t c76_rd8(uint16_t a)
{
    if (IS_SHARED(a)) return (uint8_t)(c76_host.read16((a - 0x4000u) & ~1u) >> ((a & 1) * 8));
    return (a >= 0x4000u && a < 0xc000u) ? g_ram[a - 0x4000u] : 0;
}
void c76_wr8(uint16_t a, uint8_t v)
{
    if (IS_SHARED(a)) {
        const uint32_t off = (a - 0x4000u) & ~1u;
        const uint16_t w = c76_host.read16(off);
        c76_host.write16(off, (a & 1) ? (uint16_t)((w & 0x00ff) | v << 8) : (uint16_t)((w & 0xff00) | v));
    } else if (a >= 0x4000u && a < 0xc000u) g_ram[a - 0x4000u] = v;
}
uint16_t c76_rd16(uint16_t a) { return (uint16_t)(c76_rd8(a) | c76_rd8((uint16_t)(a + 1)) << 8); }
void c76_wr16(uint16_t a, uint16_t v)
{
    if (IS_SHARED(a) && !(a & 1)) { c76_host.write16(a - 0x4000u, v); return; }
    c76_wr8(a, (uint8_t)v); c76_wr8((uint16_t)(a + 1), (uint8_t)(v >> 8));
}
#define VAR(n) ((uint16_t)(0x4100u + 2u * (n)))

void c76_init(const uint8_t *sprog, const C76Host *host)
{
    c76_sprog = sprog; c76_host = *host; c76_time = 0; c76_pan_law = 0;
    memset(g_ram, 0, sizeof g_ram); memset(g_prio, 0, sizeof g_prio); memset(g_voice_owner, 0, sizeof g_voice_owner);
    memset(g_seen, 0, sizeof g_seen);
    c76_voice_reset();
}

/* ---- voice ownership: the track with the highest priority gets the voice ---- */
static void assign_voice(int v)
{
    int best = 0, slot = 0;
    for (int s = 0; s < C76_TRACKS; s++) if (g_prio[v][s] > best) { best = g_prio[v][s]; slot = s; }
    if (!best) { g_voice_owner[v] = 0; return; }
    const uint16_t ch = (uint16_t)(0x5000 + 0x100 * slot + 0x20 * g_prio_ch[v][slot]);
    if (g_voice_owner[v] && g_voice_owner[v] != ch) c76_wr8((uint16_t)(g_voice_owner[v] + 0x13), 0);
    g_voice_owner[v] = ch;
    c76_wr8((uint16_t)(ch + 0x13), 0xff);
}

/* ---- track start / end ---- */
typedef struct { int slot; uint16_t t, c, y; uint8_t bank, raw; } Track;   /* t = track struct, c = channel block, y = script position */

static uint8_t  peek(const Track *k, int i) { return c76_sprog[((uint32_t)(k->bank & 3) << 16) | (uint16_t)(k->y + i)]; }
static uint16_t peek16(const Track *k, int i) { return (uint16_t)(peek(k, i) | peek(k, i + 1) << 8); }
static uint8_t  fetch(Track *k) { const uint8_t v = peek(k, 0); k->y++; return v; }
static uint16_t fetch16(Track *k) { const uint16_t v = peek16(k, 0); k->y += 2; return v; }
static void     jump(Track *k, uint16_t y, uint8_t bank) { k->y = y; k->bank = bank; c76_wr8((uint16_t)(k->t + 0x12), bank); }

static void track_end(int slot)
{
    const uint16_t t = (uint16_t)(0x4500 + 0x50 * slot), c = (uint16_t)(0x5000 + 0x100 * slot);
    for (int v = 0; v < C76_VOICES; v++) g_prio[v][slot] = 0;
    for (int i = 0; i < 8; i++) {
        const uint16_t ch = (uint16_t)(c + 0x20 * i);
        if (!c76_rd8((uint16_t)(ch + 0x13))) continue;
        c76_wr8((uint16_t)(ch + 0x13), 0);
        const int v = c76_rd8((uint16_t)(ch + 0x11)) & (C76_VOICES - 1);
        c76_voice_drop_events(v);
        c76_voice_end(v, c76_rd8((uint16_t)(ch + 0x1d)));
        if (g_voice_owner[v] == ch) g_voice_owner[v] = 0;
        assign_voice(v);
    }
    c76_host.write16(2u * slot, (uint16_t)(c76_host.read16(2u * slot) & 0x7fff));
    g_owner[slot] = (uint8_t)slot;
    c76_wr16((uint16_t)(t + 0x0a), 0);
}

static void track_start(int slot, uint16_t word)
{
    const uint16_t t = (uint16_t)(0x4500 + 0x50 * slot), c = (uint16_t)(0x5000 + 0x100 * slot);
    if (c76_rd16((uint16_t)(t + 0x0a)) & 0x8000)                 /* restart: the tracks this one had started end */
        for (int s = 0; s < C76_TRACKS; s++)
            if (s != slot && g_owner[s] == slot && (c76_host.read16(2u * s) & 0xc000)) track_end(s);
    if (!(word & 0x0800)) g_owner[slot] = (uint8_t)slot;
    const uint16_t ack = (uint16_t)((word & 0x3fff) | 0x8000);
    c76_host.write16(2u * slot, ack);
    const uint16_t entry = (uint16_t)(c76_d16(0) + 3u * (word & 0x7ff));
    c76_wr16((uint16_t)(t + 0x10), c76_d16(entry));
    c76_wr8((uint16_t)(t + 0x12), c76_d8((uint16_t)(entry + 2)));
    c76_wr16(t, c76_time);
    static const uint8_t clear[] = { 0x0e, 0x14, 0x16, 0x18, 0x1a };
    for (unsigned i = 0; i < sizeof clear; i++) c76_wr16((uint16_t)(t + clear[i]), 0);
    c76_wr16((uint16_t)(t + 0x0a), ack);
    for (int i = 0; i < 8; i++) c76_wr8((uint16_t)(c + 0x20 * i + 0x13), 0);
    if ((c76_d8((uint16_t)(entry + 2)) & 0xfc) != 0x20) track_end(slot);    /* no script for this command */
}

/* ---- group ops: mask byte (bit 7 = channel 0), field byte (bit 7 = values name variables), [common value if raw bit 6] ---- */
typedef void (*GroupFn)(Track *k, uint16_t addr);
static void group(Track *k, GroupFn fn)
{
    uint8_t mask = fetch(k), field = fetch(k), common = 0;
    const int has_common = k->raw & 0x40;
    if (has_common) common = fetch(k);
    for (uint16_t ch = k->c; mask; mask <<= 1, ch += 0x20) {
        if (!(mask & 0x80)) continue;
        const uint16_t addr = (uint16_t)(ch + (field & 0x7f));
        uint8_t v = has_common ? common : fetch(k);
        if (field & 0x80) v = c76_rd8(VAR(v));
        c76_wr8(addr, v);
        if (fn) fn(k, addr);
    }
}
static void g_type_7f(Track *k, uint16_t a) { (void)k; c76_wr8((uint16_t)(a + 0x0b), 0x7f); }
static void g_type_7e(Track *k, uint16_t a) { (void)k; c76_wr8((uint16_t)(a + 0x0b), 0x7e); }
static void g_type_7d(Track *k, uint16_t a) { (void)k; c76_wr8((uint16_t)(a + 0x0b), 0x7d); }
static void g_type_7c(Track *k, uint16_t a) { (void)k; c76_wr8((uint16_t)(a + 0x0b), 0x7c); }
static void g_type_7b(Track *k, uint16_t a) { (void)k; c76_wr8((uint16_t)(a + 0x0b), 0x7b); }
static void g_retrigger(Track *k, uint16_t a) { (void)k; const uint16_t b = a & 0xfff0; c76_wr16(b, (uint16_t)(c76_rd16(b) | 0x8000)); }
static void g_wave_ptr(Track *k, uint16_t a)
{
    (void)k;
    const uint16_t n = c76_rd16(a);
    c76_wr16((uint16_t)(a + 3), n ? (uint16_t)(0x9000 + 16 * (n & 0xff)) : a);
}
/* op 29: reset the channel and request the voice named by channel+0x11 with the given priority */
static void g_alloc(Track *k, uint16_t a)
{
    const uint8_t prio = c76_rd8(a);
    c76_wr8((uint16_t)(a + 0x10), 0);
    for (int i = 0; i < 16; i++) c76_wr8((uint16_t)(a + i), 0);
    for (int i = 0x12; i < 0x18; i++) c76_wr8((uint16_t)(a + i), 0);
    c76_wr16((uint16_t)(a + 0x18), a);
    for (int i = 0x1c; i < 0x20; i++) c76_wr8((uint16_t)(a + i), 0);
    const int v = c76_rd8((uint16_t)(a + 0x11)) & (C76_VOICES - 1);
    g_prio[v][k->slot] = prio;
    g_prio_ch[v][k->slot] = (uint8_t)((a >> 5) & 7);
    assign_voice(v);
}

/* ops 27 / 28: write a wave number with its "force retrigger" bit */
static void group_wave(Track *k, int from_var_word)
{
    uint8_t mask = fetch(k), field = fetch(k), common = 0, common2 = 0;
    const int has_common = k->raw & 0x40;
    if (has_common) { common = fetch(k); if (!from_var_word) common2 = fetch(k); }
    for (uint16_t ch = k->c; mask; mask <<= 1, ch += 0x20) {
        if (!(mask & 0x80)) continue;
        const uint16_t a = (uint16_t)(ch + (field & 0x7f));
        uint8_t v = has_common ? common : fetch(k);
        if (from_var_word) {                               /* op 28 */
            if (field & 0x80) c76_wr16(a, (uint16_t)(c76_rd16(VAR(v)) | 0x8000));
            else { c76_wr8(a, v); c76_wr8((uint16_t)(a + 1), 0x80); }
        } else {                                           /* op 27 */
            const uint8_t hi = has_common ? common2 : fetch(k);
            c76_wr8(a, (field & 0x80) ? c76_rd8(VAR(v)) : v);
            c76_wr8((uint16_t)(a + 1), (uint8_t)(hi | 0x80));
        }
    }
}

/* ---- ops 30 / 31: variable arithmetic and compare-and-branch ---- */
static uint16_t operand(Track *k, int kind)           /* 0 variable, 1 variable named by a variable, 2 byte, 3 word */
{
    if (kind == 3) return fetch16(k);
    uint8_t n = fetch(k);
    if (kind == 2) return n;
    if (kind == 1) n = c76_rd8(VAR(n));
    return c76_rd16(VAR(n));
}
static void op_arith(Track *k)
{
    const uint8_t b = fetch(k);
    uint8_t dn = fetch(k);
    if (b & 0x40) dn = c76_rd8(VAR(dn));
    const uint16_t src = operand(k, (b >> 4) & 3);
    uint32_t a = c76_rd16(VAR(dn)), r = a;
    int carry = g_flags & 1;
    switch (b & 0x0f) {
    case 0: r = src; break;
    case 1: r = a + src; carry = r > 0xffff; break;
    case 2: r = a - src; carry = a < src; break;
    case 3: r = a * src; carry = (r >> 16) != 0; break;
    case 4: r = src ? a / src : 0xffff; carry = 0; break;
    case 5: r = src ? a % src : 0; carry = 0; break;
    case 6: {
        const uint8_t x = (uint8_t)(g_rng ^ (g_rng >> 8));
        g_rng = (uint16_t)(g_rng << 1 | ((x >> 6) & 1));
        if (!g_rng) g_rng = 1;
        r = src ? g_rng % src : 0; carry = 0; break;
    }
    case 7: r = a & src; break;
    case 8: r = a | src; break;
    case 9: r = a ^ src; break;
    default: return;
    }
    c76_wr16(VAR(dn), (uint16_t)r);
    g_flags = (uint8_t)((carry ? 1 : 0) | (((uint16_t)r & 0x8000) ? 0x80 : 0));
}
static void op_branch(Track *k)
{
    const uint8_t b = fetch(k);
    const uint16_t x = operand(k, (b >> 6) & 3), y = operand(k, (b >> 4) & 3);
    const uint8_t fl = g_flags;
    int taken = 0;
    switch (b & 0x0f) {
    case 0: taken = y == x; break;
    case 1: taken = y != x; break;
    case 2: taken = y <= x; break;
    case 3: taken = y >= x; break;
    case 4: taken = y < x; break;
    case 5: taken = y > x; break;
    case 6: taken = !(fl & 1); break;
    case 7: taken = fl & 1; break;
    case 8: taken = !(fl & 0x80); break;
    case 9: taken = fl & 0x80; break;
    }
    const int o = taken ? 0 : 3;
    jump(k, peek16(k, o), peek(k, o + 2));
}

/* ---- note on ---- */
static void note_on(Track *k, uint16_t ch, uint8_t key, int cls, int key_is_var)
{
    if (!c76_rd8((uint16_t)(ch + 0x13))) return;       /* this channel does not own its voice */
    if (key_is_var) key = c76_rd8(VAR(key));
    const uint8_t program = c76_rd8((uint16_t)(ch + 0x10));
    if (program) {                                     /* key map: up to 8 {instrument, key limit} pairs */
        uint16_t p = (uint16_t)(c76_d16(12) + 16u * (program - 1) + 1);
        if (key == 0xff) p = (uint16_t)(p + 0x0e);
        else for (int i = 0; i < 7 && key >= c76_d8((uint16_t)(p + 1)); i++) p += 2;
        const uint8_t n = c76_d8(p);
        c76_wr16((uint16_t)(ch + 0x18), n ? (uint16_t)(0x9000 + 16 * n) : ch);
    }
    if (cls == 2) c76_wr8((uint16_t)(ch + 0x08), key);
    C76Event e;
    e.cls = (uint8_t)cls; e.key = key;
    const uint8_t tie = c76_rd8((uint16_t)(ch + 0x12));
    if (tie) { c76_wr8((uint16_t)(ch + 0x12), (uint8_t)(tie - 1)); e.cls |= 0x80; }
    e.rec = c76_rd16((uint16_t)(ch + 0x18));
    const uint8_t var = c76_rd8((uint16_t)(ch + 0x1c));
    e.param = var ? VAR(var) : (uint16_t)(k->t + 0x20);
    e.time = (uint16_t)(c76_rd16(k->t) + 0x40 * c76_rd8((uint16_t)(ch + 0x08)));
    c76_voice_event(c76_rd8((uint16_t)(ch + 0x11)) & (C76_VOICES - 1), &e);
}
static int op_note(Track *k, int cls, int key_is_var)   /* returns 1 when the track yields */
{
    uint8_t mask = fetch(k), common = 0;
    const uint8_t first = mask;
    const int has_common = k->raw & 0x40;
    if (has_common) common = fetch(k);
    if (c76_rd8((uint16_t)(k->t + 0x17)) & 0x80) {     /* muted: consume the keys */
        for (; mask; mask <<= 1) if ((mask & 0x80) && !has_common) k->y++;
        return 0;
    }
    for (uint16_t ch = k->c; ; ch += 0x20) {
        c76_wr8((uint16_t)(ch + 0x1b), mask);
        const int sel = mask & 0x80;
        mask <<= 1;
        if (sel) {
            const uint8_t key = has_common ? common : fetch(k);
            c76_wr8((uint16_t)(ch + 0x1a), key);
            note_on(k, ch, key, cls, key_is_var);
        }
        if (!mask) break;
    }
    mask = (uint8_t)~first;                            /* channels linked to a selected one repeat its note */
    for (uint16_t ch = k->c; mask; mask <<= 1, ch += 0x20) {
        const uint8_t link = c76_rd8((uint16_t)(ch + 0x14));
        if (!(mask & 0x80) || !link) continue;
        const uint16_t src = (uint16_t)(k->c + 0x20 * ((link - 1) & 7));
        if (c76_rd8((uint16_t)(src + 0x1b)) & 0x80) note_on(k, ch, c76_rd8((uint16_t)(src + 0x1a)), cls, key_is_var);
    }
    if (c76_rd8((uint16_t)(k->t + 0x17))) return 0;
    const uint8_t chord = c76_rd8((uint16_t)(k->t + 0x13));
    if (chord) { c76_wr8((uint16_t)(k->t + 0x13), (uint8_t)(chord - 1)); return 0; }
    return 1;
}

/* two loop kinds: op 18 repeats until the count runs out, op 19 leaves the loop on the count-th pass */
static void op_loop(Track *k, int exit_kind)
{
    const uint16_t depth_at = (uint16_t)(k->t + (exit_kind ? 0x16 : 0x15));
    const uint16_t base = (uint16_t)(k->t + (exit_kind ? 0x44 : 0x34));
    uint8_t depth = c76_rd8(depth_at) & 3;
    const uint16_t e = (uint16_t)(base + 4 * (depth ? depth - 1 : 0));
    const int same = depth && c76_rd16((uint16_t)(e + 2)) == k->y && c76_rd8((uint16_t)(e + 1)) == k->bank;
    uint8_t count;
    if (same) { count = (uint8_t)(c76_rd8(e) - 1); c76_wr8(e, count); }
    else {
        const uint16_t n = (uint16_t)(base + 4 * depth);
        count = peek(k, 0);
        c76_wr8(n, count); c76_wr8((uint16_t)(n + 1), k->bank); c76_wr16((uint16_t)(n + 2), k->y);
        c76_wr8(depth_at, (uint8_t)(depth + 1));
    }
    const int done = same && !count;
    if (done) c76_wr8(depth_at, (uint8_t)(depth - 1));
    if (exit_kind ? done : !done) jump(k, peek16(k, 1), peek(k, 3));
    else k->y += 4;
}

static void t_store(Track *k)
{
    const uint8_t off = fetch(k), v = fetch(k);
    c76_wr8((uint16_t)(k->t + (off & 0x7f)), (off & 0x80) ? c76_rd8(VAR(v)) : v);
}
static void reg_block(Track *k, uint16_t dst)          /* ops 24 / 25: 16-bit mask, bit 15 = word at +0, then one bit per byte */
{
    uint16_t mask = fetch16(k);
    if (mask & 0x8000) c76_wr16(dst, fetch16(k));
    dst += 2;
    for (mask <<= 1; mask; mask <<= 1, dst++) if (mask & 0x8000) c76_wr8(dst, fetch(k));
}
static void start_child(Track *k, uint8_t slot, uint16_t cmd)
{
    slot &= C76_TRACKS - 1;
    c76_host.write16(2u * slot, (uint16_t)((cmd & 0x7ff) | 0x4800));
    g_owner[slot] = (uint8_t)k->slot;
}

/* run one opcode; returns 0 to continue, 1 to yield until the next step, 2 when the track has ended */
static int execute(Track *k, int op)
{
    switch (op) {
    case 1: { const uint16_t a = fetch16(k); c76_wr8(a, fetch(k)); break; }
    case 2: { const uint16_t a = fetch16(k); c76_wr16(a, fetch16(k)); break; }
    case 3: t_store(k); break;
    case 4: group(k, 0); break;
    case 6: c76_wr8((uint16_t)(k->t + 0x1b), 0); t_store(k); break;
    case 7: t_store(k); break;
    case 8: group(k, g_type_7f); break;
    case 9: c76_wr8((uint16_t)(k->t + 0x1b), 0xff); c76_wr16((uint16_t)(k->t + 0x1c), VAR(fetch(k))); break;
    case 10: c76_wr16((uint16_t)(k->t + 0x1e), VAR(fetch(k))); break;
    case 11: {
        c76_wr8((uint16_t)(k->t + 0x09), fetch(k)); c76_wr8((uint16_t)(k->t + 0x08), 0);
        c76_wr8((uint16_t)(k->t + 0x0c), (uint8_t)((fetch(k) * 0xa4u * 2) >> 8)); c76_wr8((uint16_t)(k->t + 0x0d), 0xff);
        break;
    }
    case 12: {
        const uint8_t n = fetch(k);
        c76_wr8((uint16_t)(k->t + 0x0d), n); c76_wr16((uint16_t)(k->t + 0x02), k->y); c76_wr16((uint16_t)(k->t + 0x04), k->y);
        k->y = (uint16_t)(k->y + n);
        break;
    }
    case 13: { const uint8_t s = fetch(k); start_child(k, s, fetch16(k)); break; }
    case 14: { const uint8_t s = fetch(k); start_child(k, s, c76_rd16(VAR(fetch(k)))); break; }
    case 15: group(k, g_wave_ptr); break;
    case 16: jump(k, peek16(k, 0), peek(k, 2)); break;
    case 17: {
        const uint8_t depth = c76_rd8((uint16_t)(k->t + 0x14));
        const uint16_t s = (uint16_t)(k->t + 0x22 + 3 * (depth % 6));
        c76_wr16(s, (uint16_t)(k->y + 3)); c76_wr8((uint16_t)(s + 2), k->bank);
        c76_wr8((uint16_t)(k->t + 0x14), (uint8_t)(depth + 1));
        jump(k, peek16(k, 0), peek(k, 2));
        break;
    }
    case 18: op_loop(k, 0); break;
    case 19: op_loop(k, 1); break;
    case 20: {
        uint8_t depth = c76_rd8((uint16_t)(k->t + 0x14));
        if (!depth) { track_end(k->slot); return 2; }
        const uint16_t s = (uint16_t)(k->t + 0x22 + 3 * (--depth % 6));
        c76_wr8((uint16_t)(k->t + 0x14), depth);
        jump(k, c76_rd16(s), c76_rd8((uint16_t)(s + 2)));
        break;
    }
    case 21: track_end(k->slot); return 2;
    case 23: { uint8_t b; int n = 0; do b = fetch(k); while ((b & 0x7f) && ++n < 256); break; }   /* text for the debug host */
    case 24: { const uint8_t n = fetch(k); reg_block(k, (uint16_t)(k->c + 0x20 * (uint8_t)(n - 1))); break; }
    case 25: { const uint8_t n = fetch(k); reg_block(k, (uint16_t)(0x9000 + 16 * n)); break; }
    case 26: group(k, g_type_7d); break;
    case 27: group_wave(k, 0); break;
    case 28: group_wave(k, 1); break;
    case 29: group(k, g_alloc); break;
    case 30: op_arith(k); break;
    case 31: op_branch(k); break;
    case 32: case 33: case 34: case 35: case 36: case 37: case 38: case 39:
        return op_note(k, (op - 32) >> 1, op & 1);
    case 40: group(k, g_retrigger); break;
    case 41: group(k, g_type_7e); break;
    case 42: group(k, g_type_7c); break;
    case 43: group(k, g_type_7b); break;
    case 44: c76_pan_law = fetch(k) != 0; break;
    case 45: c76_wr16((uint16_t)(k->t + 0x0c), 0); t_store(k); break;
    default: break;                                    /* 0, 5, 22, 46.. are no-ops */
    }
    return 0;
}

/* the step that follows a wait or a note: update the gain (envelope or ramp) and schedule the next due time */
static void advance_time(Track *k)
{
    const uint16_t t = k->t;
    uint16_t step;
    if (c76_rd8((uint16_t)(t + 0x1b))) step = c76_rd16(c76_rd16((uint16_t)(t + 0x1c)));
    else {
        uint8_t gain = c76_rd8((uint16_t)(t + 0x09)), n = c76_rd8((uint16_t)(t + 0x0d));
        if (n == 0xff) {                               /* exponential ramp of the gain; this tick still uses the old value */
            const uint32_t w = c76_rd16((uint16_t)(t + 0x08)), r = (uint32_t)(c76_rd8((uint16_t)(t + 0x0c)) << 8);
            const uint32_t x = (w * r) >> 15;
            if (x > 0xffff || x < 0x100) { c76_wr8((uint16_t)(t + 0x09), x > 0xffff ? 0xff : 1); c76_wr8((uint16_t)(t + 0x0d), 0); }
            else c76_wr16((uint16_t)(t + 0x08), (uint16_t)x);
        } else if (n) {                                /* byte envelope inside the script, 0xff restarts it */
            uint16_t p = c76_rd16((uint16_t)(t + 0x04));
            const uint32_t bank = (uint32_t)(k->bank & 3) << 16;
            n--;
            uint8_t v = c76_sprog[bank | p];
            if (v == 0xff) { n = 0xfe; p = c76_rd16((uint16_t)(t + 0x02)); v = c76_sprog[bank | p]; }
            c76_wr8((uint16_t)(t + 0x0d), n); c76_wr8((uint16_t)(t + 0x09), v); c76_wr16((uint16_t)(t + 0x04), (uint16_t)(p + 1));
            gain = v;
        }
        step = (uint16_t)(gain * c76_rd8((uint16_t)(t + 0x07)));
    }
    c76_wr16(t, (uint16_t)(c76_rd16(t) + step));
}

static void track_tick(int slot)
{
    Track k;
    k.slot = slot; k.t = (uint16_t)(0x4500 + 0x50 * slot); k.c = (uint16_t)(0x5000 + 0x100 * slot);
    if ((int16_t)(c76_rd16(k.t) - c76_time) > 0) return;
    k.bank = c76_rd8((uint16_t)(k.t + 0x12));
    k.y = c76_rd16((uint16_t)(k.t + 0x10));
    const uint8_t wait = c76_rd8((uint16_t)(k.t + 0x1a));
    if (wait) c76_wr8((uint16_t)(k.t + 0x1a), (uint8_t)(wait - 1));
    else {
        int budget = 1000;                             /* a script that never yields would hang the audio thread */
        for (;;) {
            if (!--budget) { track_end(slot); return; }
            const uint8_t b = fetch(&k);
            if (b & 0x80) { c76_wr8((uint16_t)(k.t + 0x1a), b & 0x7f); break; }
            k.raw = b;
#ifdef C76_TRACE
            C76_TRACE_OP(slot, k.bank, (uint16_t)(k.y - 1), b, peek(&k, 0), peek(&k, 1), peek(&k, 2), peek(&k, 3), peek(&k, 4), peek(&k, 5));
#endif
            const int r = execute(&k, b & 0x3f);
            if (r == 2) return;
            if (r == 1) break;
        }
    }
    advance_time(&k);
    c76_wr16((uint16_t)(k.t + 0x10), k.y);
}

void c76_tick(void)
{
    c76_time = (uint16_t)(c76_time + 0x40);
    for (int slot = 0; slot < C76_TRACKS; slot++) {
        const uint16_t w = c76_host.read16(2u * slot);
        if ((w & 0x6000) && !(w & 0x8000)) {
            if (g_seen[slot] != w) g_seen[slot] = w;   /* the game writes the parameter after the command: wait one tick */
            else if (w & 0x4000) track_start(slot, w);
            else c76_host.write16(2u * slot, (uint16_t)(0x8000 | (w & 0x7ff)));
        } else g_seen[slot] = 0;
        const uint16_t t = (uint16_t)(0x4500 + 0x50 * slot);
        if (!(c76_rd16((uint16_t)(t + 0x0a)) & 0x8000)) continue;
        const uint16_t owner = c76_host.read16(2u * g_owner[slot]);
        c76_wr16((uint16_t)(t + 0x0a), owner);
        if (owner & 0x8000) track_tick(slot);
        else if (!(owner & 0x4000)) track_end(slot);
        else c76_wr16((uint16_t)(t + 0x0a), 0x8000);
    }
    c76_voices_tick();
}

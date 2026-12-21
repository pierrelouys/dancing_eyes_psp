#!/usr/bin/env python3
"""Export the 18 samples of the sound table (dc1sprog.6d 0x11c96) from dc1wave.8k as WAVs, once as signed-linear and once as
C352 mu-law, so the encoding can be judged by ear.  usage: dump_wave_samples.py <rom dir> <out dir>"""
import struct, sys, os, wave

TABLE_OFF, RECORD = 0x11c96, 10

def mulaw_table():
    tab, step = [], 0
    for i in range(128):
        tab.append(step << 5)
        step += 1 if i < 16 else 2 if i < 24 else 4 if i < 48 else 8 if i < 100 else 16
    return tab + [(~tab[i - 128]) & 0xffe0 for i in range(128, 256)]

def write_wav(path, rate, pcm):
    with wave.open(path, 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(rate)
        w.writeframes(b''.join(struct.pack('<h', max(-32768, min(32767, v))) for v in pcm))

def main(rom_dir, out_dir):
    prog = open(os.path.join(rom_dir, 'dc1sprog.6d'), 'rb').read()
    wav = open(os.path.join(rom_dir, 'dc1wave.8k'), 'rb').read()
    mu = [v - 65536 if v >= 32768 else v for v in mulaw_table()]
    os.makedirs(out_dir, exist_ok=True)
    for i in range(64):
        freq, bank, flags, start, end = struct.unpack_from('<HHHHH', prog, TABLE_OFF + i * RECORD)
        if not freq: break
        bank &= 0x7f
        first, last = (bank << 16) | start, ((bank + (end < start)) << 16) | end
        data = wav[first:last + 1]
        rate = 88200 * freq // 65536
        base = os.path.join(out_dir, 'sample%02d_%06x_flags%02x' % (i, first, flags))
        write_wav(base + '_linear.wav', rate, [(b - 256 if b > 127 else b) << 8 for b in data])
        write_wav(base + '_mulaw.wav', rate, [mu[b] for b in data])
        print('%2d %06x-%06x %6d bytes %5d Hz flags %02x' % (i, first, last, len(data), rate, flags))

if __name__ == '__main__':
    main(*sys.argv[1:3])

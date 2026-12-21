# ROM inventory (WIP)
| file | size | H | notes |
|---|---|---|---|
| dc1rom0l/0u | 2MB each | 7.45 | LE16 word streams, u side small monotonic values (index/pointer table?) |
| dc1rom1l/1u | 2MB | 6.78 | looks compressed / image-like runs (99 99 9c fc dd ...) |
| dc1rom2l/2u | 2MB | 7.0 | table-like start like rom0 |
| dc1rom3l/3u | 2MB | 7.2 | high entropy |
| dc1sprog.6d | 256KB | 5.6 | sub-CPU program, FFFF padding, vectors at start |
| dc1wave.8k | 4MB | 7.18 | PCM sample ROM |
| dc1vera.2f/2k | 1MB | 3.77 | structured, mostly FF; small LE16 values |
| dc2verb.2j/2l | 1MB | 5.2-5.6 | structured |
Next: pair u/l halves, find table formats, locate frame/image streams.

## UPDATE: hardware identified = Namco System 11 (PSX GPU/GTE, R3000A)
- dc2verb.2l(even bytes)+2j(odd bytes) -> verb.bin: valid MIPS at 0xBFC00000: lui/ori/sw to 0x1F801010; j 0xBFC00188 at +0x70
- dc1vera.2k+2f interleaved: LE32 ascending values (0x31,0xc8,0x8108,0xc148,0x10188..) -> offset table, ~43*4KB of data then 0xFF
- dc1rom0-3 u/l = 16MB data ROMs (graphics/etc, loaded via boot code)
- dc1sprog.6d = sound-CPU program; dc1wave.8k = C352 PCM

## Program ROM map (verb.bin, 2MB)
- 0x00000-0x1ffff: Sony COH-100 BIOS/kernel ("PS-X Realtime Kernel 2.5", boot at 0xBFC00000)
- 0x20000: game header (entry ptr 0x1FC20038, 'Lisenced by Sony...' sig); code 0x20038-~0x96000
- ~0x96000-0xc7000: game strings/data (test menu, credits, 41 stage names SAILOR BLOUSE..SNOWMAN, ranking, coin opts)
- ~0x100000-0x1bffff: resource blobs named *.rsf (chr_MY_A_01.rsf, chr_TEKI_*, MAP_*, SC31_*, ...)

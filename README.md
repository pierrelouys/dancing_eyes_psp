# Dancing Eyes PSP

Native PSP engine for Namco's Dancing Eyes (System 11). The only target is the **Japan** version.

## ROM sets tried

| Set | Source | Zip as tried | Result |
|---|---|---|---|
| `danceyes` (Japan) | MAME 0.289 | 14 chips, stored uncompressed | used for development |
| `danceyesj` - DANCING EYES [JAPAN] (CLONE) | MAME 0.139u1 | 17 members, deflate-compressed | ran (renamed to danceyes.zip) with frequent audio stutter; the loader change for it is not yet retested |

Chips the game needs, identical in both sets:

| Chip | Size (bytes) | CRC-32 |
|---|---|---|
| dc1rom0l.ic5 | 2097152 | 8b5b4b13 |
| dc1rom0u.ic6 | 2097152 | 93ca9bd0 |
| dc1rom1l.ic3 | 2097152 | 380e0282 |
| dc1rom1u.ic8 | 2097152 | 47d966a7 |
| dc1rom2l.ic4 | 2097152 | 8f130220 |
| dc1rom2u.ic7 | 2097152 | 24514dc6 |
| dc1rom3l.ic1 | 2097152 | a76bcd4c |
| dc1rom3u.ic9 | 2097152 | 1405d123 |
| dc1sprog.6d | 262144 | 96cd7788 |
| dc1wave.8k | 4194304 | 8ba0f6a7 |
| dc1vera.2f | 1048576 | 25a2f06f |
| dc1vera.2j | 1048576 | 28e4cb3d |
| dc1vera.2k | 1048576 | bdd9484e |
| dc1vera.2l | 1048576 | b164ad67 |

The 0.139u1 zip also holds `c76.bin` (399faac7), `dc3verc.2j` (02fc2415) and `dc3verc.2l` (a7a00bc6); the game does not use them.

US / World program ROMs (`dc3*`) are not supported: the program patches are made from the Japan program.

## Installing

Copy `EBOOT.PBP` and your ROM zip(s) into one folder. Zip names do not matter; merged, split and non-merged sets work, as long as the
chips above are present. Compressed chips are unpacked to `romcache/` on the first start (needs up to 24 MB free). Zips with
stored (uncompressed) members are read in place and need no cache.

Build: `./build.sh` (see the script for options).

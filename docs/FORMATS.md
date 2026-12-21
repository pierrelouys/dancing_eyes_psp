# Dancing Eyes - decoded formats (WIP)

## Stage file (data ROM, LZ-decompressed, LE)
hdr u32 @0x10 nodeblock size, @0x14 model-archive size, @0x18 CLUT bytes, @0x1c texel bytes,
@0x24 model table offset (=0x30+nodeblock), @0x28 CLUT block offset, @0x2c texel block offset.
- 0x30..: scene/skeleton node records, stride 0x70, 16-byte name (SC01, HARA_N1.., KUMA), 3x3 matrix (0x1000=1.0) + translation. (not yet fully decoded)
- model table: u32 ?, u32 count, u32 offs[count] (relative to table); each sub-file = 16-byte name + model.
- CLUT block: N x 256 x RGB555 (stage 0: 44 palettes).
- texel block: 8bpp indexed, rows of 256 bytes (stage 0: 1792 rows). Viewed OK with CLUT 0/1/5.

## .rsf model (sub-file)
0x10 u16 ?, u16 nprim | 0x14 u16 nvtx, u16 nnrm | 0x18 u16 n2, u16 n3 (== nvtx, nnrm)
0x1c..0x28 four SELF-RELATIVE u32 offsets: A (verts), B (normals), C, D (per-vertex u16 tables, e.g. bone/weight)
0x3c box of 8 verts; prim records from 0x7c, 0x28 bytes each, count nprim, ends at A.
A: nvtx*(s16 x,y,z,pad)   B: nnrm*(s16 nx,ny,nz,pad, u8 r,g,b,pad) 4096=1.0
prim: u32 type(0..7); u8 pos[4] @+4; u8 nrm[4] @+8; 8 bytes @+12 (UV pairs on textured types); 4x RGBA @+20; u32 @+36.
types: 2 textured tri, 3 untextured tri, 6 textured quad, 7 untextured quad (inferred); 0,1,5 = single-sprite quads (BAKU/ITEM/CHIRI).
Triangles store the first index repeated (a,b,c,a).

## Program-ROM archives (verb+0x100000 dir, 16 LZ files) - same container as stage files
0 = "chr" (all character models, 147 subfiles, 0xa400 B CLUTs, 0x10150 B texels), 1..13 = ITA_<stage> (one 256x256 8bpp texture each: texel block = 12-byte header + 65536 px, picture occupies 144x192 top-left; CLUT 256 x RGB555), 14 = SC31 (399668 B), 15 = MAP.
ITA_* are stage-select portraits.

## Open questions
- texel block header (arc0: u32 0x52, 1, 0x3000, then u16 pairs like 0xe02c/0xe028): likely per-texture rect/CLUT list -> binding of textured prims to texture+CLUT not yet decoded.
- node table (0x30..) stride 0x70: name, parent, 3x3 matrix, translation (skeleton); animation data not located yet.
- start screen / intro cinematic assets not located yet (strings: TITLE, DEMO PLAY, LOGO DESIGN, "1996 NAMCO LTD.").


## chr texture page (arc00) - DECODED (session 5)
- chr archive texels are NOT character skins: 4bpp, LOW nibble first, 512 px wide x ~255 rows = HUD/effect sheet (score digits, TIME/STOP/SPEED/WIDE ATTACK/PARALYZE/DESTROY/X-ATTACK labels, orb letters P X R Y E W D S T M, burst/arc effects, small character icon).
- texel block = 12-byte hdr (u32 82, 1, 0x3000) + 82 x u32 (low 16 bits look like CBA words: 0xe02c,0xe028,0xc02c,... = y<<6|x/16) = 340 bytes, then pixels. Earlier "8bpp 256 wide" view of this archive was wrong.
- CLUT block = 82 slots x 256 u16, but only entries 0..15 are used: 82 separate 16-colour palettes (recolours: orange/cyan/yellow/pink variants of the same sheet). Palette k = the k-th CBA entry.
- Model prim UV bytes are 0..31 (5-bit, probably x8 texels); the model header fields at 0x2c..0x38 are table sizes, not texture ids. Prim +0x24 is 0 for most prims. Texture/CLUT binding for 3D models still lives elsewhere (stage files use 8bpp 256-wide; see above).
- 0x80022dd0 loop (prim stride 40, count (h-1)*(w-1)*2, scratchpad 0x1f800000 lookups) is a grid-mesh (terrain) lighting pass, not the character renderer.


## Texel block header - DECODED (session 5, from disasm 0x80012fe0 + data check; length matches exactly in arc00/01/14/15 and stage 00)
- texel block = u32 N, u32 M, N x entry(4 bytes), then M pages x 0x10000 bytes. total = 8 + 4N + 0x10000*M.
- entry = {u16 tpage, u8 u0, u8 v0}. N = number of CLUTs: texture entry i uses CLUT slot i (slot = 256 u16; 4bpp entries use only the first 16).
- tpage bit15 set -> 8bpp page (256x256 px); clear -> 4bpp page (512x256 px). Low bits = page index inside the file (game maps it to a VRAM position via table at ROM 0x80084230: x=128*n, y=768 or 512; 4bpp tpages get +64 hw when u bit 0x20 set). u0,v0 = origin of the sub-texture in its page (units not fully pinned: u in 4bpp tpages looks like texel/8 or similar).
- CLUTs are uploaded to VRAM y=768 (0x8007b1b8 LoadClut-like) and a CBA is kept in table 0x8022e1a0; tpage/u0/v0 live in table 0x8022dda0 (4 bytes per texture).
- BINDING IS PER OBJECT INSTANCE, not per prim: instance+0xa0 (u16) = texture index; draw code (0x80013850..0x80013c60, 0x80013fbc..) looks up tpage/u0/v0 (+CBA) by that index and adds instance UV offset bytes (+0x88..0x8f) to prim UVs. Instance +0xa2 holds the 'wanted' texture id set by gameplay code (many sites store it: 0x80030478, 0x80031538, ...).
- Stage 00 pages are 8bpp images ~160x160 px (face parts, ear, hair, clothes, scenery, fruit bowl); see tools/stagetex.py output. Stage-file layout as before: [0x30 nodes][model archive][CLUT][texel block].
- Scene setup fn 0x8001707c: stores hdr+0x24 (model table), +0x28 (CLUT block), +0x2c (texel block) pointers in globals 0x800c9870/9874; 0x800135c0 relocates the model table offsets (self-relative -> absolute).

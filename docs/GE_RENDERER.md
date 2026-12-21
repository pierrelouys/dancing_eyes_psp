# Plan: the whole game rendered natively on the GE
Rule: the game's logic keeps running natively; everything that reaches the GPU is replaced at the CALL level (libgpu entry points and
the primitive builders), never by emulating GP0/GP1/DMA2 words. Slices, in order:
1. **libgpu calls native**: LoadImage, StoreImage, MoveImage, ClearImage, DrawOTag DONE (hooked in kernel_traps.c); next ResetGraph/PutDrawEnv/PutDispEnv/DrawSync/SetDispMask.
   StoreImage 0x80077f74, MoveImage 0x80077fd0, ClearImage 0x80077e8c, then ResetGraph/PutDrawEnv/PutDispEnv/DrawSync/SetDispMask.
2. **DrawOTag native**: walk the ordering table in C and emit GE vertex buffers straight from the primitive structs (tag code byte
   at +7 picks the layout). Removes the GPU/DMA2 device models and ~1,300 trapped accesses per frame.
3. **Texture objects**: resolve (tpage, clut) once per unique pair into a PSP texture (T4/T8 in place + CLUT) when LoadImage
   registers it; a draw binds the object, no per-draw lookups. 15-bit textures: GE-side alpha (no CPU gather).
4. **GE T&L for 3D**: the 66 primitive-builder sites (sb v,7(p): 0x80013xxx, 0x80019fxx, 0x8002xxxx) are replaced by routines that
   send untransformed model vertices to the GE with the model matrix taken from the GTE rotation/translation registers (VFPU);
   the game's per-vertex RTPT/NCLIP loops and OT insertion disappear.
5. DONE: gpu_commands.c / gpu_registers.c deleted. src/gpu_prim.c walks ordering tables and decodes packets in place; the libgpu driver routines (ops table 0x800b8730) are patched at their entries to native C (gpu_libgpu.c), so no guest code touches GP0/GP1/DMA2/DPCR; remaining device pointers (VSync status, DICR) are plain scratchpad words (mkreloc WORD_SCRATCH).

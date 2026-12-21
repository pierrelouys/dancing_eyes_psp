/* guest_call.S - enters native guest (R3000) code from C.
 *   unsigned guest_call(unsigned entry, unsigned guest_gp, unsigned guest_sp)
 * The guest is plain MIPS-I using the o32 calling convention, so a jalr is the whole bridge. Callee-saved registers,
 * gp and ra of the host are saved on the host stack and restored if the guest returns.  guest_sp == 0 keeps the host
 * stack (the crt0 switches to its own stack by itself).  The host sp/gp are also published in guest_host_ctx so that
 * the shim stubs (GTE/BIOS/hardware) can restore them while host C runs on behalf of the guest. */
    .set noreorder
    .set noat
    .text
    .align 2
    .globl guest_call
    .ent guest_call
guest_call:
    addiu   $sp, $sp, -52
    sw      $ra, 48($sp)
    sw      $gp, 44($sp)
    sw      $fp, 40($sp)
    sw      $s7, 36($sp)
    sw      $s6, 32($sp)
    sw      $s5, 28($sp)
    sw      $s4, 24($sp)
    sw      $s3, 20($sp)
    sw      $s2, 16($sp)
    sw      $s1, 12($sp)
    sw      $s0, 8($sp)
    lui     $t0, %hi(guest_host_ctx)
    sw      $sp, %lo(guest_host_ctx)($t0)          /* host sp  */
    sw      $gp, %lo(guest_host_ctx)+4($t0)        /* host gp  */
    move    $t1, $a0
    move    $gp, $a1
    beqz    $a2, 1f
    nop
    move    $sp, $a2
1:  jalr    $t1
    nop
    lui     $t0, %hi(guest_host_ctx)
    lw      $sp, %lo(guest_host_ctx)($t0)
    lw      $gp, %lo(guest_host_ctx)+4($t0)
    lw      $s0, 8($sp)
    lw      $s1, 12($sp)
    lw      $s2, 16($sp)
    lw      $s3, 20($sp)
    lw      $s4, 24($sp)
    lw      $s5, 28($sp)
    lw      $s6, 32($sp)
    lw      $s7, 36($sp)
    lw      $fp, 40($sp)
    lw      $ra, 48($sp)
    jr      $ra
    addiu   $sp, $sp, 52
    .end guest_call

/* bios_trampoline - target of every patched Sony BIOS stub (`j bios_trampoline`; the stub's delay slot has set t1 = function,
 * and its first instruction t2 = table 0xa0/0xb0/0xc0).  Runs host C on behalf of the guest, on the guest stack, then returns
 * straight to the guest caller (the stub was a tail jump, so ra is the guest's return address).
 *   unsigned bios_dispatch(a0, a1, a2, a3, table, function, guest_sp)    a0-a3 untouched, args 5-7 in $8-$10 (EABI) */
    .globl bios_trampoline
    .ent bios_trampoline
bios_trampoline:
    /* A0:13 setjmp needs the guest's callee-saved registers, which C would clobber: save them here and return 0.
     * (longjmp is never imported by the game, so the buffer layout is ours: ra sp fp s0-s7 gp.) */
    li      $v1, 0x13
    bne     $9, $v1, 1f
    li      $v1, 0xa0
    bne     $10, $v1, 1f
    nop
    sw      $31, 0($4)
    sw      $29, 4($4)
    sw      $30, 8($4)
    sw      $16, 12($4)
    sw      $17, 16($4)
    sw      $18, 20($4)
    sw      $19, 24($4)
    sw      $20, 28($4)
    sw      $21, 32($4)
    sw      $22, 36($4)
    sw      $23, 40($4)
    sw      $28, 44($4)
    jr      $31
    move    $2, $0
1:  addiu   $sp, $sp, -48
    sw      $ra, 44($sp)
    sw      $gp, 40($sp)                           /* guest gp */
    /* PSP gcc is EABI: arguments 5..8 travel in $8..$11, not on the stack.  table = t2 ($10), function = t1 ($9, already there). */
    move    $8, $10                                /* a4 = table    */
    addiu   $10, $sp, 48                           /* a6 = guest sp at the call; a5 = function stays in $9 */
    move    $11, $31                               /* a7 = guest return address (the caller of the BIOS function), for the log */
    lui     $v1, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($v1)        /* host gp for the C code */
    jal     bios_dispatch
    nop
    lw      $gp, 40($sp)
    lw      $ra, 44($sp)
    jr      $ra
    addiu   $sp, $sp, 48
    .end bios_trampoline

/* hw_trampoline - entered from a generated site stub with k0 = HwSite*.  Saves the guest registers in a frame, calls
 *   void hw_access(const HwSite *site, uint32_t *regs)       regs[r] = guest register r (regs[29] = guest sp)
 * restores them (loads write regs[rt]) and resumes at site->resume (word 0 of the record). */
    .globl hw_trampoline
    .ent hw_trampoline
hw_trampoline:
    addiu   $sp, $sp, -144
    sw      $1, 20($sp)
    sw      $2, 24($sp)
    sw      $3, 28($sp)
    sw      $4, 32($sp)
    sw      $5, 36($sp)
    sw      $6, 40($sp)
    sw      $7, 44($sp)
    sw      $8, 48($sp)
    sw      $9, 52($sp)
    sw      $10, 56($sp)
    sw      $11, 60($sp)
    sw      $12, 64($sp)
    sw      $13, 68($sp)
    sw      $14, 72($sp)
    sw      $15, 76($sp)
    sw      $16, 80($sp)
    sw      $17, 84($sp)
    sw      $18, 88($sp)
    sw      $19, 92($sp)
    sw      $20, 96($sp)
    sw      $21, 100($sp)
    sw      $22, 104($sp)
    sw      $23, 108($sp)
    sw      $24, 112($sp)
    sw      $25, 116($sp)
    sw      $28, 128($sp)
    sw      $30, 136($sp)
    sw      $31, 140($sp)
    sw      $26, 16+104($sp)
    addiu   $27, $sp, 144
    sw      $27, 16+116($sp)
    lui     $27, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($27)
    move    $4, $26
    jal     hw_access
    addiu   $5, $sp, 16
    lw      $26, 16+104($sp)
    lw      $26, 0($26)
    lw      $1, 20($sp)
    lw      $2, 24($sp)
    lw      $3, 28($sp)
    lw      $4, 32($sp)
    lw      $5, 36($sp)
    lw      $6, 40($sp)
    lw      $7, 44($sp)
    lw      $8, 48($sp)
    lw      $9, 52($sp)
    lw      $10, 56($sp)
    lw      $11, 60($sp)
    lw      $12, 64($sp)
    lw      $13, 68($sp)
    lw      $14, 72($sp)
    lw      $15, 76($sp)
    lw      $16, 80($sp)
    lw      $17, 84($sp)
    lw      $18, 88($sp)
    lw      $19, 92($sp)
    lw      $20, 96($sp)
    lw      $21, 100($sp)
    lw      $22, 104($sp)
    lw      $23, 108($sp)
    lw      $24, 112($sp)
    lw      $25, 116($sp)
    lw      $28, 128($sp)
    lw      $30, 136($sp)
    lw      $31, 140($sp)
    jr      $26
    addiu   $sp, $sp, 144
    .end hw_trampoline
/* gte_fast_trampoline - like hw_trampoline for GTE commands that gte_fast_command runs on the VFPU register file.  gte_fast.c and
 * gte_matrix_vfpu.c are built with every guest scratch register fixed, so only at, a0, ra, k0 and hi/lo need saving.  k0 = HwSite* (ins at +12). */
    .globl gte_fast_trampoline
    .ent gte_fast_trampoline
gte_fast_trampoline:
    addiu   $sp, $sp, -32
    sw      $1, 16($sp)
    sw      $4, 20($sp)
    sw      $31, 24($sp)
    sw      $26, 28($sp)
    mfhi    $1
    sw      $1, 8($sp)
    mflo    $1
    sw      $1, 12($sp)
    jal     gte_fast_command
    lw      $4, 12($26)
    lw      $1, 8($sp)
    mthi    $1
    lw      $1, 12($sp)
    mtlo    $1
    lw      $26, 28($sp)
    lw      $31, 24($sp)
    lw      $4, 20($sp)
    lw      $1, 16($sp)
    lw      $26, 0($26)
    jr      $26
    addiu   $sp, $sp, 32
    .end gte_fast_trampoline
    .data
    .align 2
    .globl guest_host_ctx
guest_host_ctx:
    .word 0, 0

    .text
/* critical_enter / critical_exit - the game's EnterCriticalSection / ExitCriticalSection (the syscall stubs are patched into jumps here).
 * g_irq_masked holds off the vblank interrupt delivery of devices_irq_poll().  Enter returns 1 when interrupts were enabled before. */
    .set noreorder
    .set noat
    .globl critical_enter
    .ent critical_enter
critical_enter:
    lui     $t0, %hi(g_irq_masked)
    lw      $t2, %lo(g_irq_masked)($t0)
    li      $t1, 1
    sw      $t1, %lo(g_irq_masked)($t0)
    jr      $ra
    xori    $v0, $t2, 1
    .end critical_enter
    .globl critical_exit
    .ent critical_exit
critical_exit:
    lui     $t0, %hi(g_irq_masked)
    sw      $zero, %lo(g_irq_masked)($t0)
    jr      $ra
    move    $v0, $zero
    .end critical_exit
    .data
    .align 2
    .globl g_irq_masked
g_irq_masked:
    .word 0

/* vsync_wait_hook - jumped to from the patched entry of the game's VSync wait routine (guest 0x8007cdf4, a0 = target counter,
 * a1 = timeout shift).  Runs guest_vsync_wait() (devices.c) on the guest stack and returns to the routine's caller. */
    .globl vsync_wait_hook
    .ent vsync_wait_hook
vsync_wait_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $v1, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($v1)
    jal     guest_vsync_wait
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end vsync_wait_hook

    .text
/* getrcnt_hook / resetrcnt_hook - jumped to from the patched entries of the game's GetRCnt (0x8007da8c) and ResetRCnt (0x8007db28);
 * a0 = counter number is passed through, v0 is the C result, and control returns to the routine's caller. */
    .globl getrcnt_hook
    .ent getrcnt_hook
getrcnt_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    addiu   $t1, $sp, 16                      /* profiler: the guest sp at the call; the load-meter routine keeps ITS caller's ra at 36(sp) (perf.c) */
    sw      $t1, %lo(g_perf_sp)($t0)
    sw      $gp, 8($sp)
    lui     $v1, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($v1)
    jal     guest_get_rcnt
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end getrcnt_hook
    .globl resetrcnt_hook
    .ent resetrcnt_hook
resetrcnt_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $v1, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($v1)
    jal     guest_reset_rcnt
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end resetrcnt_hook

    .text
/* lz_decompress_hook - jumped to from the patched entry of the game's LZ unpacker (guest 0x8001961c, a0 = source, a1 = destination);
 * runs guest_lz_decompress() (data_rom.c), v0 = end of the output, returns to the routine's caller. */
    .globl lz_decompress_hook
    .ent lz_decompress_hook
lz_decompress_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $v1, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($v1)
    jal     guest_lz_decompress
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end lz_decompress_hook

/* load_image_hook - jumped to from the patched entry of the game's libgpu LoadImage (guest 0x80077f18, a0 = RECT *, a1 = data);
 * runs guest_load_image() (gpu_libgpu.c), v0 = result, returns to LoadImage's caller. */
    .text
    .globl load_image_hook
    .ent load_image_hook
load_image_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $v1, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($v1)
    jal     guest_load_image
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end load_image_hook

    .text
    .globl store_image_hook
    .ent store_image_hook
store_image_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $t0, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($t0)
    jal     guest_store_image
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end store_image_hook

    .text
    .globl clear_image_hook
    .ent clear_image_hook
clear_image_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $t0, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($t0)
    jal     guest_clear_image
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end clear_image_hook

    .text
    .globl move_image_hook
    .ent move_image_hook
move_image_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $t0, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($t0)
    jal     guest_move_image
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end move_image_hook

    .text
    .globl draw_otag_hook
    .ent draw_otag_hook
draw_otag_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $t0, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($t0)
    jal     guest_draw_otag
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end draw_otag_hook

/* draw_env_send_hook - replaces the jalr in the game's libgpu PutDrawEnv that DMA-sends the DR_ENV packet (a1 = packet, one-node ordering table).
 * Walks it natively through draw_otag_hook; returns to PutDrawEnv via ra (set by the patched jal). */
    .text
    .globl draw_env_send_hook
    .ent draw_env_send_hook
draw_env_send_hook:
    j       draw_otag_hook
    move    $a0, $a1
    .end draw_env_send_hook

/* libgpu driver-table entries (guest 0x800b8730..) replaced by native routines: called through jalr with the guest ABI */

    .text
    .globl ops_gpu_cw_hook
    .ent ops_gpu_cw_hook
ops_gpu_cw_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $t0, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($t0)
    jal     guest_ops_gpu_cw
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end ops_gpu_cw_hook

    .text
    .globl ops_send_words_hook
    .ent ops_send_words_hook
ops_send_words_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $t0, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($t0)
    jal     guest_ops_send_words
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end ops_send_words_hook

    .text
    .globl ops_start_otag_hook
    .ent ops_start_otag_hook
ops_start_otag_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $t0, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($t0)
    jal     guest_ops_start_otag
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end ops_start_otag_hook

    .text
    .globl ops_clear_otag_hook
    .ent ops_clear_otag_hook
ops_clear_otag_hook:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $t0, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($t0)
    jal     guest_ops_clear_otag
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end ops_clear_otag_hook

/* libgpu driver entry hooks (see kernel_traps.c): same frame as the hooks above - guest ABI in, host gp for the C routine, guest ABI out */
    .macro GUEST_HOOK name, target
    .text
    .globl \name
    .ent \name
\name:
    addiu   $sp, $sp, -16
    sw      $ra, 12($sp)
    lui     $t0, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t0)        /* profiler: who called this hook (host ra, resolved to a guest address in the report) */
    sw      $gp, 8($sp)
    lui     $t0, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($t0)
    jal     \target
    nop
    lw      $gp, 8($sp)
    lw      $ra, 12($sp)
    jr      $ra
    addiu   $sp, $sp, 16
    .end \name
    .endm
    GUEST_HOOK ops_get_info_hook, guest_ops_get_info
    GUEST_HOOK ops_get_status_hook, guest_ops_get_status
    GUEST_HOOK ops_reset_hook, guest_ops_reset
    GUEST_HOOK ops_sync_hook, guest_ops_sync
    GUEST_HOOK ops_addque_hook, guest_ops_addque
    GUEST_HOOK ops_addque2_hook, guest_ops_addque2
    GUEST_HOOK ops_exeque_hook, guest_ops_exeque

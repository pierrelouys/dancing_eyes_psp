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
/* call_on_stack(sp, fn): run a host C function on another stack */
    .globl call_on_stack
    .ent call_on_stack
call_on_stack:
    move    $t0, $sp
    addiu   $sp, $a0, -64
    sw      $ra, 60($sp)
    sw      $t0, 56($sp)
    jalr    $a1
    nop
    lw      $ra, 60($sp)
    lw      $t0, 56($sp)
    jr      $ra
    move    $sp, $t0
    .end call_on_stack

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
    .globl pacing_wait_hook
    .ent pacing_wait_hook
pacing_wait_hook:                              /* entered by j from the patched loop heads; leaves by jr to the loop exit (g_pacing_exit) */
    addiu   $sp, $sp, -16
    sw      $gp, 8($sp)
    lui     $v1, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($v1)
    jal     guest_wait_pacing
    nop
    lw      $gp, 8($sp)
    addiu   $sp, $sp, 16
    lui     $t0, %hi(g_pacing_exit)
    lw      $t0, %lo(g_pacing_exit)($t0)
    jr      $t0
    nop
    .end pacing_wait_hook
/* pause_game_task_hook - jumped to from the patched entry of the GAME task handler (guest 0x8001c204, a0 = task).  Reports the task to
 * pause.c, runs the two replaced instructions (addiu sp,-112 ; sw s1,100(sp)) and carries on behind them.  t0 is free at a function entry. */
    .globl pause_game_task_hook
    .ent pause_game_task_hook
pause_game_task_hook:
    lui     $t0, %hi(g_pause_game_task)
    sw      $a0, %lo(g_pause_game_task)($t0)
    lui     $t0, %hi(g_game_task_resume)
    lw      $t0, %lo(g_game_task_resume)($t0)
    addiu   $sp, $sp, -112
    jr      $t0
    sw      $s1, 100($sp)
    .end pause_game_task_hook
/* sequence_task_hook - jumped to from the patched entry of the SEQUENCE task handler (guest 0x8005d4d0, a0 = task).  After EXIT GAME it
 * kills the task's children with the game's own routine and resets it to the attract loop; then runs the two replaced instructions
 * (addiu sp,-40 ; sw s0,16(sp)) and carries on behind them. */
    .globl sequence_task_hook
    .ent sequence_task_hook
sequence_task_hook:
    lui     $t0, %hi(g_exit_to_title)
    lw      $t0, %lo(g_exit_to_title)($t0)
    nop
    beqz    $t0, 1f
    nop
    addiu   $sp, $sp, -32
    sw      $ra, 28($sp)
    sw      $a0, 24($sp)
    sw      $gp, 20($sp)
    lui     $t0, %hi(g_kill_children)
    lw      $t0, %lo(g_kill_children)($t0)
    nop
    jalr    $t0
    nop
    lw      $a0, 24($sp)
    lui     $v1, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($v1)
    jal     pause_reset_to_title
    nop
    lw      $gp, 20($sp)
    lw      $a0, 24($sp)
    lw      $ra, 28($sp)
    addiu   $sp, $sp, 32
1:  lui     $t0, %hi(g_sequence_task_resume)
    lw      $t0, %lo(g_sequence_task_resume)($t0)
    addiu   $sp, $sp, -40
    jr      $t0
    sw      $s0, 16($sp)
    .end sequence_task_hook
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
    j       draw_env_hook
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
    .macro HOOK_TRACE name                                   /* first two entries of every native hook are logged (flushed) before it runs: names the routine a crash happens in */
    .comm   \name\()_trace_n, 4, 4
    lui     $t4, %hi(g_hook_trace_all)
    lw      $t6, %lo(g_hook_trace_all)($t4)
    bne     $t6, $zero, .Ltr_go\@
    nop
    lui     $t4, %hi(\name\()_trace_n)
    lw      $t5, %lo(\name\()_trace_n)($t4)
    sltiu   $t6, $t5, 2
    beq     $t6, $zero, .Ltr_done\@
    nop
    addiu   $t5, $t5, 1
    sw      $t5, %lo(\name\()_trace_n)($t4)
.Ltr_go\@:
    addiu   $sp, $sp, -48
    sw      $ra, 40($sp)
    sw      $a0, 0($sp)
    sw      $a1, 4($sp)
    sw      $a2, 8($sp)
    sw      $a3, 12($sp)
    sw      $t0, 16($sp)
    sw      $t1, 20($sp)
    sw      $t2, 24($sp)
    sw      $t3, 28($sp)
    .pushsection .rodata
.Ltr_str\@: .asciz "\name"
    .popsection
    move    $a2, $a0
    move    $a3, $a1
    lui     $a0, %hi(.Ltr_str\@)
    addiu   $a0, $a0, %lo(.Ltr_str\@)
    move    $a1, $ra
    sw      $gp, 32($sp)                                     /* guest gp in: the C trace routine needs the host gp */
    lui     $t4, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($t4)
    jal     trace_hook_entry
    nop
    lw      $gp, 32($sp)
    lw      $ra, 40($sp)
    lw      $a0, 0($sp)
    lw      $a1, 4($sp)
    lw      $a2, 8($sp)
    lw      $a3, 12($sp)
    lw      $t0, 16($sp)
    lw      $t1, 20($sp)
    lw      $t2, 24($sp)
    lw      $t3, 28($sp)
    addiu   $sp, $sp, 48
.Ltr_done\@:
    .endm
    .macro HOOK_TRACE_EXIT name                              /* with g_hook_trace_all set: log the return value of the native routine */
    lui     $t4, %hi(g_hook_trace_all)
    lw      $t6, %lo(g_hook_trace_all)($t4)
    beq     $t6, $zero, .Ltx_done\@
    nop
    addiu   $sp, $sp, -16
    sw      $v0, 0($sp)
    sw      $v1, 4($sp)
    .pushsection .rodata
.Ltx_str\@: .asciz "\name"
    .popsection
    lui     $a0, %hi(.Ltx_str\@)
    addiu   $a0, $a0, %lo(.Ltx_str\@)
    jal     trace_hook_exit
    move    $a1, $v0
    lw      $v0, 0($sp)
    lw      $v1, 4($sp)
    addiu   $sp, $sp, 16
.Ltx_done\@:
    .endm
    .macro HOOK_PROF name                                    /* per-hook profile block \name_prof: [0] calls, [1] us on timed frames, [2] entry stamp, [3] timed calls.
                                                              * Scratch is $k0/$k1 only (guest user code never uses them): the original library routines may keep live values in t4-t9 */
    .comm   \name\()_prof, 16, 4
    lui     $k0, %hi(\name\()_prof)
    lw      $k1, %lo(\name\()_prof)($k0)
    addiu   $k1, $k1, 1
    sw      $k1, %lo(\name\()_prof)($k0)
    sw      $zero, %lo(\name\()_prof)+8($k0)
    lui     $k1, %hi(g_perf_timing)
    lw      $k1, %lo(g_perf_timing)($k1)
    beq     $k1, $zero, .Lpf_done\@
    nop
    addiu   $sp, $sp, -96
    sw      $ra, 88($sp)
    sw      $gp, 84($sp)
    sw      $a0, 0($sp)
    sw      $a1, 4($sp)
    sw      $a2, 8($sp)
    sw      $a3, 12($sp)
    sw      $t0, 16($sp)
    sw      $t1, 20($sp)
    sw      $t2, 24($sp)
    sw      $t3, 28($sp)
    sw      $t4, 32($sp)
    sw      $t5, 36($sp)
    sw      $t6, 40($sp)
    sw      $t7, 44($sp)
    sw      $t8, 48($sp)
    sw      $t9, 52($sp)
    lui     $k1, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($k1)
    jal     perf_hook_begin
    addiu   $a0, $k0, %lo(\name\()_prof)
    lui     $k0, %hi(\name\()_prof)
    lw      $a0, 0($sp)
    lw      $a1, 4($sp)
    lw      $a2, 8($sp)
    lw      $a3, 12($sp)
    lw      $t0, 16($sp)
    lw      $t1, 20($sp)
    lw      $t2, 24($sp)
    lw      $t3, 28($sp)
    lw      $t4, 32($sp)
    lw      $t5, 36($sp)
    lw      $t6, 40($sp)
    lw      $t7, 44($sp)
    lw      $t8, 48($sp)
    lw      $t9, 52($sp)
    lw      $gp, 84($sp)
    lw      $ra, 88($sp)
    addiu   $sp, $sp, 96
.Lpf_done\@:
    .endm
    .macro HOOK_PROF_EXIT name                               /* host gp is active here; everything the original routine left alone is preserved (v0, v1, ra, a0-a3, t0-t9) */
    lui     $k0, %hi(\name\()_prof)
    lw      $k1, %lo(\name\()_prof)+8($k0)
    beq     $k1, $zero, .Lpx_done\@
    addiu   $k0, $k0, %lo(\name\()_prof)
    addiu   $sp, $sp, -96
    sw      $v0, 80($sp)
    sw      $v1, 84($sp)
    sw      $ra, 88($sp)
    sw      $a0, 0($sp)
    sw      $a1, 4($sp)
    sw      $a2, 8($sp)
    sw      $a3, 12($sp)
    sw      $t0, 16($sp)
    sw      $t1, 20($sp)
    sw      $t2, 24($sp)
    sw      $t3, 28($sp)
    sw      $t4, 32($sp)
    sw      $t5, 36($sp)
    sw      $t6, 40($sp)
    sw      $t7, 44($sp)
    sw      $t8, 48($sp)
    sw      $t9, 52($sp)
    jal     perf_hook_end
    move    $a0, $k0
    lw      $v0, 80($sp)
    lw      $v1, 84($sp)
    lw      $ra, 88($sp)
    lw      $a0, 0($sp)
    lw      $a1, 4($sp)
    lw      $a2, 8($sp)
    lw      $a3, 12($sp)
    lw      $t0, 16($sp)
    lw      $t1, 20($sp)
    lw      $t2, 24($sp)
    lw      $t3, 28($sp)
    lw      $t4, 32($sp)
    lw      $t5, 36($sp)
    lw      $t6, 40($sp)
    lw      $t7, 44($sp)
    lw      $t8, 48($sp)
    lw      $t9, 52($sp)
    addiu   $sp, $sp, 96
.Lpx_done\@:
    .endm
    .macro HOOK_SAVE_LIVE                                    /* hand-written game code keeps values live across calls to the routines we replace: keep all but v0 */
    addiu   $sp, $sp, -96
    sw      $1, 16($sp)
    sw      $3, 20($sp)
    sw      $4, 24($sp)
    sw      $5, 28($sp)
    sw      $6, 32($sp)
    sw      $7, 36($sp)
    sw      $8, 40($sp)
    sw      $9, 44($sp)
    sw      $10, 48($sp)
    sw      $11, 52($sp)
    sw      $12, 56($sp)
    sw      $13, 60($sp)
    sw      $14, 64($sp)
    sw      $15, 68($sp)
    sw      $24, 72($sp)
    sw      $25, 76($sp)
    mfhi    $1
    sw      $1, 80($sp)
    mflo    $1
    sw      $1, 84($sp)
    .endm
    .macro HOOK_RESTORE_LIVE
    lw      $1, 80($sp)
    mthi    $1
    lw      $1, 84($sp)
    mtlo    $1
    lw      $1, 16($sp)
    lw      $3, 20($sp)
    lw      $4, 24($sp)
    lw      $5, 28($sp)
    lw      $6, 32($sp)
    lw      $7, 36($sp)
    lw      $8, 40($sp)
    lw      $9, 44($sp)
    lw      $10, 48($sp)
    lw      $11, 52($sp)
    lw      $12, 56($sp)
    lw      $13, 60($sp)
    lw      $14, 64($sp)
    lw      $15, 68($sp)
    lw      $24, 72($sp)
    lw      $25, 76($sp)
    .endm
    .macro GUEST_HOOK name, target
    .text
    .globl \name
    .ent \name
\name:
    HOOK_SAVE_LIVE
    HOOK_TRACE \name
    HOOK_PROF \name
    sw      $ra, 92($sp)
    lui     $t4, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t4)        /* profiler: who called this hook */
    sw      $gp, 88($sp)
    lui     $t4, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($t4)
    jal     \target
    nop
    HOOK_TRACE_EXIT \name
    HOOK_PROF_EXIT \name
    lw      $gp, 88($sp)
    lw      $ra, 92($sp)
    HOOK_RESTORE_LIVE
    jr      $ra
    addiu   $sp, $sp, 96
    .end \name
    .endm
    GUEST_HOOK ops_get_info_hook, guest_ops_get_info
    GUEST_HOOK ops_get_status_hook, guest_ops_get_status
    GUEST_HOOK ops_reset_hook, guest_ops_reset
    GUEST_HOOK ops_sync_hook, guest_ops_sync
    GUEST_HOOK ops_addque_hook, guest_ops_addque
    GUEST_HOOK ops_addque2_hook, guest_ops_addque2
    GUEST_HOOK ops_exeque_hook, guest_ops_exeque
    GUEST_HOOK gte_set_rotation_matrix_hook, gte_native_set_rotation_matrix
    GUEST_HOOK gte_set_light_matrix_hook, gte_native_set_light_matrix
    GUEST_HOOK gte_set_color_matrix_hook, gte_native_set_color_matrix
    GUEST_HOOK gte_set_translation_hook, gte_native_set_translation
    GUEST_HOOK gte_set_back_color_hook, gte_native_set_back_color
    GUEST_HOOK gte_mul_rotation_hook, gte_native_mul_rotation_by_current
    GUEST_HOOK gte_compose_matrix_hook, gte_native_compose_matrix
    GUEST_HOOK gte_transform_vertex_triples_hook, gte_native_transform_vertex_triples
    GUEST_HOOK gte_project_fade_by_table_hook, gte_native_project_fade_by_table
    GUEST_HOOK gte_project_fade_ramp_hook, gte_native_project_fade_ramp
    GUEST_HOOK gte_light_colors_hook, gte_native_light_colors
    GUEST_HOOK gte_light_colors_depth_faded_hook, gte_native_light_colors_depth_faded
    GUEST_HOOK gte_light_colors_keyed_hook, gte_native_light_colors_keyed
    GUEST_HOOK gte_light_color_triples_hook, gte_native_light_color_triples
    GUEST_HOOK gte_light_colors_tinted_hook, gte_native_light_colors_tinted
    GUEST_HOOK gte_box_outside_screen_hook, gte_native_box_outside_screen
/* view_zoom_hook - jumped to from the girl-viewing zoom test (kernel_traps.c).  Goes on at the game's zoom-in, zoom-out or "no change"
 * point by g_view_zoom (input.c: <0 Square, >0 Cross, 0 neither).  While the game ignores input it zooms out, as the original does.
 * Only v0 and at are used (both dead here); a0 = task, as the skipped delay slot set it. */
    .text
    .set    push
    .set    noreorder
    .set    noat
    .globl  view_zoom_hook
    .ent    view_zoom_hook
view_zoom_hook:
    HOOK_SAVE_LIVE
    HOOK_TRACE view_zoom_hook
    HOOK_RESTORE_LIVE
    addiu   $sp, $sp, 96
    lui     $1, %hi(g_view_input_on)
    lw      $1, %lo(g_view_input_on)($1)
    or      $4, $16, $0
    lhu     $2, 0($1)
    lui     $1, %hi(g_view_zoom_out)
    beqz    $2, 2f
    lw      $1, %lo(g_view_zoom_out)($1)
    lui     $2, %hi(g_view_zoom)
    lw      $2, %lo(g_view_zoom)($2)
    nop
    bgtz    $2, 2f
    nop
    lui     $1, %hi(g_view_zoom_in)
    bltz    $2, 2f
    lw      $1, %lo(g_view_zoom_in)($1)
    lui     $1, %hi(g_view_zoom_hold)
    lw      $1, %lo(g_view_zoom_hold)($1)
2:  jr      $1
    nop
    .end    view_zoom_hook
    .set    pop
    GUEST_HOOK gte_build_primitives_sorted_hook, gte_native_build_primitives_sorted
    GUEST_HOOK gte_build_primitives_fixed_slot_hook, gte_native_build_primitives_fixed_slot
    .macro GUEST_HOOK_STACK name, target
    .text
    .globl \name
    .ent \name
\name:
    HOOK_SAVE_LIVE
    HOOK_TRACE \name
    HOOK_PROF \name
    sw      $ra, 92($sp)
    lui     $t4, %hi(g_perf_site)
    sw      $ra, %lo(g_perf_site)($t4)        /* profiler: who called this hook */
    sw      $gp, 88($sp)
    lw      $t0, 112($sp)
    lw      $t1, 116($sp)
    lw      $t2, 120($sp)
    lw      $t3, 124($sp)
    lui     $t4, %hi(guest_host_ctx)
    lw      $gp, %lo(guest_host_ctx)+4($t4)
    jal     \target
    nop
    HOOK_TRACE_EXIT \name
    HOOK_PROF_EXIT \name
    lw      $gp, 88($sp)
    lw      $ra, 92($sp)
    HOOK_RESTORE_LIVE
    jr      $ra
    addiu   $sp, $sp, 96
    .end \name
    .endm
    GUEST_HOOK gte_transform_packed_vertices_hook, gte_native_transform_packed_vertices
    GUEST_HOOK gte_cross_product_hook, gte_native_cross_product
    GUEST_HOOK_STACK gte_project_three_vertices_hook, gte_native_project_three_vertices
    GUEST_HOOK gte_project_vertex_hook, gte_native_project_vertex
    GUEST_HOOK gte_rotate_vector_hook, gte_native_rotate_vector
    GUEST_HOOK gte_rotate_translate_vector_hook, gte_native_rotate_translate_vector
    GUEST_HOOK gte_depth_cue_color_hook, gte_native_depth_cue_color
    GUEST_HOOK_STACK gte_depth_cue_color_triple_hook, gte_native_depth_cue_color_triple
    GUEST_HOOK gte_count_leading_signs_hook, gte_native_count_leading_signs
    GUEST_HOOK gte_set_far_color_hook, gte_native_set_far_color
    GUEST_HOOK gte_set_geometry_offset_hook, gte_native_set_geometry_offset
    GUEST_HOOK gte_set_geometry_screen_hook, gte_native_set_geometry_screen
    GUEST_HOOK gte_quad_facing_depth_keys_hook, gte_native_quad_facing_depth_keys
    GUEST_HOOK gte_square_root_seed_hook, gte_native_square_root_seed
    GUEST_HOOK gte_multiply_matrix_in_place_hook, gte_native_multiply_matrix_in_place
    GUEST_HOOK gte_rotate_long_vector_hook, gte_native_rotate_long_vector
    GUEST_HOOK gte_project_triangle_2hi_3lo_3hi_hook, gte_native_project_triangle_visible_2hi_3lo_3hi
    GUEST_HOOK gte_project_triangle_4hi_5lo_5hi_hook, gte_native_project_triangle_visible_4hi_5lo_5hi
    GUEST_HOOK gte_project_triangle_2hi_3hi_4hi_hook, gte_native_project_triangle_visible_2hi_3hi_4hi
    GUEST_HOOK gte_project_triangle_4hi_5hi_6hi_hook, gte_native_project_triangle_visible_4hi_5hi_6hi
    GUEST_HOOK gte_build_lit_flat_triangle_packet_hook, gte_native_build_lit_flat_triangle_packet
    GUEST_HOOK gte_build_depth_cued_flat_triangle_packet_hook, gte_native_build_depth_cued_flat_triangle_packet
    GUEST_HOOK gte_build_lit_flat_textured_triangle_packet_hook, gte_native_build_lit_flat_textured_triangle_packet
    GUEST_HOOK gte_build_depth_cued_flat_textured_triangle_packet_hook, gte_native_build_depth_cued_flat_textured_triangle_packet
    GUEST_HOOK gte_build_lit_gouraud_triangle_packet_hook, gte_native_build_lit_gouraud_triangle_packet
    GUEST_HOOK gte_build_depth_cued_gouraud_triangle_packet_hook, gte_native_build_depth_cued_gouraud_triangle_packet
    GUEST_HOOK gte_build_lit_gouraud_textured_triangle_packet_hook, gte_native_build_lit_gouraud_textured_triangle_packet
    GUEST_HOOK gte_build_depth_cued_gouraud_textured_triangle_packet_hook, gte_native_build_depth_cued_gouraud_textured_triangle_packet
    GUEST_HOOK gte_push_geometry_matrix_hook, gte_native_push_geometry_matrix
    GUEST_HOOK gte_pop_geometry_matrix_hook, gte_native_pop_geometry_matrix
    GUEST_HOOK gte_get_color_matrix_and_far_color_hook, gte_native_get_color_matrix_and_far_color
    GUEST_HOOK gte_init_geometry_engine_hook, gte_native_init_geometry_engine
    GUEST_HOOK gte_square_root_hook, gte_native_square_root
    GUEST_HOOK gte_outer_product_12_hook, gte_native_outer_product_12
    GUEST_HOOK gte_light_color_of_normal_hook, gte_native_light_color_of_normal
    GUEST_HOOK_STACK gte_light_colors_of_normals_hook, gte_native_light_colors_of_normals

/* ---- packet-link sites: draw at once; every caller-saved register is preserved (hand-written callers keep values in them) ---- */
    .text
    .set noreorder
    .set noat
    .globl draw_env_hook
    .ent draw_env_hook
draw_env_hook:
    addiu   $sp, $sp, -128
    sw      $1, 16($sp)
    sw      $2, 20($sp)
    sw      $3, 24($sp)
    sw      $4, 28($sp)
    sw      $5, 32($sp)
    sw      $6, 36($sp)
    sw      $7, 40($sp)
    sw      $8, 44($sp)
    sw      $9, 48($sp)
    sw      $10, 52($sp)
    sw      $11, 56($sp)
    sw      $12, 60($sp)
    sw      $13, 64($sp)
    sw      $14, 68($sp)
    sw      $15, 72($sp)
    sw      $16, 76($sp)
    sw      $24, 80($sp)
    sw      $25, 84($sp)
    sw      $28, 88($sp)
    sw      $31, 92($sp)
    mfhi    $8
    mflo    $9
    sw      $8, 100($sp)
    sw      $9, 104($sp)
    lw      $4, 28($sp)
    lui     $8, %hi(guest_host_ctx)
    jal     guest_draw_env
    lw      $28, %lo(guest_host_ctx)+4($8)
    lw      $8, 100($sp)
    lw      $9, 104($sp)
    mthi    $8
    mtlo    $9
    lw      $1, 16($sp)
    lw      $2, 20($sp)
    lw      $3, 24($sp)
    lw      $4, 28($sp)
    lw      $5, 32($sp)
    lw      $6, 36($sp)
    lw      $7, 40($sp)
    lw      $8, 44($sp)
    lw      $9, 48($sp)
    lw      $10, 52($sp)
    lw      $11, 56($sp)
    lw      $12, 60($sp)
    lw      $13, 64($sp)
    lw      $14, 68($sp)
    lw      $15, 72($sp)
    lw      $16, 76($sp)
    lw      $24, 80($sp)
    lw      $25, 84($sp)
    lw      $28, 88($sp)
    lw      $31, 92($sp)
    jr      $31
    addiu   $sp, $sp, 128
    .end draw_env_hook
    .text
    .set noreorder
    .set noat
    .globl link_slot_hook
    .ent link_slot_hook
link_slot_hook:
    addiu   $sp, $sp, -128
    sw      $1, 16($sp)
    sw      $2, 20($sp)
    sw      $3, 24($sp)
    sw      $4, 28($sp)
    sw      $5, 32($sp)
    sw      $6, 36($sp)
    sw      $7, 40($sp)
    sw      $8, 44($sp)
    sw      $9, 48($sp)
    sw      $10, 52($sp)
    sw      $11, 56($sp)
    sw      $12, 60($sp)
    sw      $13, 64($sp)
    sw      $14, 68($sp)
    sw      $15, 72($sp)
    sw      $16, 76($sp)
    sw      $24, 80($sp)
    sw      $25, 84($sp)
    sw      $28, 88($sp)
    sw      $31, 92($sp)
    mfhi    $8
    mflo    $9
    sw      $8, 100($sp)
    sw      $9, 104($sp)
    lw      $4, 28($sp)
    lw      $5, 32($sp)
    lui     $8, %hi(guest_host_ctx)
    jal     gpu_link_slot
    lw      $28, %lo(guest_host_ctx)+4($8)
    lw      $8, 100($sp)
    lw      $9, 104($sp)
    mthi    $8
    mtlo    $9
    lw      $1, 16($sp)
    lw      $2, 20($sp)
    lw      $3, 24($sp)
    lw      $4, 28($sp)
    lw      $5, 32($sp)
    lw      $6, 36($sp)
    lw      $7, 40($sp)
    lw      $8, 44($sp)
    lw      $9, 48($sp)
    lw      $10, 52($sp)
    lw      $11, 56($sp)
    lw      $12, 60($sp)
    lw      $13, 64($sp)
    lw      $14, 68($sp)
    lw      $15, 72($sp)
    lw      $16, 76($sp)
    lw      $24, 80($sp)
    lw      $25, 84($sp)
    lw      $28, 88($sp)
    lw      $31, 92($sp)
    jr      $31
    addiu   $sp, $sp, 128
    .end link_slot_hook
    .text
    .set noreorder
    .set noat
    .globl link_two_slots_hook
    .ent link_two_slots_hook
link_two_slots_hook:
    addiu   $sp, $sp, -128
    sw      $1, 16($sp)
    sw      $2, 20($sp)
    sw      $3, 24($sp)
    sw      $4, 28($sp)
    sw      $5, 32($sp)
    sw      $6, 36($sp)
    sw      $7, 40($sp)
    sw      $8, 44($sp)
    sw      $9, 48($sp)
    sw      $10, 52($sp)
    sw      $11, 56($sp)
    sw      $12, 60($sp)
    sw      $13, 64($sp)
    sw      $14, 68($sp)
    sw      $15, 72($sp)
    sw      $16, 76($sp)
    sw      $24, 80($sp)
    sw      $25, 84($sp)
    sw      $28, 88($sp)
    sw      $31, 92($sp)
    mfhi    $8
    mflo    $9
    sw      $8, 100($sp)
    sw      $9, 104($sp)
    lw      $4, 28($sp)
    lw      $5, 32($sp)
    lw      $6, 36($sp)
    lw      $7, 40($sp)
    lui     $8, %hi(guest_host_ctx)
    jal     gpu_link_two_slots
    lw      $28, %lo(guest_host_ctx)+4($8)
    lw      $8, 100($sp)
    lw      $9, 104($sp)
    mthi    $8
    mtlo    $9
    lw      $1, 16($sp)
    lw      $2, 20($sp)
    lw      $3, 24($sp)
    lw      $4, 28($sp)
    lw      $5, 32($sp)
    lw      $6, 36($sp)
    lw      $7, 40($sp)
    lw      $8, 44($sp)
    lw      $9, 48($sp)
    lw      $10, 52($sp)
    lw      $11, 56($sp)
    lw      $12, 60($sp)
    lw      $13, 64($sp)
    lw      $14, 68($sp)
    lw      $15, 72($sp)
    lw      $16, 76($sp)
    lw      $24, 80($sp)
    lw      $25, 84($sp)
    lw      $28, 88($sp)
    lw      $31, 92($sp)
    jr      $31
    addiu   $sp, $sp, 128
    .end link_two_slots_hook
    .text
    .set noreorder
    .set noat
    .globl add_prim_hook
    .ent add_prim_hook
add_prim_hook:
    addiu   $sp, $sp, -128
    sw      $1, 16($sp)
    sw      $2, 20($sp)
    sw      $3, 24($sp)
    sw      $4, 28($sp)
    sw      $5, 32($sp)
    sw      $6, 36($sp)
    sw      $7, 40($sp)
    sw      $8, 44($sp)
    sw      $9, 48($sp)
    sw      $10, 52($sp)
    sw      $11, 56($sp)
    sw      $12, 60($sp)
    sw      $13, 64($sp)
    sw      $14, 68($sp)
    sw      $15, 72($sp)
    sw      $16, 76($sp)
    sw      $24, 80($sp)
    sw      $25, 84($sp)
    sw      $28, 88($sp)
    sw      $31, 92($sp)
    mfhi    $8
    mflo    $9
    sw      $8, 100($sp)
    sw      $9, 104($sp)
    lw      $4, 28($sp)
    lw      $5, 32($sp)
    lui     $8, %hi(guest_host_ctx)
    jal     gpu_link
    lw      $28, %lo(guest_host_ctx)+4($8)
    lw      $8, 100($sp)
    lw      $9, 104($sp)
    mthi    $8
    mtlo    $9
    lw      $1, 16($sp)
    lw      $2, 20($sp)
    lw      $3, 24($sp)
    lw      $4, 28($sp)
    lw      $5, 32($sp)
    lw      $6, 36($sp)
    lw      $7, 40($sp)
    lw      $8, 44($sp)
    lw      $9, 48($sp)
    lw      $10, 52($sp)
    lw      $11, 56($sp)
    lw      $12, 60($sp)
    lw      $13, 64($sp)
    lw      $14, 68($sp)
    lw      $15, 72($sp)
    lw      $16, 76($sp)
    lw      $24, 80($sp)
    lw      $25, 84($sp)
    lw      $28, 88($sp)
    lw      $31, 92($sp)
    jr      $31
    addiu   $sp, $sp, 128
    .end add_prim_hook
    .text
    .set noreorder
    .set noat
    .globl add_prims_hook
    .ent add_prims_hook
add_prims_hook:
    addiu   $sp, $sp, -128
    sw      $1, 16($sp)
    sw      $2, 20($sp)
    sw      $3, 24($sp)
    sw      $4, 28($sp)
    sw      $5, 32($sp)
    sw      $6, 36($sp)
    sw      $7, 40($sp)
    sw      $8, 44($sp)
    sw      $9, 48($sp)
    sw      $10, 52($sp)
    sw      $11, 56($sp)
    sw      $12, 60($sp)
    sw      $13, 64($sp)
    sw      $14, 68($sp)
    sw      $15, 72($sp)
    sw      $16, 76($sp)
    sw      $24, 80($sp)
    sw      $25, 84($sp)
    sw      $28, 88($sp)
    sw      $31, 92($sp)
    mfhi    $8
    mflo    $9
    sw      $8, 100($sp)
    sw      $9, 104($sp)
    lw      $4, 28($sp)
    lw      $5, 32($sp)
    lw      $6, 36($sp)
    lui     $8, %hi(guest_host_ctx)
    jal     gpu_link_chain
    lw      $28, %lo(guest_host_ctx)+4($8)
    lw      $8, 100($sp)
    lw      $9, 104($sp)
    mthi    $8
    mtlo    $9
    lw      $1, 16($sp)
    lw      $2, 20($sp)
    lw      $3, 24($sp)
    lw      $4, 28($sp)
    lw      $5, 32($sp)
    lw      $6, 36($sp)
    lw      $7, 40($sp)
    lw      $8, 44($sp)
    lw      $9, 48($sp)
    lw      $10, 52($sp)
    lw      $11, 56($sp)
    lw      $12, 60($sp)
    lw      $13, 64($sp)
    lw      $14, 68($sp)
    lw      $15, 72($sp)
    lw      $16, 76($sp)
    lw      $24, 80($sp)
    lw      $25, 84($sp)
    lw      $28, 88($sp)
    lw      $31, 92($sp)
    jr      $31
    addiu   $sp, $sp, 128
    .end add_prims_hook
    .text
    .set noreorder
    .set noat
    .globl link_inline_a_hook
    .ent link_inline_a_hook
link_inline_a_hook:
    addiu   $sp, $sp, -128
    sw      $1, 16($sp)
    sw      $2, 20($sp)
    sw      $3, 24($sp)
    sw      $4, 28($sp)
    sw      $5, 32($sp)
    sw      $6, 36($sp)
    sw      $7, 40($sp)
    sw      $8, 44($sp)
    sw      $9, 48($sp)
    sw      $10, 52($sp)
    sw      $11, 56($sp)
    sw      $12, 60($sp)
    sw      $13, 64($sp)
    sw      $14, 68($sp)
    sw      $15, 72($sp)
    sw      $16, 76($sp)
    sw      $24, 80($sp)
    sw      $25, 84($sp)
    sw      $28, 88($sp)
    sw      $31, 92($sp)
    mfhi    $8
    mflo    $9
    sw      $8, 100($sp)
    sw      $9, 104($sp)
    lw      $4, 32($sp)
    lw      $5, 76($sp)
    lui     $8, %hi(guest_host_ctx)
    jal     gpu_link
    lw      $28, %lo(guest_host_ctx)+4($8)
    lw      $8, 100($sp)
    lw      $9, 104($sp)
    mthi    $8
    mtlo    $9
    lw      $1, 16($sp)
    lw      $2, 20($sp)
    lw      $3, 24($sp)
    lw      $4, 28($sp)
    lw      $5, 32($sp)
    lw      $6, 36($sp)
    lw      $7, 40($sp)
    lw      $8, 44($sp)
    lw      $9, 48($sp)
    lw      $10, 52($sp)
    lw      $11, 56($sp)
    lw      $12, 60($sp)
    lw      $13, 64($sp)
    lw      $14, 68($sp)
    lw      $15, 72($sp)
    lw      $16, 76($sp)
    lw      $24, 80($sp)
    lw      $25, 84($sp)
    lw      $28, 88($sp)
    lw      $31, 92($sp)
    lui     $26, %hi(g_link_ret_a)
    lw      $26, %lo(g_link_ret_a)($26)
    addiu   $sp, $sp, 128
    jr      $26
    nop
    .end link_inline_a_hook
    .text
    .set noreorder
    .set noat
    .globl link_inline_b_hook
    .ent link_inline_b_hook
link_inline_b_hook:
    addiu   $sp, $sp, -128
    sw      $1, 16($sp)
    sw      $2, 20($sp)
    sw      $3, 24($sp)
    sw      $4, 28($sp)
    sw      $5, 32($sp)
    sw      $6, 36($sp)
    sw      $7, 40($sp)
    sw      $8, 44($sp)
    sw      $9, 48($sp)
    sw      $10, 52($sp)
    sw      $11, 56($sp)
    sw      $12, 60($sp)
    sw      $13, 64($sp)
    sw      $14, 68($sp)
    sw      $15, 72($sp)
    sw      $16, 76($sp)
    sw      $24, 80($sp)
    sw      $25, 84($sp)
    sw      $28, 88($sp)
    sw      $31, 92($sp)
    mfhi    $8
    mflo    $9
    sw      $8, 100($sp)
    sw      $9, 104($sp)
    lw      $4, 32($sp)
    lw      $5, 76($sp)
    lui     $8, %hi(guest_host_ctx)
    jal     gpu_link
    lw      $28, %lo(guest_host_ctx)+4($8)
    lw      $8, 100($sp)
    lw      $9, 104($sp)
    mthi    $8
    mtlo    $9
    lw      $1, 16($sp)
    lw      $2, 20($sp)
    lw      $3, 24($sp)
    lw      $4, 28($sp)
    lw      $5, 32($sp)
    lw      $6, 36($sp)
    lw      $7, 40($sp)
    lw      $8, 44($sp)
    lw      $9, 48($sp)
    lw      $10, 52($sp)
    lw      $11, 56($sp)
    lw      $12, 60($sp)
    lw      $13, 64($sp)
    lw      $14, 68($sp)
    lw      $15, 72($sp)
    lw      $16, 76($sp)
    lw      $24, 80($sp)
    lw      $25, 84($sp)
    lw      $28, 88($sp)
    lw      $31, 92($sp)
    lui     $26, %hi(g_link_ret_b)
    lw      $26, %lo(g_link_ret_b)($26)
    addiu   $sp, $sp, 128
    jr      $26
    nop
    .end link_inline_b_hook

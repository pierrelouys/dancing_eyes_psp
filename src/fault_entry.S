/* fault_entry.S - user-mode landing point of the exception handler (installed by fault.c; entered from the kernel helper with a0 =
 * saved registers).  Picks a stack inside a thread stack, restores the host gp and continues in C (de_fault_report). */
    .set noreorder
    .set noat
    .text
    .align 2
    .globl de_fault_thunk
    .ent de_fault_thunk
de_fault_thunk:
    /* a0 = registers.  The report makes syscalls, so sp must stay inside a thread stack (anything else hangs the PSP).  A fault with sp in
     * guest RAM goes to the free space below the game thread's saved host sp; any other fault stays on its own stack. */
    lw      $sp, 140($a0)                  /* faulting sp: PspDebugRegBlock.r[29] */
    lui     $t0, %hi(guest_host_ctx)
    lw      $t1, %lo(guest_host_ctx)($t0)  /* host sp, 0 before the guest ran */
    lw      $t3, %lo(guest_host_ctx)+4($t0) /* host gp */
    subu    $t2, $t1, $sp
    lui     $t4, 0x44                      /* GAME_STACK_BYTES */
    sltu    $t2, $t2, $t4
    beqz    $t1, 1f
    nop
    beqz    $t2, 1f
    nop
    move    $sp, $t1
1:  addiu   $sp, $sp, -512
    srl     $sp, $sp, 4
    sll     $sp, $sp, 4
    beqz    $t3, 2f
    nop
    move    $gp, $t3
2:
    j       de_fault_report
    nop
    .end de_fault_thunk

/* fault_entry.S - landing point of the PSP exception handler (installed by fault.c).  The SDK's exception stub saves the registers in
 * _pspDebugExceptRegs and calls this "handler" on the faulting thread's own stack - which for guest code is the GUEST stack, possibly
 * garbage.  So switch to a private stack first, restore the host gp if the guest ever ran, and continue in C (de_fault_report). */
    .set noreorder
    .set noat
    .text
    .align 2
    .globl de_fault_thunk
    .ent de_fault_thunk
de_fault_thunk:
    lui     $t0, %hi(de_fault_stack_top)
    lw      $sp, %lo(de_fault_stack_top)($t0)
    lui     $t0, %hi(guest_host_ctx)
    lw      $t1, %lo(guest_host_ctx)+4($t0)
    beqz    $t1, 1f
    nop
    move    $gp, $t1
1:  j       de_fault_report
    nop
    .end de_fault_thunk

/* fault.c - CPU exception report.  Any exception on the game thread (bad address, unpatched GTE/COP0 opcode, jump into garbage, ...) ends here
 * with everything needed to fix it from the log alone: what faulted, where (guest address), on what address, which instruction,
 * the registers, the code around it, the stack, the call chain and the last events before it. */
#include <pspkernel.h>
#include <pspdebug.h>
#include <stdio.h>
#include "de_log.h"
#include "trace.h"
#include "fault.h"
#include "kernel_bridge.h"

static uint8_t g_fault_stack[16 * 1024] __attribute__((aligned(16)));
uint32_t de_fault_stack_top;                       /* read by fault_entry.S */
extern void de_fault_thunk(void);

static const char *const k_cause[32] = { "Interrupt", "TLB modification", "TLB load/inst fetch", "TLB store", "Address error on load/inst fetch", "Address error on store",
    "Bus error (instruction fetch)", "Bus error (data)", "Syscall", "Breakpoint", "Reserved instruction", "Coprocessor unusable", "Arithmetic overflow",
    "13", "14", "FPU exception", "16", "17", "18", "19", "20", "21", "22", "23", "24", "25", "26", "27", "28", "29", "30", "31" };

int de_fault_install(void)
{
    de_fault_stack_top = (uint32_t)(uintptr_t)(g_fault_stack + sizeof g_fault_stack - 16);
    const int rc = kernel_bridge_ready() ? de_kernel_install_error_handler((void *)de_fault_thunk) : -1;   /* ExceptionManagerForKernel: only the kernel helper can register it */
    de_log("[fault] exception handler installed (rc=%d), private stack %08x..%08x", rc, (unsigned)(uintptr_t)g_fault_stack, (unsigned)de_fault_stack_top);
    return rc;
}

void de_fault_report(PspDebugRegBlock *r)
{
    de_log_unlocked();
    const uint32_t cause = r->cause, code = (cause >> 2) & 31, bd = cause >> 31;
    const uint32_t epc = r->epc, pc = bd ? epc + 4 : epc;                 /* BD: EPC points at the branch, the faulting instruction is its delay slot */
    char d[200], w[200], text[200];
    de_log("==== CPU EXCEPTION on the game thread ====");
    de_log("exception: %s (code %u)   cause=%08x status=%08x%s", k_cause[code], (unsigned)code, (unsigned)cause, (unsigned)r->status, bd ? "   IN A BRANCH DELAY SLOT" : "");
    trace_describe_addr(epc, d, sizeof d);
    de_log("EPC      = %08x : %s", (unsigned)epc, d);
    de_log("guest pc = %08x   (faulting instruction at host %08x)", (unsigned)trace_guest_pc(pc), (unsigned)pc);
    trace_describe_addr(r->badvaddr, d, sizeof d);
    de_log("BadVAddr = %08x : %s", (unsigned)r->badvaddr, d);
    uint32_t insn = 0;
    if (!trace_safe_read(pc, &insn)) { trace_describe_insn(insn, r->r, text, sizeof text); de_log("instruction %08x : %s", (unsigned)insn, text); }
    else de_log("instruction at host %08x is not readable (jumped to a bad address; see ra/jr register below)", (unsigned)pc);
    if (code == 4 && r->badvaddr == epc) de_log("diagnosis: INSTRUCTION FETCH from a bad address: a jr/jalr/j target that was not relocated, or a corrupt pointer in a jump table");
    if (code == 10 || code == 11) de_log("diagnosis: an instruction the Allegrex does not accept: unpatched R3000 privileged/GTE opcode");
    if ((code == 4 || code == 5 || code == 2 || code == 3 || code == 7) && insn) de_log("diagnosis: DATA access to BadVAddr by the instruction above; classification of the address is printed on the BadVAddr line");
    de_log("---- registers (guest view; sp/gp/ra are guest values) ----");
    trace_dump_registers(r->r, r->lo, r->hi);
    trace_dump_code(pc, 8, 4);
    trace_dump_stack(r->r[29], 64);
    trace_dump_callchain(r->r[29], r->r[31], 512);
    trace_dump_memory_state();
    snprintf(w, sizeof w, "%s at guest %08x (BadVAddr %08x)", k_cause[code], (unsigned)trace_guest_pc(pc), (unsigned)r->badvaddr);
    de_log_ring_dump(400, "before the exception");
    de_log("==== END OF EXCEPTION REPORT ====");
    de_log_commit();
    trace_screen_and_wait(w);
}

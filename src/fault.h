/* fault.h - exception handler install (fault.c / fault_entry.S). */
#ifndef FAULT_H
#define FAULT_H
#include <pspdebug.h>
int  de_fault_install(void);
void de_fault_report(PspDebugRegBlock *regs) __attribute__((noreturn));
#endif

/* bios_names.c - names of the Sony BIOS A0/B0/C0 functions, so that every logged call reads "A0:3F printf" instead of a bare number.
 * Standard PlayStation kernel function tables; entries not listed are labelled "?". */
#include <stdio.h>
#include "bios_calls.h"

static char g_label[3][256][16];
#define A 0
#define B 1
#define C 2
static const struct { int t, f; const char *n; } k_names[] = {
    {A,0x00,"FileOpen"},{A,0x01,"FileSeek"},{A,0x02,"FileRead"},{A,0x03,"FileWrite"},{A,0x04,"FileClose"},{A,0x05,"FileIoctl"},{A,0x06,"exit"},
    {A,0x0a,"todigit"},{A,0x0b,"atof"},{A,0x0c,"strtoul"},{A,0x0d,"strtol"},{A,0x0e,"abs"},{A,0x0f,"labs"},{A,0x10,"atoi"},{A,0x11,"atol"},{A,0x12,"atob"},
    {A,0x13,"setjmp"},{A,0x14,"longjmp"},{A,0x15,"strcat"},{A,0x16,"strncat"},{A,0x17,"strcmp"},{A,0x18,"strncmp"},{A,0x19,"strcpy"},{A,0x1a,"strncpy"},
    {A,0x1b,"strlen"},{A,0x1c,"index"},{A,0x1d,"rindex"},{A,0x1e,"strchr"},{A,0x1f,"strrchr"},{A,0x20,"strpbrk"},{A,0x21,"strspn"},{A,0x22,"strcspn"},
    {A,0x23,"strtok"},{A,0x24,"strstr"},{A,0x25,"toupper"},{A,0x26,"tolower"},{A,0x27,"bcopy"},{A,0x28,"bzero"},{A,0x29,"bcmp"},{A,0x2a,"memcpy"},
    {A,0x2b,"memset"},{A,0x2c,"memmove"},{A,0x2d,"memcmp"},{A,0x2e,"memchr"},{A,0x2f,"rand"},{A,0x30,"srand"},{A,0x31,"qsort"},{A,0x32,"strtod"},
    {A,0x33,"malloc"},{A,0x34,"free"},{A,0x35,"lsearch"},{A,0x36,"bsearch"},{A,0x37,"calloc"},{A,0x38,"realloc"},{A,0x39,"InitHeap"},{A,0x3a,"SystemErrorExit"},
    {A,0x3b,"std_in_getchar"},{A,0x3c,"std_out_putchar"},{A,0x3d,"std_in_gets"},{A,0x3e,"std_out_puts"},{A,0x3f,"printf"},{A,0x40,"SystemErrorUnresolvedException"},
    {A,0x41,"LoadExeHeader"},{A,0x42,"LoadExeFile"},{A,0x43,"DoExecute"},{A,0x44,"FlushCache"},{A,0x45,"init_a0_b0_c0_vectors"},{A,0x46,"GPU_dw"},
    {A,0x47,"gpu_send_dma"},{A,0x48,"SendGP1Command"},{A,0x49,"GPU_cw"},{A,0x4a,"GPU_cwp"},{A,0x4b,"send_gpu_linked_list"},{A,0x4c,"gpu_abort_dma"},
    {A,0x4d,"GetGPUStatus"},{A,0x4e,"gpu_sync"},{A,0x51,"LoadAndExecute"},{A,0x70,"_bu_init"},{A,0x71,"CdInit"},{A,0x72,"CdRemove"},
    {A,0x78,"CdAsyncSeekL"},{A,0x7c,"CdAsyncGetStatus"},{A,0x7e,"CdAsyncReadSector"},{A,0x81,"CdAsyncSetMode"},{A,0x90,"CdromIoIrqFunc1"},
    {A,0x96,"AddCDROMDevice"},{A,0x97,"AddMemCardDevice"},{A,0x98,"AddDuartTtyDevice"},{A,0x99,"AddDummyTtyDevice"},{A,0x9c,"SetConf"},{A,0x9d,"GetConf"},
    {A,0x9f,"SetMem"},{A,0xa0,"_boot"},{A,0xa1,"SystemError"},{A,0xa2,"EnqueueCdIntr"},{A,0xa3,"DequeueCdIntr"},{A,0xa5,"ReadSector"},{A,0xa6,"get_cd_status"},
    {A,0xab,"_card_info"},{A,0xac,"_card_load"},{A,0xae,"_card_clear"},{A,0xb4,"GetSystemInfo"},
    {B,0x00,"alloc_kernel_memory"},{B,0x01,"free_kernel_memory"},{B,0x02,"init_timer"},{B,0x03,"get_timer"},{B,0x04,"enable_timer_irq"},
    {B,0x05,"disable_timer_irq"},{B,0x06,"restart_timer"},{B,0x07,"DeliverEvent"},{B,0x08,"OpenEvent"},{B,0x09,"CloseEvent"},{B,0x0a,"WaitEvent"},
    {B,0x0b,"TestEvent"},{B,0x0c,"EnableEvent"},{B,0x0d,"DisableEvent"},{B,0x0e,"OpenThread"},{B,0x0f,"CloseThread"},{B,0x10,"ChangeThread"},
    {B,0x12,"InitPad"},{B,0x13,"StartPad"},{B,0x14,"StopPad"},{B,0x15,"OutdatedPadInitAndStart"},{B,0x16,"OutdatedPadGetButtons"},
    {B,0x17,"ReturnFromException"},{B,0x18,"SetDefaultExitFromException"},{B,0x19,"SetCustomExitFromException"},{B,0x20,"UnDeliverEvent"},
    {B,0x32,"FileOpen"},{B,0x33,"FileSeek"},{B,0x34,"FileRead"},{B,0x35,"FileWrite"},{B,0x36,"FileClose"},{B,0x37,"FileIoctl"},{B,0x38,"exit"},
    {B,0x3a,"FileGetc"},{B,0x3b,"FilePutc"},{B,0x3c,"std_in_getchar"},{B,0x3d,"std_out_putchar"},{B,0x3e,"std_in_gets"},{B,0x3f,"std_out_puts"},
    {B,0x40,"chdir"},{B,0x41,"FormatDevice"},{B,0x42,"firstfile"},{B,0x43,"nextfile"},{B,0x44,"FileRename"},{B,0x45,"FileDelete"},{B,0x46,"FileUndelete"},
    {B,0x47,"AddDevice"},{B,0x48,"RemoveDevice"},{B,0x49,"PrintInstalledDevices"},{B,0x4a,"InitCard"},{B,0x4b,"StartCard"},{B,0x4c,"StopCard"},
    {B,0x4e,"_card_write"},{B,0x4f,"_card_read"},{B,0x50,"_new_card"},{B,0x51,"Krom2RawAdd"},{B,0x56,"GetC0Table"},{B,0x57,"GetB0Table"},
    {B,0x58,"_card_chan"},{B,0x5b,"ChangeClearPad"},
    {C,0x00,"EnqueueTimerAndVblankIrqs"},{C,0x01,"EnqueueSyscallHandler"},{C,0x02,"SysEnqIntRP"},{C,0x03,"SysDeqIntRP"},{C,0x04,"get_free_EvCB_slot"},
    {C,0x05,"get_free_TCB_slot"},{C,0x06,"ExceptionHandler"},{C,0x07,"InstallExceptionHandlers"},{C,0x08,"SysInitMemory"},{C,0x09,"SysInitKernelVariables"},
    {C,0x0a,"ChangeClearRCnt"},{C,0x0b,"SystemError"},{C,0x0c,"InitDefInt"},{C,0x0d,"SetIrqAutoAck"},{C,0x12,"InstallDevices"},{C,0x13,"FlushStdInOutPut"},
    {C,0x15,"tty_cdevinput"},{C,0x16,"tty_cdevscan"},{C,0x17,"tty_circgetc"},{C,0x18,"tty_circputc"},{C,0x19,"ioabort"},{C,0x1a,"set_card_find_mode"},
    {C,0x1b,"KernelRedirect"},{C,0x1c,"AdjustA0Table"},{C,0x1d,"get_card_find_mode"},
};
void bios_names_init(void)
{
    static const char tab[3] = { 'A', 'B', 'C' };
    for (int t = 0; t < 3; t++) for (int f = 0; f < 256; f++) snprintf(g_label[t][f], sizeof g_label[t][f], "%c0:%02X ?", tab[t], f);
    for (unsigned i = 0; i < sizeof k_names / sizeof k_names[0]; i++)
        snprintf(g_label[k_names[i].t][k_names[i].f], sizeof g_label[0][0], "%c0:%02X %.9s", tab[k_names[i].t], k_names[i].f, k_names[i].n);
}
const char *bios_label(unsigned table, unsigned function)
{
    const unsigned t = table == 0xa0 ? 0 : table == 0xb0 ? 1 : table == 0xc0 ? 2 : 3;
    if (t == 3) return "??:?? bad-table";
    return g_label[t][function & 255];
}

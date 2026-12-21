# Trace / crash logging

Everything lands in `de_log.txt` next to the EBOOT (host0:/ under PSPLINK, also streamed to the PSPLINK console).
Every line: `seconds.millis #global-sequence text`. Written one `sceIoWrite` per line; the monitor reopens the file every 2 s.

| Piece | File | What it gives |
|---|---|---|
| Log + flight recorder | de_log.c/h | `de_log()` always written. `de_trace()` goes into a 3072-event ring and is written live while its category has budget (then 1 in 256). Ring is dumped on crash / fatal / stall / game return. |
| Address knowledge | trace.c/h | Loader registers every window; any address is shown as `region+off (guest ...)`; addresses that look like unrelocated guest pointers are named as such. |
| Crash report | fault.c, fault_entry.S | Private stack. Prints exception kind, EPC, BadVAddr (classified), faulting instruction (+ effective address, UNPATCHED GTE/COP0 flagged), registers, code around the fault with guest addresses, stack, call chain (return addresses preceded by jal/jalr), ring tail, memory. Then shows the tail on screen and waits for HOME. |
| Fatal stops | trace_fatal() | Same report for "no device at ...", "BIOS call not implemented". |
| Monitor | monitor.c | Own thread: POST-code changes, game-thread state, all counters, last device access, last BIOS call, STALL notice after 3 s without events (+ ring tail), polling-loop repeat count. |
| Loader audit | loader.c | ROM CRC-32 vs expected, region map, relocation/trap counts, and an audit listing `lui`/`j`/`jal` that still look unrelocated. |
| Subsystems | bios_calls.c, hwtrap.c, devices.c, data_rom.c, rom.c, gpu_*.c | Every BIOS call (named, args, caller ra, return), every device access (device, width, address, value, guest pc; repeats collapsed), DMA/OT walks, GP0/GP1, per-frame GPU stats, GE present, ROM bank loads with timing. |

Reading a crash: run `python3 tools/crashdecode.py de_log.txt` - it prints the report head and the original disassembly around every guest address in it.
Limits: a hang inside native code that touches no trapped device has no PC (user mode cannot read another thread's context); the STALL line and the last ring event bracket it.

## [PERF] line (src/perf.c)
One line per second: `ms/frame: total= guest= gte= hw= gp= dma= bios= irq= vsync= ge= tex= vram= gesync= present= rom= log= probe=`, then `sum=` (must equal total), `preempt=` (time the game thread was not scheduled), per-frame trap counts and primitive counts.
Exclusive buckets (nested switches charge the inner bucket only). guest = native game code + trampolines. vsync/gesync/present are blocked-waiting. probe = estimated cost of the profiler's own timestamp reads, already removed from guest.

### Detail lines (same second)
- `[PERF-GUEST]` top-10 guest hot sites, ms/frame (timed frames): guest time that ran *before* a trapped access or hook call is charged to that guest address. `python3 tools/perfsyms.py de_log.txt` sums them per routine.
- `[PERF-GE] batch cuts/frame:` why batches were cut (tex-image, tex-clut, tex-page, tex-offset, blend, textured, prim, cap, env, image-upload, present). Each cut = one GE draw call.
- `[PERF-GE] GE time on N probe frames:` frames with `frame % 8 == 4` finish+sync every batch: GE ms/frame per category (tex-T4/T8/15bit, flat, line, -semi) with draws, kilo-pixels (triangle area, console px) and ns/px; `floor` = per-batch submit overhead. Probe frames run slower than normal.
- `[PERF-GE] worst batches:` `[us verts px kind pPAGE cX,Y]`; page = px | py<<4 | mode<<8.
- Buckets `ge` (submit/flush) and `gebuild` (texture lookup + vertex build) split the old ge bucket; `tex` is the bind.

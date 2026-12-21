# PSP build (PSPSDK). Use:  make -j$(nproc)   (or tools/psplink/run.sh for the PSPLINK loop)
TARGET = DancingEyes
KDIR = kernel
KBUILD = kernel_build
OBJS = main.o rom.o rom_codec.o bios_calls.o kernel_traps.o bios_printf.o de_log.o reloc_apply.o image_relocs.o loader.o guest_call.o devices.o data_rom.o hwtrap.o image_hwsites.o gte.o gte_matrix_vfpu.o gte_fast.o gte_native.o image_gtesites.o gpu_images.o gpu_libgpu.o gpu_ge.o gpu_prim.o trace.o fault.o fault_entry.o monitor.o bios_names.o memory_meter.o perf.o hook_prof_table.o input.o sound_sas.o c76_track.o c76_voice.o kernel_bridge.o $(KBUILD)/dekernel_embedded.o $(KBUILD)/dekernel_imports.o
INCDIR = .
CFLAGS = -O2 -G0 -Wall
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti
ASFLAGS = $(CFLAGS)
LIBDIR =
LDFLAGS =
# miniz (psp-packages, group psp-libraries) reads the ROM zip.  Check: psp-pacman -Q miniz ; psp-pkg-config --cflags --libs miniz
CFLAGS += $(shell psp-pkg-config --cflags miniz 2>/dev/null)
LIBS = -lminiz -lpspsdk -lpspdebug -lpspgu -lpspgum -lpspdisplay -lpspge -lpspctrl -lpspsascore -lpspaudio
# PRX output so PSPLINK can ldstart it (tools/psplink/run.sh). EBOOT.PBP is the standalone build.
BUILD_PRX = 1
PSP_FW_VERSION = 371
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Dancing Eyes PSP
PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

# ---- kernel bridge: dekernel.prx is built here, embedded in the EBOOT (xxd -i) and extracted + loaded at run time (kernel_bridge.c) ----
# Same scheme as Links' kirkrng.prx.  The game itself stays a user-mode module.
EXTRA_CLEAN += $(KBUILD)
$(KBUILD):
	mkdir -p $(KBUILD)
$(KBUILD)/dekernel_exports.c: $(KDIR)/dekernel_exports.exp | $(KBUILD)
	psp-build-exports -b $< > $@
$(KBUILD)/dekernel.elf: $(KDIR)/dekernel_main.c $(KDIR)/dekernel_exception_asm.S kernel_bridge.h $(KBUILD)/dekernel_exports.c
	psp-gcc -Os -G0 -Wall -Wno-narrowing -I$(PSPSDK)/include -I$(KDIR) -nostartfiles -Wl,-q -Wl,-T$(PSPSDK)/lib/linkfile.prx \
		-Wl,-zmax-page-size=128 -Wl,--strip-all $(KDIR)/dekernel_main.c $(KDIR)/dekernel_exception_asm.S $(KBUILD)/dekernel_exports.c \
		-L$(PSPSDK)/lib -lpspkernel -o $@
$(KBUILD)/dekernel.prx: $(KBUILD)/dekernel.elf
	psp-prxgen $< $@
	psp-fixup-imports $@
$(KBUILD)/dekernel_embedded.c: $(KBUILD)/dekernel.prx
	cd $(KBUILD) && xxd -i dekernel.prx > dekernel_embedded.c
$(KBUILD)/dekernel_embedded.o: $(KBUILD)/dekernel_embedded.c
	psp-gcc -Os -G0 -c $< -o $@
# psp-build-exports -s writes <library>.S into the current directory
$(KBUILD)/dekernel.S: $(KDIR)/dekernel_exports.exp | $(KBUILD)
	cd $(KBUILD) && psp-build-exports -s $(abspath $<)
$(KBUILD)/dekernel_imports.o: $(KBUILD)/dekernel.S
	psp-gcc -I$(PSPSDK)/include -I$(PSPSDK)/lib -c $< -o $@

# the allocator probe must stay real malloc/free calls (as in Links): with the builtin semantics GCC removes the pair and compiles the probe into an endless loop
memory_meter.o: CFLAGS += -fno-builtin-malloc -fno-builtin-calloc -fno-builtin-realloc -fno-builtin-free

# GTE fast path runs between guest instructions: keep it off every guest scratch register (v0 v1 a1-a3 t0-t9); the trampoline saves at/a0/ra/k0 only
GTE_FIXED = '-ffixed-$$2' '-ffixed-$$3' '-ffixed-$$5' '-ffixed-$$6' '-ffixed-$$7' '-ffixed-$$8' '-ffixed-$$9' '-ffixed-$$10' '-ffixed-$$11' '-ffixed-$$12' '-ffixed-$$13' '-ffixed-$$14' '-ffixed-$$15' '-ffixed-$$24' '-ffixed-$$25' -mno-check-zero-division -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns
gte_fast.o: CFLAGS += $(GTE_FIXED)

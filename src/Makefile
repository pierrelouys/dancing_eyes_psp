# PSP build (PSPSDK). Use:  make -j$(nproc)   (or tools/psplink/run.sh for the PSPLINK loop)
TARGET = DancingEyes
KDIR = kernel
KBUILD = kernel_build
OBJS = main.o rom.o rom_codec.o bios_calls.o kernel_traps.o bios_printf.o de_log.o reloc_apply.o image_relocs.o loader.o guest_call.o devices.o data_rom.o hwtrap.o image_hwsites.o gte.o gte_matrix_vfpu.o gte_fast.o gte_native.o image_gtesites.o gpu_images.o gpu_libgpu.o gpu_ge.o gpu_prim.o gme.o gme_exec.o trace.o fault.o fault_entry.o monitor.o bios_names.o memory_meter.o perf.o hook_prof_table.o input.o hiscore.o pause.o history.o font_fallback.o font_stubs.o history_text.o sound.o snd_engine.o c76_track.o c76_voice.o kernel_bridge.o $(ME_OBJS) $(KBUILD)/dekernel_embedded.o $(KBUILD)/dekernel_imports.o $(PROF_OBJS)
# logging (trace, profiler, memory sampler, stall monitor), 1 = on, 0 = off.  make LOG=0
LOG ?= 1
EXTRA_CLEAN = .logflags .profflags
# psp-gprof build (tools/psplink/run.sh turns it on).  make PROF=1
PROF ?= 0
# with PROF=1: also report function returns to the sampler (src/gprof_rt.c).  make PROF=1 PROF_EXITS=1
PROF_EXITS ?= 0
# Media Engine sound: MIST (third_party/me-mist, MIT; not in psp-packages) over psp-packages libmecore, and its kernel helper kcall.prx, built here and embedded
MIST_DIR = ../third_party/me-mist
ME_OUT = me_build
ME_OBJS = me_audio.o me_audio_task.o $(MIST_DIR)/me-mist.o $(MIST_DIR)/me-mist-kcall.o $(MIST_DIR)/me-mist-utils.o $(ME_OUT)/embedded.o $(ME_OUT)/kcall.o
INCDIR = . $(MIST_DIR)
CFLAGS = -O2 -G0 -Wall
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti
ASFLAGS = $(CFLAGS)
LIBDIR =
LDFLAGS =
# All sceRtc stubs must come out of -lpsprtc in one pass, or psp-fixup-imports reports "stubs out of order": history.c needs one there,
# and cglue's utime() (pulled in by miniz) asks for sceRtcSetTime_t only later, from the toolchain's own libraries.
LDFLAGS += -Wl,-u,sceRtcSetTime_t
ifeq ($(PROF),1)
PGFLAG = -pg
CFLAGS += $(PGFLAG) -g -DDE_PROF
LDFLAGS += -pg
PROF_OBJS = gprof_rt.o
ifeq ($(PROF_EXITS),1)
INSTR = -finstrument-functions -finstrument-functions-exclude-file-list=.h
CFLAGS += $(INSTR) -DDE_PROF_EXITS
endif
endif
# miniz (psp-packages, group psp-libraries) reads the ROM zip.  Check: psp-pacman -Q miniz ; psp-pkg-config --cflags --libs miniz
CFLAGS += $(shell psp-pkg-config --cflags miniz 2>/dev/null)
# build.mak itself appends -lpspdebug -lpspdisplay -lpspge -lpspctrl (and the network libs, dropped below)
# pause menu HISTORY page: intraFont (psp-packages libintrafont, CC BY-SA 3.0).  Check: psp-pacman -Q libintrafont
LIBS = -lminiz -lintrafont -lme-core -lpspsdk -lpspgu -lpsppower -lpspaudio -lpsprtc -lm
ifeq ($(PROF),1)
LIBS += -lpspprof            # _mcount only: gprof_rt.o defines everything else in it
endif
# PRX output so PSPLINK can ldstart it (tools/psplink/run.sh). EBOOT.PBP is the standalone build.
BUILD_PRX = 1
PSP_FW_VERSION = 371
# the standard 24 MiB user partition on every model, Slim included: PARAM.SFO MEMSIZE=0, no extended memory
PSP_LARGE_MEMORY = 0
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Dancing Eyes PSP
# XMB icon, 144x80 PNG
PSP_EBOOT_ICON = ICON0.PNG
PSP_EBOOT_PIC1 = PIC1.PNG
PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

# make FPS=1: frame-rate counter only (perf.c), written to fps.txt
FPS ?= 0
perf.o: CFLAGS += -DFPS=$(FPS)
perf.o: .fpsflags
.fpsflags: FORCEFPS
	@echo '$(FPS)' | cmp -s - $@ || echo '$(FPS)' > $@
FORCEFPS:
EXTRA_CLEAN += .fpsflags
# the game has no networking.  Recipes expand LIBS when they run, so filtering after the include works
LIBS := $(filter-out -lpspnet -lpspnet_apctl,$(LIBS))
# repack when the icon changes (must stay below the include so it is not the default goal)
EBOOT.PBP: $(PSP_EBOOT_ICON) $(PSP_EBOOT_PIC1)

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

# the GTE fast path runs between guest instructions: an mcount call there would overwrite guest registers
# (build.mak flattens CFLAGS with :=, so -pg has to be filtered out of the result; keep this above the GTE_FIXED line)
gte_fast.o gte_matrix_vfpu.o gprof_rt.o fault.o: CFLAGS := $(filter-out -pg $(INSTR),$(CFLAGS))
# everything is rebuilt when PROF changes
$(OBJS): .profflags
.profflags: FORCE
	@echo '$(PROF) $(PROF_EXITS)' | cmp -s - $@ || echo '$(PROF) $(PROF_EXITS)' > $@

# history.txt -> C array (history_txt, history_txt_len)
EXTRA_CLEAN += history_text.c
history_text.c: history.txt
	xxd -i history.txt > $@

# de_log.o takes the log flag, and is rebuilt when it changes
de_log.o: CFLAGS += -DLOG=$(LOG)
de_log.o: .logflags
.logflags: FORCE
	@echo '$(LOG)' | cmp -s - $@ || echo '$(LOG)' > $@
FORCE:

# ---- Media Engine ----
# code that runs on the ME: no -pg / function instrumentation (mcount would run there), no PIC
me_audio.o me_audio_task.o gme_exec.o snd_engine.o c76_track.o c76_voice.o $(MIST_DIR)/me-mist.o $(MIST_DIR)/me-mist-kcall.o $(MIST_DIR)/me-mist-utils.o: CFLAGS := $(filter-out -pg $(INSTR),$(CFLAGS)) -fno-pic -fno-tree-loop-distribute-patterns
EXTRA_CLEAN += $(ME_OUT)
$(ME_OUT):
	mkdir -p $(ME_OUT)
$(ME_OUT)/exports.c: $(MIST_DIR)/kernel/exports.exp | $(ME_OUT)
	psp-build-exports -b $< > $@
$(ME_OUT)/kcall.S: $(MIST_DIR)/kernel/exports.exp | $(ME_OUT)
	cd $(ME_OUT) && psp-build-exports -s $(abspath $<)
$(ME_OUT)/kmain.o: $(MIST_DIR)/kernel/kcall-prx.c | $(ME_OUT)
	psp-gcc -I$(MIST_DIR) -I$(PSPSDK)/include -Wno-narrowing -fsingle-precision-constant -Os -G0 -Wall -c $< -o $@
$(ME_OUT)/kexports.o: $(ME_OUT)/exports.c
	psp-gcc -I$(MIST_DIR) -I$(PSPSDK)/include -Os -G0 -c $< -o $@
$(ME_OUT)/mestub.o: $(MIST_DIR)/kernel/sceMeCore_driver.S | $(ME_OUT)
	psp-gcc -I$(PSPSDK)/include -I$(PSPSDK)/lib -c $< -o $@
$(ME_OUT)/kcall.elf: $(ME_OUT)/kmain.o $(ME_OUT)/kexports.o $(ME_OUT)/mestub.o
	psp-gcc -nostartfiles -Wl,-q -Wl,-T$(PSPSDK)/lib/linkfile.prx -Wl,-zmax-page-size=128 -Wl,--strip-all $^ -lpspkernel -o $@
$(ME_OUT)/kcall.prx: $(ME_OUT)/kcall.elf
	psp-prxgen $< $@
	psp-fixup-imports $@
$(ME_OUT)/embedded.c: $(ME_OUT)/kcall.prx ../tools/embed_prx.py
	python3 ../tools/embed_prx.py $< $@
$(ME_OUT)/embedded.o: $(ME_OUT)/embedded.c
	psp-gcc -Os -G0 -c $< -o $@
$(ME_OUT)/kcall.o: $(ME_OUT)/kcall.S
	psp-gcc -I$(PSPSDK)/include -I$(PSPSDK)/lib -c $< -o $@

# under PSPLINK host0:/ is this folder: the game reads the ROM zip from here
$(shell [ -f danceyes.zip ] || cp ../rom/danceyes.zip . 2>/dev/null)

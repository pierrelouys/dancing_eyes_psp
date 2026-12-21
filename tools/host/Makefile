# Host-side test tool (gcc on the PC, NOT the PSP toolchain). Builds with ASan+UBSan so memory errors in the shared
# ROM-loading code show up here instead of as a crash on the PSP.   make -j$(nproc)
MINIZ_DIR ?= ../../third_party/miniz
SRC = ../../src
CFLAGS = -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer -I$(MINIZ_DIR) -I$(SRC)
romtest: romtest.c $(SRC)/rom.c $(SRC)/rom_codec.c $(SRC)/assets.c $(SRC)/dpk.c $(wildcard $(MINIZ_DIR)/miniz*.c)
	$(CC) $(CFLAGS) -o $@ $^
clean:
	rm -f romtest

#!/bin/sh
# check_fast_objs.sh - after a PSP build: gte_fast.o / gte_matrix_vfpu.o must not use guest scratch registers or call anything but their own helpers.
# usage: tools/check_fast_objs.sh   (run in src/ after make)
for o in gte_fast.o gte_matrix_vfpu.o; do
  psp-objdump -d $o | grep -E '\$(v0|v1|a1|a2|a3|t[0-9]),' | grep -v -E 'mfv|mtv' && echo "FAIL: $o uses a guest scratch register"
  psp-objdump -dr $o | grep -E 'R_MIPS_26' | grep -v -E 'gte_vfpu|gte_fast' && echo "FAIL: $o calls outside code"
done; echo checked

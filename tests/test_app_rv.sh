#!/bin/sh
# The Pocket app as RISC-V code in an emulator must give the same picture and sound as on the PC. Run test_app.sh first.
cd "$(dirname "$0")/.."; W=${APP_TMP:-build/app}; S=pocket/sdk/src/sdk; LIB=$(ls src/*.c | grep -v main.c)
D="-O2 -DGM_REAL32 -DSND_ASYNC -DNO_FASTRAM -ffp-contract=off -w -I tests/fake_of"
gcc $D -I $S/include -o $W/app_pc $LIB pocket/gmrt/main.c -lm &
riscv64-unknown-elf-gcc -march=rv32imafc -mabi=ilp32f -ffunction-sections -fdata-sections -nostdinc -isystem $S/musl/include $D -I $S/include -nostdlib -static -T $S/app.ld -L$S/musl/lib -Wl,--gc-sections -Wl,--no-warn-rwx-segments $S/musl/lib/crt1.o $S/musl/lib/crti.o $S/musl/lib/crtn.o -o $W/app_rv $LIB pocket/gmrt/main.c -Wl,--start-group -lc -lm -lgcc -Wl,--end-group || exit 1
wait; cd $W; export FAKE_FRAMES=600 FAKE_KEYS=10+3,56+4,58-4,120+4,122-4,190+4,192-4,250+4,252-4
rm -f save_0; FAKE_PIC=pc.ppm ./app_pc 2> pc.txt > /dev/null; rm -f save_0; FAKE_PIC=rv.ppm qemu-riscv32 ./app_rv 2> rv.txt > /dev/null
cat pc.txt rv.txt; cmp pc.ppm rv.ppm && cmp pc.txt rv.txt && echo "ok: RISC-V and PC agree"

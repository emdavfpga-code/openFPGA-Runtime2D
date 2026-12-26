#!/bin/sh
# Builds the speed test for the PC, for a RISC-V emulator and for the Pocket. Run in WSL Ubuntu.
# The PC run (32-bit reals) supplies the expected answers; the emulator run must reproduce them.
set -e
cd "$(dirname "$0")/.."; O=build/pocket; S=pocket/sdk/src/sdk; mkdir -p $O
python3 tests/bench_games.py $O/games.h; mkdir -p build/demo; python3 tests/demo_game.py build/demo/demo.win
LIB=$(ls src/*.c | grep -v main.c | tr "\n" " "); SRC="$LIB pocket/gmspeed/bench.c"; F="-O2 -DGM_REAL32 -ffp-contract=off -I$O"
N=$(grep -c '^static const uint8_t game_' $O/games.h)
echo "static const uint32_t expect[$N][2] = {{0}};" > $O/expect.h
gcc $F -DBENCH_POSIX -o $O/bench_pc $SRC -lm
$O/bench_pc > /dev/null 2> $O/answers.txt || true
{ echo "static const uint32_t expect[$N][2] = {"; cat $O/answers.txt; echo "};"; } > $O/expect.h
test "$(grep -c 0x $O/answers.txt)" = "$N"
gcc $F -DBENCH_POSIX -o $O/bench_pc $SRC -lm
A="-DSND_ASYNC"
RV="riscv64-unknown-elf-gcc -march=rv32imafc -mabi=ilp32f -ffunction-sections -fdata-sections -falign-functions=64 -falign-loops=8 -fno-tree-loop-distribute-patterns -nostdinc -isystem $S/musl/include $F"
L="-nostdlib -static -T $S/app.ld -L$S/musl/lib -Wl,--gc-sections -Wl,--no-warn-rwx-segments $S/musl/lib/crt1.o $S/musl/lib/crti.o $S/musl/lib/crtn.o"
E="-Wl,--start-group -lc -lm -lgcc -Wl,--end-group"
$RV -DBENCH_POSIX -DNO_FASTRAM $L -o $O/bench_qemu.elf $SRC $E &
$RV -I$S/include $L -o $O/gmspeed.elf $SRC $S/of_init.c $E &
$RV $A -Wall -Wextra -Wno-unused-parameter -Wno-misleading-indentation -I$S/include $L -o $O/gmrt.elf $LIB pocket/gmrt/main.c $S/of_init.c $E
wait
echo "== PC"; $O/bench_pc 2>/dev/null
echo "== RISC-V emulator (speeds mean nothing here)"; qemu-riscv32 $O/bench_qemu.elf 2>/dev/null
riscv64-unknown-elf-size $O/gmspeed.elf $O/gmrt.elf

#!/bin/sh
# Build, then run every test at the same time (about a minute). Leaks are ignored because the program exits right after a run.
cd "$(dirname "$0")/.."; export ASAN_OPTIONS=detect_leaks=0:allocator_may_return_null=1 FUZZ_SECONDS=${FUZZ_SECONDS:-15}
make -s -j6 all || exit 1; O=$(mktemp -d); gcc -O1 -fsanitize=address,undefined -w -o $O/save tests/test_save.c || exit 1; gcc -O1 -fsanitize=address,undefined -w -o $O/savepack tests/test_savepack.c || exit 1
job() { n=$1; shift; "$@" > $O/$n.log 2>&1; echo $? > $O/$n.rc; }
job phys python3 tests/test_phys.py & job pics python3 tests/test_pics.py & job save $O/save & job savepack $O/savepack & job script python3 tests/run.py & job draw python3 tests/test_draw.py & job data python3 tests/test_data.py & job core python3 tests/test_core2.py & job seq python3 tests/test_seq.py & job misc python3 tests/test_misc.py & job shader python3 tests/test_shader.py & job part python3 tests/test_part.py & job big python3 tests/test_big.py & job spr python3 tests/test_spr.py & job pictures python3 tests/test_media.py pictures & job sounds python3 tests/test_media.py sounds & job pages python3 tests/test_media.py pages & job riscv python3 tests/test_media.py riscv & job app sh tests/test_app.sh &
wait; python3 tests/fuzz_demo.py $FUZZ_SECONDS > $O/fuzz.log 2>&1; echo $? > $O/fuzz.rc; bad=0
for n in save savepack pics script core draw misc shader part phys seq big spr data pictures sounds pages riscv app fuzz; do r=$(cat $O/$n.rc); [ "$r" = 0 ] || bad=1; echo "== $n: $([ "$r" = 0 ] && echo passed || echo FAILED)"; [ "$r" = 0 ] && tail -3 $O/$n.log || tail -25 $O/$n.log; done
exit $bad

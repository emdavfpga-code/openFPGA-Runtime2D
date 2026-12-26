#!/bin/sh
# Tests the Pocket app with a stand-in for openfpgaOS: plays the demo, checks picture, sound, saves and error screens.
cd "$(dirname "$0")/.."; T=$(pwd); W=${APP_TMP:-build/app}; mkdir -p $W; I="-I tests/fake_of -I pocket/sdk/src/sdk/include"; LIB=$(ls src/*.c | grep -v main.c)
D="-DGM_REAL32 -DSND_ASYNC -ffp-contract=off"
gcc -O2 $D -w $I -fsanitize=address,undefined -fno-sanitize-recover=undefined -o $W/app $LIB pocket/gmrt/main.c -lm || exit 1
export ASAN_OPTIONS=detect_leaks=0; python3 tests/demo_game.py $W/slot4 || exit 1; cd $W; rm -f save_0; bad=0
ok() { if [ "$1" = 0 ]; then echo "ok: $2"; else echo "FAIL: $2"; bad=1; fi; }
# right held, jumps over the gap and onto the low wall, then falls into nothing: button numbers from of_input_types.h
B=$(sed -n 's/.*OF_BTN_RIGHT *(1 << \([0-9]*\)).*/\1/p' $T/pocket/sdk/src/sdk/include/of_input_types.h); A=$(sed -n 's/.*OF_BTN_A *(1 << \([0-9]*\)).*/\1/p' $T/pocket/sdk/src/sdk/include/of_input_types.h)
FAKE_FRAMES=300 FAKE_PIC=play.ppm FAKE_KEYS=10+$B,56+$A,58-$A,120+$A,122-$A ./app > log 2> err; ok $? "plays 300 frames"; cat err; cp err err1
grep -q 'screen 320x240' err; ok $? "320 x 240 screen"; grep -q 'gaps 0' err; ok $? "sound never runs dry"; ! grep -q 'loudest 0,' err; ok $? "sounds play"
FAKE_FRAMES=2500 FAKE_KEYS=10+$B,56+$A,58-$A,120+$A,122-$A,190+$A,192-$A,250+$A,252-$A ./app > log 2> err; ok $? "plays 2500 frames"; cat err
: > empty; mv slot4 good; ./app > log 2>&1; grep -q 'No game found' log; ok $? "message without a game"
head -c 3000 good > slot4; ./app > log 2>&1; grep -q 'Cannot use this game' log; ok $? "message for a damaged game"
sum=$(sed -n 's/.*checksum/checksum/p' err1); python3 $T/tests/demo_game.py slot4 big; rm -f save_0; FAKE_FRAMES=300 FAKE_PIC=big.ppm FAKE_KEYS=10+$B,56+$A,58-$A,120+$A,122-$A ./app > log 2> err; ok $? "plays a 40 MB game"; cat err; grep 'Game file' log
cmp -s play.ppm big.ppm; ok $? "same picture as the small one"; grep -q "$sum" err; ok $? "same sound as the small one"; mv good slot4 2>/dev/null
exit $bad

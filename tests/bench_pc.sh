#!/bin/sh
cd "$(dirname "$0")/.."
for g in arith arrays calls platform; do for e in gmrun gmrun32; do echo "$g $e"; ./build/$e run build/bench/$g.win 600 2>&1 | tail -2; done; done

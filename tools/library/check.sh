#!/bin/sh
# Checks a release ZIP against the openFPGA Library: sh tools/library/check.sh FILE.zip
# inventory_check.py is an unchanged copy from github.com/mattpannella/openfpga-library-skill
# (3ff95618f10e, MIT, see LICENSE here). It asks for an MRA beside every instance JSON. MRAs
# describe arcade ROMs, and this core has none, so only that message is let through.
out=$(python3 "$(dirname "$0")/inventory_check.py" "$1" 2>&1); echo "$out"
echo "$out" | grep -q 'error(s),' || { echo "the check did not finish"; exit 1; }
if echo "$out" | grep '^ERROR' | grep -v 'no MRA beside it'; then echo "fix the errors above"; exit 1; fi
echo "library check passed (MRA message does not apply: not an arcade core)"

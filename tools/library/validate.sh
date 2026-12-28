#!/bin/sh
# Checks a release ZIP against Analogue's rules with openfpga-validator: sh tools/library/validate.sh FILE.zip
# Every openfpgaOS core gets the three messages below, also ones that are in the library (such as
# zenibako.Butterscotch). chip32_vm starts loader.bin, so it has to stay; the instance files have run on a
# Pocket without the other two. Any other message stops the release.
out=$(npx --yes openfpga-validator@latest check "$1" 2>&1); code=$?; echo "$out"
test $code = 0 && exit 0
errors=$(echo "$out" | grep 'Error:'); test -n "$errors" || { echo "the validator did not finish"; exit 1; }
rest=$(echo "$errors" | grep -vE "Error: [^ ]*(core|Assets/.*)\.json invalid: *$" |
  grep -vE "Error: (core\.cores\.0 Unrecognized key\(s\) in object: 'chip32_vm'|instance\.(data_path|memory_writes) Required) *$")
if [ -n "$rest" ]; then echo "fix these:"; echo "$rest"; exit 1; fi
echo "validator passed (only the known openfpgaOS messages)"

#!/bin/bash
set -eu
original=$(realpath "$1")
cd "$(dirname "$0")"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
mkdir "$t/mod"
cp -r "$original"/{menu.so,patch.bin,spawn.bin,lhm.bin,data.bin,anims.bin,data} "$t/mod/"
gcc -I ../src -O2 -maccumulate-outgoing-args -fno-strict-aliasing smoke.c -o "$t/test" -lcrypto -pthread
"$t/test" "$t/mod"
"$t/test" "$t/mod" wide

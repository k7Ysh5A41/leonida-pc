#!/bin/bash
set -eu
cd "$(dirname "$0")"
gcc -std=gnu17 -O2 -maccumulate-outgoing-args -fno-strict-aliasing -fPIC -fvisibility=hidden -shared -pthread -Wall -Wno-unused-function -Wno-format-truncation -Wl,-z,defs,-z,relro,-z,now k7.c -o ../leonidaCN/leonidaCN.so -lcrypto

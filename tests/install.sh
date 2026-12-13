#!/usr/bin/env bash
# Runs the installer against a temporary folder: needs LEONIDA_ELF (the original v0.6 loader).
set -euo pipefail
export TMPDIR=/var/tmp
cd "$(dirname "$0")/.."
work=$(mktemp -d /var/tmp/leonida-install.XXXXXX)
trap 'rm -rf "$work"' EXIT
go build -o "$work/install" .
fail() { if "$work/install" "$work" > "$work/out" 2>&1; then echo "expected failure: $1"; exit 1; fi; grep -q "$1" "$work/out"; }
fail "larp.exe not found"
touch "$work/larp.exe"
fail "LeonidaLoader_v0.6.elf not found"
echo junk > "$work/LeonidaLoader_v0.6.elf"
fail "checksum differs"
cp "${LEONIDA_ELF:?set LEONIDA_ELF}" "$work/LeonidaLoader_v0.6.elf"
"$work/install" "$work" | grep -q Installed
for f in menu.so anims.bin data.bin spawn.bin lhm.bin patch.bin patch.json; do test -s "$work/mods/leonida-v06/$f"; done
cmp "$work/mods/leonida-v06.dll" build/leonida-v06.dll
cmp "$work/mods/leonida-v06/menu.so" build/v06/menu.so
echo "install ok"

#!/usr/bin/env bash
set -euo pipefail
export TMPDIR=/var/tmp
cd "$(dirname "$0")/.."
work=$(mktemp -d /var/tmp/leonida-check.XXXXXX)
trap 'rm -rf "$work"' EXIT
cc -std=c17 -Wall -Wextra -Werror tests/test_compat.c -o "$work/compat"
"$work/compat"
cc -std=gnu17 -Wall -Wextra -Werror tests/test_files.c -o "$work/files" -lm
"$work/files"
cc -std=c17 -Wall -Wextra -Werror tests/test_keys.c -o "$work/keys"
"$work/keys"
cc -std=c17 -Wall -Wextra -Werror tests/test_text_entry.c -o "$work/entry"
"$work/entry"
cc -std=c17 -Wall -Wextra -Werror tests/test_pspad.c -o "$work/pspad"
"$work/pspad"
python3 tools/audit_v06.py "$@"
dir=build/v06
while (( $# )); do
    case $1 in
        --build) dir=$2; shift ;;
        --build=*) dir=${1#--build=} ;;
    esac
    shift
done
cc -std=c17 -Wall -Wextra -Werror tests/test_clip_names.c -o "$work/names"
"$work/names" "$dir/anims.bin"

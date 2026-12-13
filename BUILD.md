# Building

Needs Zig, Python 3, uv and Go on x86-64 Linux, and your own `LeonidaLoader_v0.6.elf` (kept outside the repository).

```sh
export LEONIDA_ELF=~/Downloads/LeonidaLoader_v0.6.elf
./build.sh               # build/leonida-v06.dll and build/v06/ (patch and menu files)
tests/check.sh           # unit tests and patch checks
./release.sh v0.6.0-x    # dist/: the Windows and Linux installers
```

Upload only the two installers. The menu files are never part of a release.

## Layout

- `src/` the DLL that loads the PS5 menu into LarpCity
- `tools/gen_v06.py` turns the PS5 menu into `patch.bin`; `tools/data/` holds the PS5 to Xbox address map
- `tests/` unit tests, `tests/install.sh` tests the installer

## Credits

Leonida Menu by AlexZero. The port draws on Kyty's menu loader, the GTAVI native database and Revenge's build-specific native metadata.

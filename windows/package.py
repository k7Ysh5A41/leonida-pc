"""Package the user's VODKA K7 binaries with the repository translation."""
import argparse
import hashlib
import json
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

HERE = Path(__file__).resolve().parent
LANG = "leonidaCN/data/leonida/lang/language.json"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path, help="Game directory containing VODKA/mods")
    parser.add_argument("output", type=Path, help="New ZIP file (must not exist)")
    args = parser.parse_args()
    mods = args.game / "VODKA" / "mods"
    files = {}
    for row in (HERE / "K7.sha256").read_text(encoding="utf-8").splitlines():
        expected, name = row.split()
        data = (mods / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != expected:
            parser.error(f"K7 checksum mismatch: {name}")
        files[name] = data
    files[LANG] = (HERE / "language.json").read_bytes()
    table = json.loads(files[LANG].decode("utf-8-sig"))
    if not isinstance(table, dict) or len(table) != 4413 or not all(
        isinstance(v, str) for v in table.values()
    ):
        parser.error("Expected 4413 translation entries")
    with ZipFile(args.output, "x", compression=ZIP_DEFLATED) as archive:
        for name, data in files.items():
            archive.writestr("VODKA/mods/" + name, data)
    print(f"Created {args.output} with {len(table)} translations")


if __name__ == "__main__":
    main()

from datetime import datetime
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]


def validate(version: str) -> tuple[int, int, int, int]:
    match = re.fullmatch(r"([0-9]+)\.([0-9]{2})\.([0-9]{4})", version)
    if match is None:
        raise ValueError("release version must be major.YY.MMDD")
    major, year2, month_day = int(match.group(1)), int(match.group(2)), int(match.group(3))
    month, day = divmod(month_day, 100)
    full_year = 2000 + year2
    datetime(full_year, month, day)
    return major, year2, month, day


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: update_version.py <major.YY.MMDD>", file=sys.stderr)
        return 2
    try:
        major, year2, month, day = validate(sys.argv[1])
    except (ValueError, OverflowError) as error:
        print(f"invalid release version: {error}", file=sys.stderr)
        return 2

    version = sys.argv[1]
    header = ROOT / "include/sulfur/version.h"
    text = header.read_text()
    text = re.sub(r"#define SULFUR_VERSION_MAJOR \d+", f"#define SULFUR_VERSION_MAJOR {major}", text)
    text = re.sub(r"#define SULFUR_VERSION_YEAR \d+", f"#define SULFUR_VERSION_YEAR {year2}", text)
    text = re.sub(r"#define SULFUR_VERSION_MONTH \d+", f"#define SULFUR_VERSION_MONTH {month}", text)
    text = re.sub(r"#define SULFUR_VERSION_DAY \d+", f"#define SULFUR_VERSION_DAY {day}", text)
    text = re.sub(r'#define SULFUR_VERSION_STRING "[^"]+"', f'#define SULFUR_VERSION_STRING "{version}"', text)
    header.write_text(text)

    module = ROOT / "MODULE.bazel"
    module_text = module.read_text()
    module_text = re.sub(r'(module\(\n    name = "sulfur",\n    version = ")[^"]+("[,]?)', rf"\g<1>{version}\g<2>", module_text)
    module.write_text(module_text)

    build = ROOT / "BUILD.bazel"
    build_text = build.read_text()
    build_text = re.sub(r'SULFUR_RELEASE_VERSION = "[^"]+"', f'SULFUR_RELEASE_VERSION = "{version}"', build_text)
    build_text = re.sub(r'SULFUR_RELEASE_MAJOR = "[^"]+"', f'SULFUR_RELEASE_MAJOR = "{major}"', build_text)
    build.write_text(build_text)
    print(version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

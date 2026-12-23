from datetime import datetime
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]


def validate(version: str) -> tuple[int, int, int, int]:
    match = re.fullmatch(r"([0-9]+)\.([0-9]{2})\.([0-9]{4})(?:\.([0-9]+))?", version)
    if match is None:
        raise ValueError("release version must be major.YY.MMDD or major.YY.MMDD.patch")
    major, year2, month_day = int(match.group(1)), int(match.group(2)), int(match.group(3))
    month, day = divmod(month_day, 100)
    full_year = 2000 + year2
    datetime(full_year, month, day)
    return major, year2, month, day


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: update_version.py <major.YY.MMDD[.patch]>", file=sys.stderr)
        return 2
    try:
        validate(sys.argv[1])
    except (ValueError, OverflowError) as error:
        print(f"invalid release version: {error}", file=sys.stderr)
        return 2

    version = sys.argv[1]
    module = ROOT / "MODULE.bazel"
    text = module.read_text()
    module.write_text(re.sub(r'(module\(\n    name = "sulfur",\n    version = ")[^"]+"',
                             rf'\g<1>{version}"', text, count=1))
    print(version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

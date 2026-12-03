from pathlib import Path
import sys

from distribution import declared_symbols

output, interfaces, *headers = map(Path, sys.argv[1:])
prefix, suffix = interfaces.read_text().split("  local:", 1)
exports = "".join(f"    {name};\n" for name in sorted(declared_symbols(headers)))
output.write_text(prefix + exports + "  local:" + suffix)

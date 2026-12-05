from pathlib import Path
import re
import sys


output, *sources = map(Path, sys.argv[1:])
notices = {}
for source in sorted(sources):
    text = source.read_text(errors="replace")
    for block in re.findall(r"/\*.*?\*/", text, re.DOTALL):
        lower = block.lower()
        if "copyright" in lower and ("permission" in lower or "redistribution" in lower):
            notices.setdefault(block.strip(), []).append(source.parent.name + "/" + source.name)
if not notices:
    raise SystemExit("No upstream source license notices found")
output.write_text("\n\n".join("\n".join(names) + "\n" + notice for notice, names in notices.items()) + "\n")

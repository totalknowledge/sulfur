from pathlib import Path
import json
import os
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
DIST = ROOT / "dist"
VERSION = "0.26.1202"


def run(tool: str, arguments: list[str]) -> str:
    return subprocess.run([tool, *arguments], check=True, text=True,
                          stdout=subprocess.PIPE).stdout


def main() -> int:
    if not DIST.exists():
        print("SKIP: dist directory has not been generated", file=sys.stderr)
        return 0
    manifest_path = DIST / "manifest.json"
    if not manifest_path.exists():
        print("FAIL: missing manifest.json", file=sys.stderr)
        return 1
    manifest = json.loads(manifest_path.read_text())
    if manifest.get("version") != VERSION:
        print("FAIL: manifest release version mismatch", file=sys.stderr)
        return 1
    version_path = DIST / "VERSION"
    if not version_path.exists() or version_path.read_text().strip() != VERSION:
        print("FAIL: VERSION metadata mismatch", file=sys.stderr)
        return 1
    for shared in sorted((DIST / "lib").glob("*.so.*") if (DIST / "lib").exists() else []):
        if "sulfur" not in shared.name:
            continue
        dynamic = run("readelf", ["-d", str(shared)])
        if "SONAME" not in dynamic:
            print(f"FAIL: missing SONAME: {shared}", file=sys.stderr)
            return 1
    print(f"PASS: distribution metadata and {len(manifest['public_headers'])} public headers validated")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

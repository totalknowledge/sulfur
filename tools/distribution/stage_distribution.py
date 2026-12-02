from pathlib import Path
import hashlib
import json
import os
import shutil
import sys

ROOT = Path(__file__).resolve().parents[2]
DIST = ROOT / "dist"
VERSION = "0.26.1202"


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def stage_headers() -> list[str]:
    destination = DIST / "include" / "sulfur"
    destination.mkdir(parents=True, exist_ok=True)
    headers = []
    for source in sorted((ROOT / "include" / "sulfur").rglob("*.h")):
        relative = source.relative_to(ROOT / "include" / "sulfur")
        target = destination / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
        headers.append(relative.as_posix())
    return headers


def stage_metadata(headers: list[str]) -> None:
    (DIST / "lib" / "pkgconfig").mkdir(parents=True, exist_ok=True)
    (DIST / "share" / "sulfur" / "licenses").mkdir(parents=True, exist_ok=True)
    (DIST / "VERSION").write_text(VERSION + "\n")
    manifest = {
        "project": "Sulfur",
        "version": VERSION,
        "target_os": "linux",
        "architecture": os.uname().machine,
        "distribution_model": "development",
        "included_subsystems": [],
        "shared_libraries": [],
        "static_libraries": [],
        "public_headers": headers,
        "artifacts": [],
    }
    (DIST / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")


def main() -> int:
    if DIST.exists():
        shutil.rmtree(DIST)
    DIST.mkdir()
    headers = stage_headers()
    stage_metadata(headers)
    print(DIST)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

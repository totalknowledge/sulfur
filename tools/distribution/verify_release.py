#!/usr/bin/env python3
"""Verify that a packaged Sulfur release archive holds the complete SDK.

The release must carry every library in src/distribution/libraries.bzl, network companions
such as WebTransport included, in both the modular and monolithic layouts, with
their headers, pkg-config metadata, workers, notices and manifest. This check reads the
compressed archive itself, so it catches anything lost between staging and upload.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import sys
import tarfile

import zipfile

from distribution import (
    ADAPTERS, LIBRARIES, REDISTRIBUTION_MANIFEST, UFBX_MIT, VERSION, WINDOWS_LIBRARIES, WINDOWS_NAME,
    WINDOWS_VULKAN_LOADER, external_runtime, inventory, license_paths, pkgconfig, public_headers,
    release_configuration, runtime_files, windows_library, windows_license_paths,
)

VULKAN_HEADERS = ("include/vulkan/vulkan.h", "include/vulkan/vulkan_core.h",
                  "include/vk_video/vulkan_video_codecs_common.h")


class Incomplete(ValueError):
    pass


def read_archive(path):
    """Index an archive as {relative path: (kind, size or link target, sha256)} and return its manifest."""
    root = f"sulfur-{VERSION}-linux-x86_64"
    entries, manifest = {}, None
    with tarfile.open(path, "r:gz") as archive:
        for member in archive:
            name = PurePosixPath(member.name)
            if name.is_absolute() or ".." in name.parts or not name.parts or name.parts[0] != root:
                raise Incomplete(f"archive member outside {root}/: {member.name}")
            relative = PurePosixPath(*name.parts[1:]).as_posix() if len(name.parts) > 1 else ""
            if member.isdir():
                continue
            if member.issym():
                entries[relative] = ("symlink", member.linkname, None)
            elif member.isfile():
                digest = hashlib.sha256()
                stream = archive.extractfile(member)
                for block in iter(lambda: stream.read(1024 * 1024), b""):
                    digest.update(block)
                    if relative == "manifest.json":
                        manifest = (manifest or b"") + block
                entries[relative] = ("file", member.size, digest.hexdigest())
            else:
                raise Incomplete(f"unexpected archive member type: {member.name}")
    if not entries:
        raise Incomplete(f"archive has no {root}/ SDK")
    return entries, json.loads(manifest) if manifest is not None else None


def expected_inventory(config):
    files, links = set(), {}
    for library in inventory(config):
        files.update((library.archive.as_posix(), library.shared.as_posix()))
        links.update({path.as_posix(): target for path, target in library.links.items()})
    files.update(path.as_posix() for path in pkgconfig(config))
    files.update(path.as_posix() for path in public_headers(config))
    files.update(VULKAN_HEADERS)
    files.update(path.as_posix() for path in runtime_files(config))
    files.update(path.as_posix() for path in license_paths(config))
    if "ufbx" in config.notices:
        files.add(UFBX_MIT.as_posix())
    files.update(("VERSION", "manifest.json", REDISTRIBUTION_MANIFEST))
    return files, links


def verify(entries, manifest):
    config = release_configuration()
    problems = []
    files, links = expected_inventory(config)

    missing = sorted(path for path in files if entries.get(path, ("",))[0] != "file")
    if missing:
        problems.append("missing files:\n  " + "\n  ".join(missing))
    broken = sorted(f"{path} -> {target}" for path, target in links.items()
                    if entries.get(path) != ("symlink", target, None))
    if broken:
        problems.append("missing or incorrect library symlinks:\n  " + "\n  ".join(broken))

    if manifest is not None:
        expected_subsystems = [name for name in LIBRARIES if name not in ADAPTERS]
        expected_adapters = [name.removeprefix("embed-") for name in LIBRARIES if name in ADAPTERS]
        if manifest.get("version") != VERSION:
            problems.append(f"manifest version {manifest.get('version')} is not {VERSION}")
        if manifest.get("included_subsystems") != expected_subsystems:
            absent = [name for name in expected_subsystems if name not in manifest.get("included_subsystems", [])]
            problems.append(f"manifest included_subsystems lacks {absent or 'the expected order'}")
        if manifest.get("included_adapters") != expected_adapters:
            problems.append(f"manifest included_adapters is {manifest.get('included_adapters')}, not {expected_adapters}")
        libraries = {(entry["subsystem"], entry["model"]) for entry in manifest.get("libraries", [])}
        wanted = {(library.subsystem, library.model) for library in inventory(config)}
        if libraries != wanted:
            problems.append(f"manifest libraries differ: missing {sorted(wanted - libraries)}, "
                            f"unexpected {sorted(libraries - wanted)}")
        runtimes = {name: external_runtime(config, name) for name in config.libraries
                    if external_runtime(config, name) is not None}
        if manifest.get("external_runtimes") != runtimes:
            problems.append(f"manifest external_runtimes is {manifest.get('external_runtimes')}, not {runtimes}")
        recorded = set()
        for artifact in manifest.get("artifacts", []):
            path = artifact["path"]
            recorded.add(path)
            actual = entries.get(path)
            if "symlink" in artifact:
                ok = actual == ("symlink", artifact["symlink"], None)
            else:
                ok = actual == ("file", artifact["size"], artifact["sha256"])
            if not ok:
                problems.append(f"archive member differs from manifest.json: {path}")
        unlisted = sorted(set(entries) - recorded - {"manifest.json"})
        if unlisted:
            problems.append("archive members missing from manifest.json:\n  " + "\n  ".join(unlisted))
    if problems:
        raise Incomplete("release archive is not the complete Sulfur SDK:\n" + "\n".join(problems))
    count = sum(1 for library in inventory(config))
    return f"{count} libraries, {len(entries)} archive members"


def read_windows_archive(path):
    """Index a Windows SDK .zip as {relative path: ("file", size, sha256)} and return its manifest."""
    entries, manifest = {}, None
    with zipfile.ZipFile(path) as archive:
        for member in archive.infolist():
            name = PurePosixPath(member.filename)
            if name.is_absolute() or ".." in name.parts or not name.parts or name.parts[0] != WINDOWS_NAME:
                raise Incomplete(f"archive member outside {WINDOWS_NAME}/: {member.filename}")
            if member.is_dir():
                continue
            data = archive.read(member)
            relative = PurePosixPath(*name.parts[1:]).as_posix()
            entries[relative] = ("file", len(data), hashlib.sha256(data).hexdigest())
            if relative == "manifest.json":
                manifest = json.loads(data)
    if not entries:
        raise Incomplete(f"archive has no {WINDOWS_NAME}/ SDK")
    return entries, manifest


def verify_windows(entries, manifest):
    problems = []
    files = {windows_library(name).as_posix() for name in (*WINDOWS_LIBRARIES, "monolithic")}
    files |= {path.as_posix() for path in public_headers(release_configuration())}
    files |= {"include/vulkan/vulkan.h", "include/vulkan/vulkan_core.h", WINDOWS_VULKAN_LOADER.as_posix()}
    files |= {"lib/libcrypto.lib", "bin/libcrypto-3-x64.dll"}
    files |= {"bin/sulfur_embed_javascript_worker.exe", "bin/sulfur_embed_python_worker.exe",
              "bin/sulfur_embed_webassembly_worker.exe", "bin/server/sulfur_embed_java_worker.exe",
              "bin/Lib/encodings/__init__.py", "bin/python314.dll", "bin/server/jvm.dll",
              "bin/server/libcurl-x64.dll", "lib/modules"}
    files |= {path.as_posix() for path in windows_license_paths()} | {"VERSION", "manifest.json"}
    if manifest is not None:
        for entry in manifest.get("libraries", []):
            files |= {item for item in (*entry.get("link", []), *entry.get("runtime", [])) if "/" in item}
    missing = sorted(path for path in files if path not in entries)
    if missing:
        problems.append("missing files:\n  " + "\n  ".join(missing))
    if manifest is None:
        problems.append("missing manifest.json")
    else:
        if manifest.get("version") != VERSION or manifest.get("target_os") != "windows":
            problems.append(f"manifest is {manifest.get('target_os')} {manifest.get('version')}, not windows {VERSION}")
        if manifest.get("included_subsystems") != list(WINDOWS_LIBRARIES):
            problems.append(f"manifest included_subsystems lacks "
                            f"{[name for name in WINDOWS_LIBRARIES if name not in manifest.get('included_subsystems', [])]}")
        libraries = {entry["subsystem"] for entry in manifest.get("libraries", [])}
        if libraries != {*WINDOWS_LIBRARIES, "monolithic"}:
            problems.append(f"manifest libraries differ: {sorted(libraries ^ {*WINDOWS_LIBRARIES, 'monolithic'})}")
        recorded = set()
        for artifact in manifest.get("artifacts", []):
            recorded.add(artifact["path"])
            if entries.get(artifact["path"]) != ("file", artifact["size"], artifact["sha256"]):
                problems.append(f"archive member differs from manifest.json: {artifact['path']}")
        unlisted = sorted(set(entries) - recorded - {"manifest.json"})
        if unlisted:
            problems.append("archive members missing from manifest.json:\n  " + "\n  ".join(unlisted))
    if problems:
        raise Incomplete("Windows SDK archive is not complete:\n" + "\n".join(problems))
    return f"{len(WINDOWS_LIBRARIES) + 1} static libraries, {len(entries)} archive members"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--windows", action="store_true", help="check a Windows SDK .zip instead of the Linux .tar.gz")
    parser.add_argument("--negative-check", action="store_true",
                        help="also require the check to reject the archive without each library")
    args = parser.parse_args()
    try:
        if args.windows:
            entries, manifest = read_windows_archive(args.archive)
            print(f"PASS: {args.archive.name} holds the Windows SDK: {verify_windows(entries, manifest)}")
            if args.negative_check:
                for name in WINDOWS_LIBRARIES:
                    path = windows_library(name).as_posix()
                    try:
                        verify_windows({key: value for key, value in entries.items() if key != path}, manifest)
                    except Incomplete as error:
                        if path not in str(error):
                            raise Incomplete(f"removing {path} was reported without naming it:\n{error}") from None
                    else:
                        raise Incomplete(f"the Windows check accepted an archive without {path}")
                print(f"PASS: rejected the archive without each of its {len(WINDOWS_LIBRARIES)} libraries")
            return 0
        entries, manifest = read_archive(args.archive)
        print(f"PASS: {args.archive.name} holds the complete SDK: {verify(entries, manifest)}")
        if args.negative_check:
            for name in LIBRARIES:
                fragment = f"libsulfur-{name}."
                pruned = {path: entry for path, entry in entries.items() if fragment not in path}
                try:
                    verify(pruned, manifest)
                except Incomplete as error:
                    if fragment not in str(error):
                        raise Incomplete(f"removing {name} was reported without naming it:\n{error}") from None
                    print(f"PASS: rejected the archive without {name}")
                else:
                    raise Incomplete(f"the release check accepted an archive without {name}")
    except (OSError, KeyError, ValueError, tarfile.TarError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

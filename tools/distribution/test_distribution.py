#!/usr/bin/env python3
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

from distribution import ADAPTERS, DIST, MAJOR, PRIMARY, ROOT, VERSION, run
from validate_distribution import loader_environment, require


def negative_checks(temporary):
    validator = ROOT / "tools/distribution/validate_distribution.py"
    incomplete = temporary / "incomplete"
    for expected in ("missing distribution directory", "missing library directory", "public Sulfur header inventory"):
        check = subprocess.run([sys.executable, "-B", validator, "--output", incomplete], text=True, capture_output=True)
        require(check.returncode != 0 and expected in check.stderr, f"invalid SDK was accepted: {check.stdout}{check.stderr}")
        print(f"PASS: rejected {expected}")
        if expected == "missing distribution directory":
            incomplete.mkdir()
        elif expected == "missing library directory":
            (incomplete / "lib").mkdir()
            (incomplete / "VERSION").write_text(VERSION + "\n")
            (incomplete / "manifest.json").write_text("{}\n")


def removed_artifact_checks(sdk):
    validator = ROOT / "tools/distribution/validate_distribution.py"
    for path, expected in (
        ("lib/libsulfur-core.a", "missing or empty static archive"),
        (f"lib/libsulfur-core.so.{VERSION}", "missing or empty shared library"),
        (f"lib/libsulfur-core.so.{MAJOR}", "missing or broken library symlink"),
    ):
        artifact = sdk / path
        saved = artifact.with_name("removed-artifact")
        artifact.rename(saved)
        try:
            check = subprocess.run([sys.executable, "-B", validator, "--output", sdk], text=True, capture_output=True)
            require(check.returncode != 0 and expected in check.stderr, f"invalid SDK was accepted: {check.stdout}{check.stderr}")
            print(f"PASS: rejected missing {path}")
        finally:
            saved.rename(artifact)


def consumer(source, cwd, sdk, packages, *, static, mono):
    libdir = sdk / ("monolithic/lib" if mono else "lib")
    env = loader_environment()
    env.update(PKG_CONFIG_PATH="", PKG_CONFIG_LIBDIR=str(libdir / "pkgconfig"))
    options = ["--static"] if static else []
    cflags = shlex.split(run(["pkg-config", "--cflags", *packages], env=env))
    libs = shlex.split(run(["pkg-config", *options, "--libs", *packages], env=env))
    if static:
        libs = [str(libdir / ("lib" + flag[2:] + ".a")) if flag.startswith("-lsulfur") else flag for flag in libs]
        libs = ["-Wl,--start-group", *libs, "-Wl,--end-group"]

    executable = cwd / source.stem
    runtime_paths = ["$ORIGIN/../sdk/" + str(libdir.relative_to(sdk))]
    if static:
        runtime_paths.extend(("$ORIGIN/../sdk/share/sulfur/java/lib/server", "$ORIGIN/../sdk/share/sulfur/python/lib"))
    subprocess.run([
        os.environ.get("CC", "clang"), "-std=c23", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
        *cflags, source.name, "-o", executable, f"-Wl,-rpath,{':'.join(runtime_paths)}",
        f"-Wl,-rpath-link,{libdir}", *libs,
    ], cwd=cwd, env=env, check=True)

    loaded = run(["ldd", executable], cwd=cwd, env=env)
    require("not found" not in loaded, loaded)
    sulfur = set(re.findall(r"^\s*(libsulfur\S+)", loaded, re.MULTILINE))
    if static:
        require(not sulfur, f"static application loaded shared Sulfur libraries: {sulfur}")
    elif mono:
        expected = {f"libsulfur.so.{MAJOR}"}
        if source.stem == "consumer":
            expected |= {f"libsulfur-{name}.so.{MAJOR}" for name in ADAPTERS}
        require(sulfur == expected, f"monolithic application loaded an incorrect set of libraries: {sulfur}")
    elif source.stem == "consumer":
        expected = {f"libsulfur-{name}.so.{MAJOR}" for name in (*PRIMARY, *ADAPTERS)}
        require(sulfur == expected, f"modular application loaded an incorrect set of libraries: {sulfur}")
    require(all(Path(path).resolve().is_relative_to(libdir) for path in
                re.findall(r"^\s*libsulfur\S+\s+=>\s+(\S+)", loaded, re.MULTILINE)),
            f"application loaded a Sulfur library outside the relocated SDK:\n{loaded}")
    subprocess.run([executable], cwd=cwd, env=env, check=True)


def main():
    parser = argparse.ArgumentParser(description="Test the released Sulfur SDK with external C applications")
    parser.add_argument("--output", type=Path, default=DIST)
    parser.add_argument("--negative-only", action="store_true")
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="sulfur-sdk-consumer-") as directory:
        temporary = Path(directory)
        negative_checks(temporary)
        if args.negative_only:
            return
        sdk = temporary / "sdk"
        shutil.copytree(args.output, sdk, symlinks=True)
        removed_artifact_checks(sdk)
        cwd = temporary / "application"
        cwd.mkdir()
        sources = [ROOT / "tests/integration/distribution/consumer.c",
                   ROOT / "tests/integration/format/gltf_distribution_test.c"]
        for source in sources:
            shutil.copy2(source, cwd / source.name)
        for mono in (False, True) if (sdk / "monolithic").is_dir() else (False,):
            aggregate = "sulfur-monolithic" if mono else "sulfur"
            adapters = [f"{aggregate}-{name}" for name in ADAPTERS]
            for static in (False, True):
                consumer(sources[0], cwd, sdk, [aggregate, *adapters], static=static, mono=mono)
                consumer(sources[1], cwd, sdk, [aggregate if mono else "sulfur-format"], static=static, mono=mono)
                print(f"PASS: {'monolithic' if mono else 'modular'} {'static' if static else 'shared'} external consumers")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        sys.exit(1)

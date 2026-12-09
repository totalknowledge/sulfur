from __future__ import annotations

import argparse
import fcntl
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from distribution import (
    ADAPTERS, LICENSES, LICENSE_ROOT, PYTHON_NOTICES, ROOT, VERSION, configuration, configuration_arguments,
    REDISTRIBUTION_MANIFEST, UFBX_MIT, inventory, manifest, pkgconfig, redistribution_notices, run,
    ufbx_mit_text,
)
from validate_distribution import validate


def bazel_outputs(config, args):
    if sys.platform != "linux" or os.uname().machine != "x86_64":
        raise ValueError("the SDK requires Linux x86-64 for Vulkan shader tools and isolated workers")

    labels = {
        "sdk_headers", "sdk_vulkan_headers", *(f"sdk_license_{name}" for name in config.notices),
        *(f"sdk_{name}_worker" for name in config.libraries if name in ADAPTERS),
    }
    if "embed-python" in config.libraries:
        labels.add("sdk_python_notices")
    if "network-webtransport" in config.libraries:
        labels.add("sdk_webtransport_headers")
    if "network-webtransport-audio" in config.libraries:
        labels.add("sdk_webtransport_audio_headers")
    for library in inventory(config):
        if config.static:
            labels.add(archive_target(library))
        if config.shared:
            labels.add(library.shared_target)

    bazel = [os.environ.get("BAZEL", "bazel"), *args.bazel_startup_option]
    options = [*args.bazel_option, "--force_pic", f"--define=sulfur_python={config.python_abi}"]
    targets = [f"//:{name}" for name in sorted(labels)]
    subprocess.run([*bazel, "build", *options, *targets], cwd=ROOT, check=True)
    execroot = Path(run([*bazel, "info", *options, "execution_root"], cwd=ROOT).strip())
    lines = run([
        *bazel, "cquery", *options, "--output=starlark",
        '--starlark:expr="\\n".join([target.label.name + "\\t" + f.path for f in target.files.to_list()])',
        "set(" + " ".join(targets) + ")",
    ], cwd=ROOT).splitlines()
    paths = {}
    for line in lines:
        if line:
            label, path = line.split("\t", 1)
            paths.setdefault(label, []).append(Path(path))
    if paths.keys() != labels:
        raise ValueError(f"Bazel did not return outputs for {sorted(labels - paths.keys())}")
    return execroot, paths


def archive_target(library):
    return "sulfur-sdk-monolithic" if library.subsystem == "monolithic" else library.stem.removeprefix("lib")


def repository_path(path):
    return Path(*path.parts[2:]) if path.parts[0] == "external" else path


def stage(output, config, execroot, outputs):
    def copy(source, destination):
        target = output / destination
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(execroot / source, target)

    for group in ("sdk_headers", "sdk_vulkan_headers", "sdk_webtransport_headers", "sdk_webtransport_audio_headers"):
        for header in outputs.get(group, []):
            copy(header, repository_path(header))

    for library in inventory(config):
        if config.static:
            source, = outputs[archive_target(library)]
            copy(source, library.archive)
        if config.shared:
            relative = library.shared_target
            source, = outputs[relative]
            copy(source, library.shared)
            for path, target in library.links.items():
                (output / path).symlink_to(target)

    for name in config.notices:
        source, = outputs[f"sdk_license_{name}"]
        copy(source, LICENSE_ROOT / LICENSES[name])

    for name in config.libraries:
        if name in ADAPTERS:
            source, = outputs[f"sdk_{name}_worker"]
            copy(source, Path("libexec") / f"sulfur-{name}-worker")

    for notice in outputs.get("sdk_python_notices", []):
        copy(notice, PYTHON_NOTICES / notice.name)

    for file, contents in pkgconfig(config).items():
        target = output / file
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(contents)
    (output / "VERSION").write_text(VERSION + "\n")
    if "ufbx" in config.notices:
        (output / UFBX_MIT).write_text(ufbx_mit_text(output))
    (output / REDISTRIBUTION_MANIFEST).write_text(
        json.dumps(redistribution_notices(output, config), indent=2, sort_keys=True) + "\n")
    (output / "manifest.json").write_text(json.dumps(manifest(output, config), indent=2) + "\n")


def main():
    parser = argparse.ArgumentParser(description="Build, stage and validate the Linux Sulfur SDK")
    configuration_arguments(parser)
    parser.add_argument("--bazel-startup-option", action="append", default=[])
    parser.add_argument("--bazel-option", action="append", default=[])
    args = parser.parse_args()
    config = configuration(parser, args)
    if args.output.is_symlink() or args.output.exists() and not args.output.is_dir():
        parser.error("--output must be a directory")
    output = args.output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    try:
        with (output.parent / ".sulfur-distribution.lock").open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            if output.exists() and any(output.iterdir()):
                old_manifest = output / "manifest.json"
                if not old_manifest.is_file() or json.loads(old_manifest.read_text()).get("project") != "Sulfur":
                    raise ValueError(f"existing output is not a generated Sulfur SDK: {output}")
            execroot, outputs = bazel_outputs(config, args)
            with tempfile.TemporaryDirectory(prefix=".sulfur-dist-", dir=output.parent) as temporary:
                work = Path(temporary)
                candidate = work / "dist"
                candidate.mkdir()
                stage(candidate, config, execroot, outputs)
                validate(candidate, config)
                previous = work / "previous"
                if output.exists():
                    output.rename(previous)
                try:
                    candidate.rename(output)
                except OSError:
                    if previous.exists():
                        previous.rename(output)
                    raise
        print(f"Built and validated {output}")
        return 0
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"Distribution failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())

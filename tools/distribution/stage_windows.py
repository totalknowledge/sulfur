#!/usr/bin/env python3
"""Build and package the Windows x64 Sulfur SDK as a .zip.

Run on Windows with Bazel, LLVM (clang-cl) and the Visual Studio C++ Build Tools. The SDK holds a
static library per subsystem and the monolithic sulfur.lib, all public headers, the Vulkan headers
and loader import library, the import libraries and DLLs of third-party runtimes the libraries
link (curl, OpenSSL, CPython), the license notices, VERSION and manifest.json.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

from distribution import (
    LIBRARIES, LICENSE_ROOT, LICENSES, ROOT, UFBX_MIT, VERSION, WINDOWS_LIBRARIES, WINDOWS_LICENSES,
    WINDOWS_NAME, WINDOWS_PRIMARY, WINDOWS_VULKAN_LOADER, public_headers, release_configuration, sha256,
    ufbx_mit_text, windows_library, windows_license_paths, windows_notices,
)

LINUX_ONLY_OWNERS = set(re.search(r"^_LINUX_ONLY_OWNERS = (\[[^\]]*\])",
                                  (ROOT / "src/distribution/archives.bzl").read_text(), re.MULTILINE)
                        .group(1).strip("[]").replace('"', "").replace(" ", "").split(",")) - {""}

LINKER_INPUTS = r'''
def _path(file):
    return file.path if file else None

def _generator(file):
    return str(file.owner) if file and not file.is_source else None

def format(target):
    info = None
    for key, value in providers(target).items():
        if key == "CcInfo" or key.endswith("%CcInfo"):
            info = value
    inputs = []
    if info != None:
        for entry in info.linking_context.linker_inputs.to_list():
            libraries = []
            for library in entry.libraries:
                libraries.append({
                    "static": _path(library.static_library) or _path(library.pic_static_library),
                    "interface": _path(library.interface_library),
                    "dynamic": _path(library.dynamic_library),
                    "generators": [_generator(file) for file in [library.interface_library, library.dynamic_library,
                                                                 library.static_library, library.pic_static_library]
                                   if _generator(file)],
                })
            inputs.append({"owner": str(entry.owner), "libraries": libraries, "flags": entry.user_link_flags})
    return json.encode({"label": str(target.label), "inputs": inputs})
'''


def label(owner):
    return "//" + owner if owner.startswith(":") else owner


class Bazel:
    def __init__(self, args):
        self.command = [os.environ.get("BAZEL", "bazel"), *args.bazel_startup_option]
        self.options = list(args.bazel_option)

    def run(self, *arguments, capture=True):
        result = subprocess.run([*self.command, *arguments], cwd=ROOT, check=True, text=True,
                                stdout=subprocess.PIPE if capture else None)
        return result.stdout if capture else ""

    def build(self, targets):
        self.run("build", *self.options, *targets, capture=False)

    def files(self, targets):
        lines = self.run("cquery", *self.options, "--output=starlark",
                         '--starlark:expr="\\n".join([target.label.name + "\\t" + f.path for f in target.files.to_list()])',
                         "set(" + " ".join(targets) + ")").splitlines()
        paths = {}
        for line in lines:
            if line.strip():
                name, path = line.split("\t", 1)
                paths.setdefault(name, []).append(Path(path.strip()))
        return paths

    def linker_inputs(self, targets, script):
        lines = self.run("cquery", *self.options, "--output=starlark", f"--starlark:file={script}",
                         "set(" + " ".join(targets) + ")").splitlines()
        return [json.loads(line) for line in lines if line.strip()]


def repository_path(path):
    parts = path.parts
    if "external" in parts:
        parts = parts[parts.index("external") + 2:]
    return Path(*parts)


def msvc_runtime(path):
    data = path.read_bytes().lower()
    dynamic = b"defaultlib:msvcrt" in data or b'defaultlib:"msvcrt' in data
    static = b"defaultlib:libcmt" in data or b'defaultlib:"libcmt' in data
    if dynamic == static:
        return None
    return "MD" if dynamic else "MT"


def stage(output, bazel, temporary):
    notices = windows_notices()
    license_targets = {name: f"//:sdk_license_{name}" + ("_windows" if name in WINDOWS_LICENSES else "")
                       for name in notices}
    archives = {name: f"//:sulfur-{name}" for name in WINDOWS_LIBRARIES}
    archives["monolithic"] = "//:sulfur-sdk-monolithic"
    header_groups = ["//:sdk_headers", "//:sdk_webtransport_headers", "//:sdk_webtransport_audio_headers",
                     "//:sdk_windows_vulkan_headers"]
    targets = [*archives.values(), *header_groups, "//:sdk_windows_vulkan_loader", *license_targets.values()]
    workers = [f"sulfur_embed_{language}_worker" for language in ("javascript", "python", "java", "webassembly")]
    targets.extend("//:" + worker for worker in workers)
    targets.extend(["@windows_temurin_embed//:compiler", "@windows_cpython//:worker_runtime"])
    bazel.build(targets)
    execroot = Path(bazel.run("info", *bazel.options, "execution_root").strip())
    output_base = Path(bazel.run("info", *bazel.options, "output_base").strip())
    files = bazel.files(targets)

    def resolve(source):
        # Source files of external repositories are only linked into the execroot when an action uses them.
        source = Path(source)
        if (execroot / source).is_file():
            return execroot / source
        if source.parts and source.parts[0] == "external" and (output_base / source).is_file():
            return output_base / source
        raise ValueError(f"cannot find Bazel file {source} under {execroot} or {output_base}")

    def copy(source, destination):
        target = output / destination
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(resolve(source), target)

    for worker in workers:
        executable, = [path for path in files[worker] if path.suffix == ".exe"]
        folder = "bin/server" if worker == "sulfur_embed_java_worker" else "bin"
        copy(executable, Path(folder) / executable.name)
    for group in ("compiler", "worker_runtime"):
        for source in files[group]:
            relative = repository_path(source)
            if group == "compiler":
                if relative.parts[0] == "bin" and source.suffix != ".dll":
                    continue
                copy(source, relative)
            else:
                copy(source, Path("bin") / relative)

    for group in header_groups:
        for header in files[group.removeprefix("//:")]:
            copy(header, repository_path(header))
    loader, = files["sdk_windows_vulkan_loader"]
    copy(loader, WINDOWS_VULKAN_LOADER)
    for name, target in license_targets.items():
        source, = files[target.removeprefix("//:")]
        copy(source, LICENSE_ROOT / WINDOWS_LICENSES.get(name, LICENSES[name]))
    if "ufbx" in notices:
        (output / UFBX_MIT).write_text(ufbx_mit_text(output))
    for name, target in archives.items():
        source = [path for path in files[target.removeprefix("//:")] if path.suffix == ".lib"]
        if len(source) != 1:
            raise ValueError(f"{target} did not produce one .lib: {files[target.removeprefix('//:')]}")
        copy(source[0], windows_library(name))

    # Link requirements: every linker input that no SDK library owns is a third-party import
    # library (shipped in lib/ with its DLL in bin/), a third-party static library, or a system flag.
    script = temporary / "linker_inputs.cquery"
    script.write_text(LINKER_INPUTS)
    owners = {name: [label(owner) for owner in LIBRARIES[name]["owners"] if owner not in LINUX_ONLY_OWNERS]
              for name in WINDOWS_LIBRARIES}
    results = {name: bazel.linker_inputs(owners[name], script) for name in WINDOWS_LIBRARIES}
    owned = {result["label"] for name in WINDOWS_LIBRARIES for result in results[name]}
    owned |= {item.removeprefix("@@") for item in owned} | {"@@" + item.lstrip("@") for item in owned}

    generated = sorted({generator for name in WINDOWS_LIBRARIES for result in results[name]
                        for entry in result["inputs"] if entry["owner"] not in owned
                        for library in entry["libraries"] for generator in library.get("generators", [])})
    if generated:
        bazel.build(generated)

    def externals(name):
        link, runtime = [], []
        for result in results[name]:
            for entry in result["inputs"]:
                # System link flags (user32.lib, ws2_32.lib, ...) apply wherever they are declared.
                link.extend(entry["flags"])
                if entry["owner"] in owned:
                    continue
                for library in entry["libraries"]:
                    if library["interface"]:
                        link.append(library["interface"])
                        if library["dynamic"]:
                            runtime.append(library["dynamic"])
                    elif library["static"]:
                        if entry["owner"].startswith(("//", "@//", "@@//")):
                            raise ValueError(f"{name} links Sulfur code that no SDK library owns: {entry['owner']}")
                        link.append(library["static"])
                    elif library["dynamic"]:
                        raise ValueError(f"{name} links a DLL without an import library: {library['dynamic']}")
        return list(dict.fromkeys(link)), list(dict.fromkeys(runtime))

    def place(path, directory):
        source = Path(path)
        destination = Path(directory) / ("vulkan-1.lib" if source.name.lower() == "vulkan-1.lib" else source.name)
        if not (output / destination).exists():
            copy(source, destination)
        return destination.as_posix()

    entries = []
    for name in (*WINDOWS_LIBRARIES, "monolithic"):
        members = WINDOWS_PRIMARY if name == "monolithic" else (name,)
        link, runtime = [], []
        for member in members:
            more_link, more_runtime = externals(member)
            link += more_link
            runtime += more_runtime
        link = [place(item, "lib") if item.lower().endswith((".lib", ".a")) and ("/" in item or "\\" in item)
                else item for item in dict.fromkeys(link)]
        runtime = [place(item, "bin") for item in dict.fromkeys(runtime)]
        requires = [] if name == "monolithic" else [dep for dep in LIBRARIES[name]["requires"]]
        entries.append({
            "subsystem": name,
            "static": windows_library(name).as_posix(),
            "requires": requires,
            "link": link,
            "runtime": runtime,
        })

    shutil.copyfile(output / "bin/libcurl-x64.dll", output / "bin/server/libcurl-x64.dll")
    (output / "VERSION").write_text(VERSION + "\n")
    runtime_kind = msvc_runtime(output / windows_library("core"))
    artifacts = []
    for path in sorted(output.rglob("*")):
        if path.is_file():
            artifacts.append({"path": path.relative_to(output).as_posix(), "size": path.stat().st_size,
                              "sha256": sha256(path)})
    manifest = {
        "project": "Sulfur",
        "version": VERSION,
        "target_os": "windows",
        "architecture": "x86_64",
        "toolchain": "clang-cl (MSVC ABI)",
        "msvc_runtime": runtime_kind,
        "included_subsystems": list(WINDOWS_LIBRARIES),
        "libraries": entries,
        "static_libraries": [entry["static"] for entry in entries],
        "public_headers": [path.relative_to(output).as_posix() for path in sorted((output / "include").rglob("*.h"))],
        "licenses": [path.as_posix() for path in windows_license_paths()] +
                    ([UFBX_MIT.as_posix()] if "ufbx" in notices else []),
        "artifacts": artifacts,
    }
    (output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")


def validate(sdk):
    manifest = json.loads((sdk / "manifest.json").read_text())
    expected = {windows_library(name).as_posix() for name in (*WINDOWS_LIBRARIES, "monolithic")}
    expected |= {path.as_posix() for path in public_headers(release_configuration())}
    expected |= {"include/vulkan/vulkan.h", "include/vulkan/vulkan_core.h", WINDOWS_VULKAN_LOADER.as_posix()}
    expected |= {"bin/sulfur_embed_javascript_worker.exe", "bin/sulfur_embed_python_worker.exe",
                 "bin/sulfur_embed_webassembly_worker.exe", "bin/server/sulfur_embed_java_worker.exe",
                 "bin/python314.dll", "bin/Lib/encodings/__init__.py", "bin/server/jvm.dll", "bin/server/libcurl-x64.dll", "lib/modules"}
    expected |= set(manifest["licenses"]) | {"VERSION", "manifest.json"}
    for entry in manifest["libraries"]:
        expected |= {item for item in (*entry["link"], *entry["runtime"]) if "/" in item}
    missing = sorted(path for path in expected if not (sdk / path).is_file() or (sdk / path).stat().st_size == 0)
    if missing:
        raise ValueError("Windows SDK is missing files:\n  " + "\n  ".join(missing))
    for name in (*WINDOWS_LIBRARIES, "monolithic"):
        with (sdk / windows_library(name)).open("rb") as archive:
            if archive.read(8) != b"!<arch>\n":
                raise ValueError(f"{windows_library(name)} is not a static library")
    subsystems = {entry["subsystem"] for entry in manifest["libraries"]}
    if subsystems != {*WINDOWS_LIBRARIES, "monolithic"}:
        raise ValueError(f"manifest libraries differ: {sorted(subsystems ^ {*WINDOWS_LIBRARIES, 'monolithic'})}")
    print(f"PASS: Windows SDK holds {len(subsystems)} static libraries and {len(manifest['public_headers'])} headers")


def package(sdk, destination, epoch):
    import time
    stamp = time.gmtime(max(epoch, 315532800))[:6]
    with zipfile.ZipFile(destination, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for path in sorted(sdk.rglob("*")):
            if path.is_file():
                info = zipfile.ZipInfo(f"{WINDOWS_NAME}/{path.relative_to(sdk).as_posix()}", stamp)
                info.compress_type = zipfile.ZIP_DEFLATED
                info.external_attr = 0o644 << 16
                archive.writestr(info, path.read_bytes())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True, help="directory for the .zip and its .sha256")
    parser.add_argument("--bazel-startup-option", action="append", default=[])
    parser.add_argument("--bazel-option", action="append", default=[])
    args = parser.parse_args()
    try:
        args.output.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="sulfur-windows-") as directory:
            temporary = Path(directory)
            sdk = temporary / WINDOWS_NAME
            sdk.mkdir()
            stage(sdk, Bazel(args), temporary)
            validate(sdk)
            epoch = int(subprocess.run(["git", "log", "-1", "--format=%ct"], cwd=ROOT, check=True, text=True,
                                       stdout=subprocess.PIPE).stdout.strip())
            archive = args.output / f"{WINDOWS_NAME}.zip"
            package(sdk, archive, epoch)
            (args.output / f"{archive.name}.sha256").write_text(f"{sha256(archive)}  {archive.name}\n")
        print(f"Built {archive}")
        return 0
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        print(f"Windows SDK failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())

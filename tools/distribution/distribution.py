from __future__ import annotations

import argparse
import ast
from dataclasses import dataclass
import hashlib
import os
from pathlib import Path
import re
import subprocess


ROOT = Path(__file__).resolve().parents[2]
DIST = ROOT / "dist"
VERSION = re.search(r'\bversion\s*=\s*"([^"]+)"', (ROOT / "MODULE.bazel").read_text()).group(1)
MAJOR = VERSION.split(".")[0]
LIBRARIES = ast.literal_eval(ast.parse((ROOT / "src/distribution/libraries.bzl").read_text()).body[0].value)
FORMAT_GROUPS = ("format-image", "format-svg", "format-model", "format-opus", "format-audio",
                 "format-video", "format-scene", "format-x3d")
ADAPTERS = tuple(name for name in LIBRARIES if name.startswith("embed-"))
COMPANIONS = ("audio-pipewire", *ADAPTERS)
OPTIONAL = tuple(name for name, spec in LIBRARIES.items() if spec.get("optional"))
STANDARD = tuple(name for name in LIBRARIES if name not in OPTIONAL)
PRIMARY = tuple(name for name in STANDARD if name not in COMPANIONS)
PYTHON_LINK = {"regular": "libpython3.15.so.1.0", "free_threaded": "libpython3.15t.so.1.0"}
LICENSES = {
    "sulfur": "Sulfur-LICENSE",
    "vulkan": "Vulkan-SDK-LICENSE",
    "apache": "Vulkan-Headers-Apache-2.0",
    "xdg_toplevel_icon": "xdg-toplevel-icon-LICENSE",
    "ufbx": "ufbx-LICENSE",
    "cgltf": "cgltf-LICENSE",
    "meshoptimizer": "meshoptimizer-LICENSE",
    "draco": "draco-LICENSE",
    "webp": "libwebp-COPYING",
    "webp_patents": "libwebp-PATENTS",
    "lcms": "Little-CMS-LICENSE",
    "monocypher": "Monocypher-LICENCE.md",
    "zstd": "Zstandard-LICENSE",
    "expat": "Expat-COPYING",
    "ogg": "libogg-COPYING",
    "vorbis": "libvorbis-COPYING",
    "libaom": "libaom-LICENSE",
    "libaom_patents": "libaom-PATENTS",
    "libaom_fastfeat": "libaom-fastfeat-LICENSE",
    "libaom_vector": "libaom-vector-LICENSE",
    "libwebm": "libwebm-LICENSE",
    "libwebm_patents": "libwebm-PATENTS",
    "opus": "libopus-COPYING",
    "opusfile": "opusfile-COPYING",
    "opusenc": "libopusenc-COPYING",
    "flac": "libFLAC-COPYING.Xiph",
    "minimp3": "minimp3-LICENSE",
    "vo_aacenc": "vo-aacenc-COPYING",
    "vo_aacenc_notice": "vo-aacenc-NOTICE",
    "quickjs": "QuickJS-LICENSE",
    "wamr": "WAMR-LICENSE",
    "curl": "curl-COPYING",
    "picoquic": "Picoquic-LICENSE",
    "picoquic_notices": "Picoquic-source-notices.txt",
    "picotls_notices": "Picotls-source-notices.txt",
    "openssl_webtransport": "OpenSSL-WebTransport-LICENSE.txt",
    "cpython": "CPython-LICENSE",
    "temurin": "Temurin/java.base/LICENSE",
}
RUNTIME_ROOT = Path("share/sulfur")
LICENSE_ROOT = RUNTIME_ROOT / "licenses"
PYTHON_NOTICES = LICENSE_ROOT / "Python-Build-Standalone"

REDISTRIBUTED_NOTICES = {
    "math": ("monocypher",),
    "compute": ("apache",),
    "graphics": ("apache",),
    "graphics-svg": ("apache",),
    "graphics-video": ("apache",),
    "video-vulkan": ("apache",),
    "window": ("apache", "xdg_toplevel_icon"),
    "format-model": ("ufbx", "cgltf", "meshoptimizer", "draco"),
    "format-svg": ("expat",),
    "format-image": ("webp", "webp_patents", "lcms", "zstd"),
    "format-video": ("libaom", "libaom_patents", "libaom_fastfeat", "libaom_vector", "libwebm", "libwebm_patents"),
    "format-opus": ("ogg", "opus", "opusfile", "opusenc"),
    "format-audio": ("vorbis", "flac", "minimp3", "vo_aacenc", "vo_aacenc_notice"),
    "network-webtransport": ("picoquic", "picoquic_notices", "picotls_notices"),
    "embed-javascript": ("quickjs",),
    "embed-webassembly": ("wamr",),
}
EXTERNAL_RUNTIME_NOTICES = {
    "network": ("curl",),
    "network-webtransport": ("openssl_webtransport",),
    "embed-python": ("cpython",),
    "embed-java": ("temurin",),
}
REDISTRIBUTION_MANIFEST = "redistribution-notices.json"
UFBX_MIT = LICENSE_ROOT / "ufbx-MIT.txt"



@dataclass(frozen=True)
class Configuration:
    libraries: tuple[str, ...]
    shared: bool
    static: bool
    monolithic: bool
    python_abi: str

    @property
    def notices(self):
        names = ["sulfur", "vulkan", "apache"]
        for subsystem in self.libraries:
            names.extend(name for name in REDISTRIBUTED_NOTICES.get(subsystem, ()) if name != "apache")
            names.extend(EXTERNAL_RUNTIME_NOTICES.get(subsystem, ()))
        return list(dict.fromkeys(names))


@dataclass(frozen=True)
class Library:
    subsystem: str
    model: str

    @property
    def directory(self):
        return Path("monolithic/lib" if self.model == "monolithic" else "lib")

    @property
    def stem(self):
        return "libsulfur" if self.subsystem == "monolithic" else f"libsulfur-{self.subsystem}"

    @property
    def archive(self):
        return self.directory / (self.stem + ".a")

    @property
    def soname(self):
        return f"{self.stem}.so.{MAJOR}"

    @property
    def shared(self):
        return self.directory / f"{self.stem}.so.{VERSION}"

    @property
    def shared_target(self):
        if self.model == "monolithic" and self.subsystem in (*COMPANIONS, *OPTIONAL):
            return f"monolithic/{self.shared.name}"
        return self.shared.name

    @property
    def links(self):
        return {
            self.directory / f"{self.stem}.so": self.soname,
            self.directory / self.soname: self.shared.name,
        }

    @property
    def requires(self):
        if self.subsystem == "monolithic":
            return []
        if self.model == "monolithic":
            return ["monolithic", *(name for name in LIBRARIES[self.subsystem]["requires"] if name in OPTIONAL)]
        return LIBRARIES[self.subsystem]["requires"]

    @property
    def linkopts(self):
        if self.subsystem == "monolithic":
            return list(dict.fromkeys(option for name in PRIMARY for option in LIBRARIES[name]["linkopts"]))
        return LIBRARIES[self.subsystem]["linkopts"]

    @property
    def pkg_name(self):
        if self.model == "monolithic" and self.subsystem in (*COMPANIONS, *OPTIONAL):
            return f"sulfur-monolithic-{self.subsystem}"
        return f"sulfur-{self.subsystem}"


def configuration_arguments(parser: argparse.ArgumentParser):
    parser.add_argument("--output", type=Path, default=DIST)
    parser.add_argument("--monolithic", action="store_true", help="include the monolithic SDK and its separate adapters")
    parser.add_argument("--complete", action="store_true",
                        help="include every subsystem, optional companions such as WebTransport included (the official release)")
    linkage = parser.add_mutually_exclusive_group()
    linkage.add_argument("--shared-only", action="store_true")
    linkage.add_argument("--static-only", action="store_true")
    parser.add_argument("--subsystem", choices=(*LIBRARIES, "format"), action="append", help="include this subsystem and its dependencies")
    parser.add_argument("--python-abi", choices=PYTHON_LINK, default="regular")


def configuration(parser, args, *, monolithic=False):
    selected = set(args.subsystem or STANDARD)
    if "format" in selected:
        selected.remove("format")
        selected.update(FORMAT_GROUPS)
    if (args.monolithic or monolithic) and set(args.subsystem or ()) - set(OPTIONAL):
        parser.error("--monolithic requires the full subsystem inventory")
    if args.monolithic or monolithic:
        selected.update(STANDARD)
    if getattr(args, "complete", False):
        if args.subsystem:
            parser.error("--complete already includes every subsystem")
        selected.update(LIBRARIES)
    while True:
        dependencies = {dep for name in selected for dep in LIBRARIES[name]["requires"]}
        if dependencies <= selected:
            break
        selected.update(dependencies)
    return Configuration(
        tuple(name for name in LIBRARIES if name in selected),
        not args.static_only, not args.shared_only, args.monolithic or monolithic, args.python_abi,
    )


def complete_configuration(python_abi="regular"):
    """The configuration of the official release SDK: every library, both layouts, both linkages."""
    return Configuration(tuple(LIBRARIES), True, True, True, python_abi)


def inventory(config):
    entries = [Library(name, "modular") for name in config.libraries]
    if config.monolithic:
        companions = [name for name in (*COMPANIONS, *OPTIONAL) if name in config.libraries]
        entries += [Library("monolithic", "monolithic"), *(Library(name, "monolithic") for name in companions)]
    return entries


def run(args, **kwargs):
    return subprocess.run(args, check=True, text=True, stdout=subprocess.PIPE, **kwargs).stdout


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def public_headers(config):
    base = ROOT / "include"
    headers = [path.relative_to(ROOT) for path in base.joinpath("sulfur").rglob("*.h")]
    if "network-webtransport" not in config.libraries:
        headers.remove(Path("include/sulfur/webtransport.h"))
    if "network-webtransport-audio" not in config.libraries:
        headers.remove(Path("include/sulfur/format/audio/opus_webtransport.h"))
    return sorted(
        headers + [Path("include/sulfur/version_values.h")]
    )


def declared_symbols(headers):
    candidates = set()
    for header in headers:
        text = re.sub(r"/\*.*?\*/|//[^\n]*", "", header.read_text(), flags=re.DOTALL)
        text = re.sub(r"^\s*#[^\n]*(?:\\\n[^\n]*)*", "", text, flags=re.MULTILINE)
        candidates.update(re.findall(r"\b(sulfur_\w+)\s*\((?!\s*\*)", text))
        candidates.update(re.findall(r"\bextern\s+[\w\s*]+\b(sulfur_\w+)\s*;", text))
    return candidates


def elf_properties(path):
    dynamic = run(["readelf", "-d", path])
    return {
        key: re.findall(r"\(" + key + r"\)[^\n]*?\[([^\]]+)\]", dynamic)
        for key in ("SONAME", "NEEDED", "RUNPATH", "RPATH")
    }


def symbols(path, shared=False, defined=True):
    flags = ["-D"] if shared else []
    flags.append("--defined-only" if defined else "--undefined-only")
    data = run(["nm", "-g", "--format=posix", *flags, path])
    return {
        line.split()[0].partition("@")[0]
        for line in data.splitlines() if re.fullmatch(r"\S+ [A-Za-z?](?:\s+.*)?", line)
    }


def runtime_files(config):
    return [Path("libexec") / f"sulfur-{name}-worker" for name in config.libraries if name in ADAPTERS]


def external_runtime(config, subsystem):
    if subsystem == "embed-python":
        return {"library": PYTHON_LINK[config.python_abi], "version": "3.15", "abi": config.python_abi}
    if subsystem == "embed-java":
        return {"library": "libjvm.so", "version": "25", "abi": "JNI"}
    if subsystem == "network-webtransport":
        return {"library": "libcrypto.so.3", "version": "3.5", "abi": "OpenSSL 3"}
    return None


def license_paths(config):
    result = [LICENSE_ROOT / LICENSES[name] for name in config.notices]
    if "embed-python" in config.libraries:
        result.extend(PYTHON_NOTICES / name for name in (
            "LICENSE", "LICENSE.openssl-3.txt", "LICENSE.tcl.txt", "LICENSE.expat.txt",
            "LICENSE.libedit.txt", "LICENSE.libffi.txt", "LICENSE.sqlite.txt", "LICENSE.zlib.txt",
        ))
    return result


def static_linkopts(library, config):
    flags = list(library.linkopts)
    if library.subsystem in ADAPTERS:
        flags.append(f"-Wl,-u,{LIBRARIES[library.subsystem]['symbol']}")
    if library.subsystem in ("format-x3d", "monolithic"):
        flags.append("-Wl,-u,sulfur_x3d_scene_document_adapter")
    runtime = external_runtime(config, library.subsystem)
    if runtime:
        flags.append("-l:" + runtime["library"])
    return flags


def pkgconfig(config):
    template = (ROOT / "tools/distribution/pkgconfig/sulfur-core.pc").read_text()
    contents = {}
    entries = inventory(config)
    packages = [(library.pkg_name, library.requires, library) for library in entries]
    packages.append(("sulfur", [key for key in PRIMARY if key in config.libraries], None))
    format_groups = [key for key in FORMAT_GROUPS if key in config.libraries]
    if len(format_groups) == len(FORMAT_GROUPS):
        packages.append(("sulfur-format", format_groups, None))
    for name, dependencies, library in packages:
        mono = library is not None and library.model == "monolithic"
        directory = "monolithic/lib" if mono else "lib"
        requirements = [
            f"sulfur-{'monolithic-' if mono and dep in OPTIONAL else ''}{dep} = {VERSION}"
            for dep in dependencies
        ]
        values = {
            "prefix": "../../.." if mono else "../..",
            "libdir": directory,
            "name": name,
            "description": "Sulfur " + (library.subsystem.replace("-", " ") if library else "modular SDK"),
            "version": VERSION,
            "requires": ", ".join(requirements),
            "requires_private": "",
            "libs": f"-L${{libdir}} -l{library.stem[3:]}" if library else "",
            "libs_private": " ".join(static_linkopts(library, config)) if library else "",
        }
        data = template
        for key, value in values.items():
            data = data.replace(f"@{key}@", value)
        contents[Path(directory) / "pkgconfig" / (name + ".pc")] = data
    return contents


def ufbx_mit_text(dist):
    source = (dist / LICENSE_ROOT / LICENSES["ufbx"]).read_text()
    start = "ALTERNATIVE A - MIT License"
    end = "ALTERNATIVE B - Public Domain"
    if start not in source or end not in source:
        raise ValueError("ufbx does not contain the expected MIT alternative")
    mit = source.split(start, 1)[1].split(end, 1)[0].strip().rstrip("-").rstrip()
    if "Copyright" not in mit or "Permission is hereby granted" not in mit:
        raise ValueError("ufbx MIT alternative is incomplete")
    return "MIT License\n\n" + mit + "\n"


def redistribution_notices(dist, config):
    artifacts = {}

    def add(path, subsystems):
        keys = ["sulfur", *(key for subsystem in subsystems
                             for key in REDISTRIBUTED_NOTICES.get(subsystem, ()))]
        notices = []
        for key in dict.fromkeys(keys):
            notice = UFBX_MIT if key == "ufbx" else LICENSE_ROOT / LICENSES[key]
            if not (dist / notice).is_file():
                raise ValueError(f"Missing redistribution notice: {notice}")
            component = {"sulfur": "Sulfur", "apache": "Vulkan-Headers"}.get(key, notice.name)
            notices.append({"component": component, "path": notice.as_posix()})
        artifacts[path.as_posix()] = {"sha256": sha256(dist / path), "notices": notices}

    for library in inventory(config):
        subsystems = PRIMARY if library.subsystem == "monolithic" else (library.subsystem,)
        if config.static:
            add(library.archive, subsystems)
        if config.shared:
            add(library.shared, subsystems)
            for alias in library.links:
                artifacts[alias.as_posix()] = artifacts[library.shared.as_posix()]

    for worker in runtime_files(config):
        adapter = worker.name.removeprefix("sulfur-").removesuffix("-worker")
        add(worker, (adapter, "embed", "network", "core"))
    return {"format": 1, "artifacts": artifacts}


def manifest(dist, config):
    libraries = []
    for library in inventory(config):
        entry = {
            "subsystem": library.subsystem,
            "model": library.model,
            "requires": library.requires,
            "static_link_flags": static_linkopts(library, config),
        }
        if config.static:
            entry["static"] = library.archive.as_posix()
        if config.shared:
            elf = elf_properties(dist / library.shared)
            entry["shared"] = library.shared.as_posix()
            entry["soname"] = elf["SONAME"][0]
            entry["needed"] = elf["NEEDED"]
        libraries.append(entry)

    files = [path for path in sorted(dist.rglob("*")) if path.is_file() and path != dist / "manifest.json"]
    artifacts = []
    for path in files:
        entry = {"path": path.relative_to(dist).as_posix()}
        if path.is_symlink():
            entry["symlink"] = os.readlink(path)
        else:
            entry["size"] = path.stat().st_size
            entry["sha256"] = sha256(path)
        artifacts.append(entry)

    return {
        "project": "Sulfur",
        "version": VERSION,
        "target_os": "linux",
        "architecture": "x86_64",
        "included_subsystems": [name for name in config.libraries if name not in ADAPTERS],
        "included_adapters": [name.removeprefix("embed-") for name in config.libraries if name in ADAPTERS],
        "python_abi": config.python_abi if "embed-python" in config.libraries else None,
        "external_runtimes": {
            name: external_runtime(config, name) for name in config.libraries
            if external_runtime(config, name) is not None
        },
        "libraries": libraries,
        "shared_libraries": [entry["shared"] for entry in libraries if "shared" in entry],
        "static_libraries": [entry["static"] for entry in libraries if "static" in entry],
        "public_headers": [path.relative_to(dist).as_posix() for path in files if path.is_relative_to(dist / "include")],
        "runtime_resources": [path.as_posix() for path in runtime_files(config)],
        "licenses": [path.relative_to(dist).as_posix() for path in files if path.is_relative_to(dist / LICENSE_ROOT)],
        "artifacts": artifacts,
    }


# Windows x64 SDK: static libraries built with clang-cl (MSVC ABI). It holds every library that
# builds on Windows, with third-party import libraries in lib/ and their DLLs in bin/.
WINDOWS_UNSUPPORTED = ast.literal_eval(re.search(
    r"^WINDOWS_UNSUPPORTED = (\[[^\]]*\])", (ROOT / "src/distribution/archives.bzl").read_text(), re.MULTILINE).group(1))
WINDOWS_LIBRARIES = tuple(name for name in LIBRARIES if name not in WINDOWS_UNSUPPORTED)
WINDOWS_PRIMARY = tuple(name for name in PRIMARY if name in WINDOWS_LIBRARIES)
WINDOWS_NAME = f"sulfur-{VERSION}-windows-x86_64"
WINDOWS_VULKAN_LOADER = Path("lib/vulkan-1.lib")
WINDOWS_LICENSES = {"cpython": "CPython-LICENSE.txt"}


def windows_library(subsystem):
    return Path("lib") / ("sulfur.lib" if subsystem == "monolithic" else f"sulfur-{subsystem}.lib")


def windows_notices():
    names = ["sulfur", "apache"]
    for subsystem in WINDOWS_LIBRARIES:
        names.extend(name for name in REDISTRIBUTED_NOTICES.get(subsystem, ())
                     if name not in ("apache", "xdg_toplevel_icon"))  # Win32 windows use no Wayland protocol
        names.extend(EXTERNAL_RUNTIME_NOTICES.get(subsystem, ()))
    return list(dict.fromkeys(names))


def windows_license_paths():
    return [LICENSE_ROOT / WINDOWS_LICENSES.get(name, LICENSES[name]) for name in windows_notices()]

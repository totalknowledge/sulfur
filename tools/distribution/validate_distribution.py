from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys

from distribution import (
    ADAPTERS, LIBRARIES, MAJOR, PRIMARY, ROOT, LICENSE_ROOT, RUNTIME_ROOT, STANDARD, VERSION, configuration, configuration_arguments, declared_symbols,
    REDISTRIBUTION_MANIFEST, UFBX_MIT, elf_properties, external_runtime, inventory, license_paths, manifest,
    pkgconfig, public_headers, redistribution_notices, run, runtime_files, symbols, ufbx_mit_text,
)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def regular(path):
    return not path.is_symlink() and path.is_file() and path.stat().st_size > 0


def loader_environment():
    return {key: value for key, value in os.environ.items() if not key.startswith("LD_")}


def checked_elf(path, soname=None, runpaths=(), dependencies=None, runtime=None):
    info = run(["file", "-b", path])
    require("ELF 64-bit" in info and "x86-64" in info, f"incorrect ELF format: {path}")
    dynamic = elf_properties(path)
    if soname:
        require("shared object" in info and dynamic["SONAME"] == [soname], f"incorrect SONAME or ELF type: {path}")
    paths = dynamic["RUNPATH"] + dynamic["RPATH"]
    require(set(path for group in paths for path in group.split(":")) <= set(runpaths),
            f"unexpected runtime search path in {path}: {paths}")
    if dependencies is not None:
        actual = {name for name in dynamic["NEEDED"] if name.startswith("libsulfur")}
        require(actual <= dependencies, f"undeclared Sulfur dependencies in {path}: {sorted(actual - dependencies)}")
    require(all("/" not in name for name in dynamic["NEEDED"]), f"path embedded in ELF dependency: {path}")
    external = runtime["library"] if runtime else None
    crypto = {name for name in dynamic["NEEDED"] if re.fullmatch(r"lib(?:crypto|ssl)\.so(?:\..+)?", name)}
    require(crypto == ({"libcrypto.so.3"} if external == "libcrypto.so.3" else set()),
            f"incorrect direct OpenSSL dependency in {path}: {crypto}")
    actual = {name for name in dynamic["NEEDED"] if name.startswith("libpython") or name == "libjvm.so"} | crypto
    require(actual == ({external} if external else set()), f"incorrect external runtime ABI in {path}: {actual}")
    env = loader_environment()
    result = subprocess.run(["ldd", path], text=True, capture_output=True, env=env)
    missing = set(re.findall(r"^\s*(\S+)\s+=> not found", result.stdout, re.MULTILINE))
    require(result.returncode == 0 and missing <= ({external} if external and external != "libcrypto.so.3" else set()),
            f"unresolved required dependencies in {path}\n{result.stdout}{result.stderr}")
    if not missing:
        result = subprocess.run(["ldd", "-r", path], text=True, capture_output=True, env=env)
        require(result.returncode == 0 and not re.search(r"undefined symbol|not found", result.stdout + result.stderr),
                f"unresolved runtime dependencies in {path}\n{result.stdout}{result.stderr}")
    return dynamic


def check_union(group, model, linkage, public, interfaces, full):
    definitions = {}
    for library, names in group.items():
        if library.model != model:
            continue
        for name in names:
            if name.startswith("sulfur_") or name in public or name in interfaces:
                require(name not in definitions, f"{linkage} {model} duplicate definition of {name}: "
                        f"{definitions.get(name)} and {library.stem}")
                definitions[name] = library.stem
    if full:
        missing = public - definitions.keys()
        require(not missing, f"{linkage} {model} missing public symbols: {', '.join(sorted(missing))}")


def validate(dist, config):
    require(dist.is_dir(), f"missing distribution directory: {dist}")
    require((dist / "lib").is_dir(), f"missing library directory: {dist / 'lib'}")
    require(regular(dist / "VERSION") and (dist / "VERSION").read_text().strip() == VERSION,
            "missing or incorrect VERSION metadata")

    require(all(path == dist / LICENSE_ROOT for path in (dist / RUNTIME_ROOT).glob("*")),
            "unexpected Python, Java or other runtime tree in the SDK")
    for path in dist.rglob("*"):
        require(not re.fullmatch(r"libpython.*\.so(?:\..*)?|libjvm\.so|python3\.15t?", path.name),
                f"unexpected external runtime artifact: {path}")
        require(not re.fullmatch(r"lib(?:crypto|ssl)(?:\.a|\.so(?:\..*)?)|openssl|picotls|picoquic", path.name) and
                path.suffix not in (".c", ".cc", ".cpp", ".S"), f"unexpected source or OpenSSL artifact: {path}")

    sul = set(public_headers(config))
    require(set(path.relative_to(dist) for path in (dist / "include/sulfur").rglob("*.h")) == sul,
            "public Sulfur header inventory differs from include/sulfur")
    for header in sul | {Path("include/vulkan/vulkan.h"), Path("include/vulkan/vulkan_core.h"),
                        Path("include/vk_video/vulkan_video_codecs_common.h")}:
        require(regular(dist / header), f"missing or malformed public header: {header}")
    for header_dir in (dist / "include").iterdir():
        require(header_dir.name in ("sulfur", "vulkan", "vk_video"), f"unexpected include tree: {header_dir}")
    version_header = dist / "include/sulfur/version_values.h"
    parts = VERSION.split(".")
    require(len(parts) in (3, 4) and (len(parts) == 3 or parts[3].isdigit()),
            f"invalid release version: {VERSION}")
    major, year, date = parts[0], parts[1], parts[2]
    values = {"MAJOR": int(major), "YEAR": int(year), "MONTH": int(date[:2]), "DAY": int(date[2:]),
              "STRING": f'"{VERSION}"'}
    require(all(f"#define SULFUR_VERSION_{key} {value}" in version_header.read_text().splitlines()
                for key, value in values.items()), "public version macros disagree with the release")
    for header in sul - {Path("include/sulfur/version_values.h")}:
        require((dist / header).read_bytes() == (ROOT / header).read_bytes(),
                f"out-of-date public header: {header}")
    webtransport_header = Path("include/sulfur/webtransport.h")
    if webtransport_header in sul:
        content = (dist / webtransport_header).read_text()
        require(not re.search(r"\b(?:picoquic_|picowt_|h3zero_|ptls_|OPENSSL_|SSL_|X509_|EVP_)|"
                              r'#\s*include\s*[<"](?:openssl|picotls|picoquic|h3zero)', content),
                "public WebTransport header exposes backend types")

    public = declared_symbols(dist / header for header in sul)
    mesh_api = declared_symbols([dist / "include/sulfur/mesh.h"])
    cache_api = declared_symbols([dist / "include/sulfur/cache.h"])
    asset_api = declared_symbols([dist / "include/sulfur/format/asset.h"])
    interfaces = set(re.findall(r"^\s+(\w+);$", (ROOT / "src/distribution/core_exports.lds").read_text(), re.MULTILINE))
    shared_symbols, static_symbols = {}, {}
    expected = set()
    for library in inventory(config):
        kind = library.subsystem
        required_symbols = (
            {LIBRARIES[name]["symbol"] for name in PRIMARY} if kind == "monolithic" else {LIBRARIES[kind]["symbol"]}
        )
        if kind in ("core", "monolithic"):
            required_symbols.update(cache_api)
        if kind in ("scene", "monolithic"):
            required_symbols.update(mesh_api)
        if kind in ("network", "monolithic"):
            required_symbols.update(asset_api)
        runtime = external_runtime(config, kind)

        if config.shared:
            expected.update((library.shared, *library.links))
            path = dist / library.shared
            require(regular(path), f"missing or empty shared library: {path}")
            for link, dest in library.links.items():
                require((dist / link).is_symlink() and os.readlink(dist / link) == dest and (dist / link).is_file(),
                        f"missing or broken library symlink: {link} -> {dest}")
            allowed = {f"libsulfur-{dep}.so.{MAJOR}" if dep != "monolithic" else f"libsulfur.so.{MAJOR}"
                       for dep in library.requires}
            info = checked_elf(path, library.soname, ["$ORIGIN"], allowed, runtime)
            if kind in ADAPTERS:
                provider = "libsulfur-embed" if library.model == "modular" else "libsulfur"
                require(f"{provider}.so.{MAJOR}" in info["NEEDED"], f"{path} is disconnected from its embedding implementation")
            definitions = symbols(path, shared=True)
            require(required_symbols <= definitions, f"{path} missing required symbols: {required_symbols - definitions}")
            require(definitions <= public | interfaces,
                    f"{path} exports undesignated symbols: {sorted(definitions - public - interfaces)}")
            shared_symbols[library] = definitions

        if config.static:
            expected.add(library.archive)
            path = dist / library.archive
            require(regular(path), f"missing or empty static archive: {path}")
            with path.open("rb") as archive:
                require(archive.read(8) == b"!<arch>\n", f"invalid or thin static archive: {path}")
            objects = run(["ar", "t", path]).splitlines()
            require(objects and all(member.endswith(".o") for member in objects),
                    f"static archive must contain compiled object files: {path}")
            definitions = symbols(path)
            require(required_symbols <= definitions, f"{path} missing required symbols: {required_symbols - definitions}")
            require(not any(name.startswith("XML_") for name in definitions),
                    f"{path} contains unprefixed Expat symbols")
            require(not any(name.startswith(("OPENSSL_", "OSSL_", "SSL_", "X509_", "EVP_", "CRYPTO_", "BIO_",
                                             "PEM_", "ASN1_", "BN_", "RSA_")) for name in definitions),
                    f"{path} incorporates OpenSSL objects")
            backend = {name for name in definitions if name.startswith(("picoquic_", "picowt_", "h3zero_", "ptls_"))}
            if kind == "network-webtransport":
                require({"picoquic_create", "h3zero_callback", "ptls_openssl_init_verify_certificate"} <= backend and
                        not any("minicrypto" in name for name in backend),
                        f"{path} lacks the OpenSSL WebTransport backend or includes Minicrypto")
            else:
                require(not backend and not any(name.startswith("sulfur_webtransport_") for name in definitions),
                        f"{path} contains WebTransport objects")
            static_symbols[library] = definitions

        if config.shared and config.static:
            missing = (static_symbols[library] & public) - shared_symbols[library]
            require(not missing, f"{library.shared} does not export its public symbols: {sorted(missing)}")

    actual = {
        path.relative_to(dist) for directory in (dist / "lib", dist / "monolithic/lib")
        for path in directory.glob("libsulfur*")
    }
    require(actual == expected, f"library inventory differs: {sorted(actual ^ expected)}")
    for model in ["modular", "monolithic"] if config.monolithic else ["modular"]:
        if config.static:
            check_union(static_symbols, model, "static", public, interfaces, set(STANDARD) <= set(config.libraries))
        if config.shared:
            check_union(shared_symbols, model, "shared", public, interfaces, set(STANDARD) <= set(config.libraries))

    workers = set(runtime_files(config))
    require({path.relative_to(dist) for path in (dist / "libexec").glob("*")} == workers,
            "SDK worker inventory differs")
    for path in workers:
        require(regular(dist / path) and os.access(dist / path, os.X_OK), f"missing or invalid worker: {path}")
        subsystem = path.name.removeprefix("sulfur-").removesuffix("-worker")
        checked_elf(dist / path, dependencies=set(), runtime=external_runtime(config, subsystem))
    for path in license_paths(config):
        require(regular(dist / path), f"missing license notice: {path}")

    if "ufbx" in config.notices:
        require(regular(dist / UFBX_MIT) and (dist / UFBX_MIT).read_text() == ufbx_mit_text(dist),
                "missing or incorrect ufbx MIT option")
    notice_manifest = dist / REDISTRIBUTION_MANIFEST
    require(regular(notice_manifest) and json.loads(notice_manifest.read_text()) == redistribution_notices(dist, config),
            "redistribution notice inventory differs from the staged artifacts")

    metadata = pkgconfig(config)
    directories = {path.parent for path in metadata}
    pkg_env = {**os.environ, "PKG_CONFIG_PATH": "", "PKG_CONFIG_LIBDIR": os.pathsep.join(str(dist / path) for path in directories)}
    for path, contents in metadata.items():
        require(regular(dist / path) and (dist / path).read_text() == contents,
                f"missing or incorrect pkg-config metadata: {path}")
        require(run(["pkg-config", "--modversion", path.stem], env=pkg_env).strip() == VERSION,
                f"pkg-config cannot resolve {path.stem}")

    require(regular(dist / "manifest.json"), "missing manifest.json")
    require(all(path.is_file() and path.relative_to(dist) in expected for path in dist.rglob("*") if path.is_symlink()),
            "unexpected or broken symlink in the SDK")
    require(json.loads((dist / "manifest.json").read_text()) == manifest(dist, config),
            "manifest differs from the inventory and staged artifacts")
    print(f"PASS: {len(static_symbols)} regular archives, {len(shared_symbols)} ELF libraries and {len(sul)} Sulfur headers")


def main():
    parser = argparse.ArgumentParser(description="Validate the Sulfur SDK")
    configuration_arguments(parser)
    args = parser.parse_args()
    dist = args.output.resolve()
    config = configuration(parser, args, monolithic=(dist / "monolithic").exists())
    try:
        validate(dist, config)
    except (OSError, ValueError, IndexError, subprocess.CalledProcessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

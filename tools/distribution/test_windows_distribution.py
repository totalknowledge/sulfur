#!/usr/bin/env python3
"""Test the packaged Windows Sulfur SDK with external clang-cl consumers.

Extracts the .zip, compiles every public header in one translation unit, builds and runs a version
program against sulfur-core.lib, and links each static library alone with the libraries and link
inputs its manifest entry declares, plus the monolithic sulfur.lib with every primary subsystem and
each companion against sulfur.lib. A missing library, undeclared dependency or missing import
library fails the link.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

from distribution import LIBRARIES, VERSION, WINDOWS_NAME, WINDOWS_PRIMARY
from test_distribution import MATH_CLIENT, MIXED_CLIENT


def compile_and_link(sdk, work, name, source, libraries, runtime_kind):
    source_path = work / f"{name}.c"
    source_path.write_text(source)
    executable = work / f"{name}.exe"
    kinds = [runtime_kind] if runtime_kind else ["MD", "MT"]
    errors = []
    for kind in kinds:
        command = [os.environ.get("CC", "clang-cl"), "/nologo", f"/{kind}", "/clang:-std=c23", "-fuse-ld=lld",
                   "/I", str(sdk / "include"), str(source_path), f"/Fe{executable}",
                   "/link", f"/LIBPATH:{sdk / 'lib'}", *libraries]
        result = subprocess.run(command, cwd=work, text=True, capture_output=True)
        if result.returncode == 0:
            return executable
        errors.append(f"/{kind}: {' '.join(command)}\n{result.stdout}{result.stderr}")
    raise ValueError(f"{name} failed to build:\n" + "\n".join(errors))


def closure(manifest, names):
    entries = {entry["subsystem"]: entry for entry in manifest["libraries"]}
    seen, pending = [], list(names)
    while pending:
        name = pending.pop(0)
        if name not in seen:
            seen.append(name)
            pending.extend(entries[name]["requires"])
    libraries, link = [], []
    for name in seen:
        libraries.append(Path(entries[name]["static"]).name)
        link += [Path(item).name if "/" in item else item for item in entries[name]["link"]]
    return list(dict.fromkeys(libraries + link))


def references(names):
    symbols = [LIBRARIES[name]["symbol"] for name in names]
    declarations = "".join(f"void {symbol}(void);\n" for symbol in symbols)
    table = ", ".join(f"(void (*)(void)){symbol}" for symbol in symbols)
    return f"""#include <stdio.h>
{declarations}
int main(void)
{{
    void (*volatile functions[])(void) = {{{table}}};
    printf("%zu symbols\\n", sizeof(functions) / sizeof(functions[0]));
    return functions[0] == 0;
}}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    args = parser.parse_args()
    try:
        with tempfile.TemporaryDirectory(prefix="sulfur-windows-consumer-") as directory:
            temporary = Path(directory)
            with zipfile.ZipFile(args.archive) as archive:
                archive.extractall(temporary)
            sdk = temporary / WINDOWS_NAME
            manifest = json.loads((sdk / "manifest.json").read_text())
            if manifest["version"] != VERSION:
                raise ValueError(f"manifest version {manifest['version']} is not {VERSION}")
            runtime_kind = manifest.get("msvc_runtime")
            work = temporary / "work"
            work.mkdir()

            headers = "".join(f"#include <{header.removeprefix('include/')}>\n"
                              for header in manifest["public_headers"] if header.startswith("include/sulfur/"))
            source = headers + """#include <stdio.h>
int main(void)
{
    printf("%s\\n", SULFUR_VERSION_STRING);
    return 0;
}
"""
            program = compile_and_link(sdk, work, "version", source, closure(manifest, ["core"]), runtime_kind)
            environment = {**os.environ, "PATH": str(sdk / "bin") + os.pathsep + os.environ.get("PATH", "")}
            printed = subprocess.run([program], text=True, capture_output=True, check=True, env=environment).stdout.strip()
            if printed != VERSION:
                raise ValueError(f"version program printed {printed!r}, not {VERSION}")
            print(f"PASS: every public header compiles with clang-cl and sulfur-core.lib reports {printed}")

            for entry in manifest["libraries"]:
                name = entry["subsystem"]
                if name == "monolithic":
                    continue
                compile_and_link(sdk, work, f"link-{name}", references([name]), closure(manifest, [name]), runtime_kind)
                print(f"PASS: sulfur-{name}.lib links with its declared dependencies")

            monolithic = next(entry for entry in manifest["libraries"] if entry["subsystem"] == "monolithic")
            mono_link = ["sulfur.lib", *(Path(item).name if "/" in item else item for item in monolithic["link"])]
            system = Path(os.environ["SystemRoot"]) / "System32"
            runtime = {**os.environ, "PATH": os.pathsep.join([str(sdk / "bin"), str(system)])}
            for model, libraries in (("modular", closure(manifest, WINDOWS_PRIMARY)), ("monolithic", mono_link)):
                for name, source in (("scheduled-math", MATH_CLIENT), ("mixed-math", MIXED_CLIENT)):
                    program = compile_and_link(sdk, work, f"{name}-{model}", source, libraries, runtime_kind)
                    subprocess.run([program], cwd=work, check=True, env=runtime)
                    print(f"PASS: {model} {name} dispatched scheduled work")
            compile_and_link(sdk, work, "link-monolithic", references(WINDOWS_PRIMARY), mono_link, runtime_kind)
            print(f"PASS: sulfur.lib links all {len(WINDOWS_PRIMARY)} primary subsystems")
            for entry in manifest["libraries"]:
                name = entry["subsystem"]
                if name == "monolithic" or name in WINDOWS_PRIMARY:
                    continue
                companion = [Path(entry["static"]).name, *(Path(item).name if "/" in item else item for item in entry["link"])]
                companion += [item for item in mono_link if item not in companion]
                entries = {item["subsystem"]: item for item in manifest["libraries"]}
                for dependency in entry["requires"]:
                    if dependency not in WINDOWS_PRIMARY:
                        companion.append(Path(entries[dependency]["static"]).name)
                        companion += [Path(item).name if "/" in item else item for item in entries[dependency]["link"]]
                compile_and_link(sdk, work, f"link-monolithic-{name}", references([name]),
                                 list(dict.fromkeys(companion)), runtime_kind)
                print(f"PASS: sulfur-{name}.lib links against sulfur.lib")
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

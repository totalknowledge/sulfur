#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

from distribution import ADAPTERS, COMPANIONS, DIST, MAJOR, NETWORK_COMPANIONS, PRIMARY, ROOT, VERSION, run
from validate_distribution import loader_environment, require

MATH_WORK = """#include <sulfur/math.h>
#include <stdio.h>

static int scheduled_math(void)
{
    static uint32_t iterations[1024U * 1024U];
    sulfur_math_context *context = NULL;
    sulfur_math_diagnostics diagnostics = {0};
    if (sulfur_math_context_create(&context) != SULFUR_STATUS_SUCCESS) return 1;
    const sulfur_status status = sulfur_mandelbrot_f32(context, 1024U, 1024U,
        0.0f, 4.0f, 0.0f, 0.125f, 128U, iterations);
    const sulfur_status inspected = sulfur_math_last_diagnostics(context, &diagnostics);
    sulfur_math_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS || inspected != SULFUR_STATUS_SUCCESS) return 2;
    if (diagnostics.path != SULFUR_MATH_EXECUTION_SCHEDULED ||
        !diagnostics.participating_devices || !diagnostics.dispatches ||
        !diagnostics.queue_submissions) {
        fprintf(stderr, "Math path %d, discovered %zu, eligible %zu, participating %zu, %s %s\\n",
            (int)diagnostics.path, diagnostics.discovered_devices, diagnostics.eligible_devices,
            diagnostics.participating_devices, diagnostics.selection_reason, diagnostics.exclusion_reason);
        return 3;
    }
    for (size_t row = 0; row < 1024U; ++row) {
        if (iterations[row * 1024U] != 128U || iterations[row * 1024U + 1023U] != 1U) return 4;
    }
    return 0;
}
"""

MATH_CLIENT = MATH_WORK + "int main(void) { return scheduled_math(); }\n"
MIXED_CLIENT = MATH_WORK + """#include <sulfur/graphics.h>
#include <sulfur/compute.h>

int main(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_compute_program *program = NULL;
    const sulfur_compute_program_description invalid = {0};
    if (sulfur_compute_program_create(&invalid, &program) != SULFUR_STATUS_INVALID_PROGRAM) return 5;
    if (sulfur_graphics_context_create(&graphics) != SULFUR_STATUS_SUCCESS) return 6;
    int result = 7;
    if (sulfur_graphics_offscreen_target_create(graphics, 16U, 16U, &target) == SULFUR_STATUS_SUCCESS) {
        uint8_t pixels[16 * 16 * 4] = {0};
        result = scheduled_math();
        if (!result && (sulfur_graphics_begin(target, 16U, 16U, 1.0f) != SULFUR_STATUS_SUCCESS ||
            sulfur_graphics_clear(target, (sulfur_graphics_color){1, 0, 0, 1}) != SULFUR_STATUS_SUCCESS ||
            sulfur_graphics_end(target) != SULFUR_STATUS_SUCCESS ||
            sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels)) != SULFUR_STATUS_SUCCESS ||
            pixels[0] != 255U || pixels[1] || pixels[2] || pixels[3] != 255U)) result = 8;
        sulfur_graphics_target_destroy(target);
    }
    if (sulfur_graphics_context_destroy(graphics) != SULFUR_STATUS_SUCCESS) return 9;
    return result;
}
"""

# Companions the general consumer links. WebTransport companions get their own consumer with system OpenSSL.
LINKED_COMPANIONS = tuple(name for name in COMPANIONS if name not in NETWORK_COMPANIONS)


def negative_checks(temporary):
    validator = ROOT / "tools/distribution/validate_distribution.py"
    environment = {**os.environ, "PYTHONPATH": str(validator.parent)}
    incomplete = temporary / "incomplete"
    for expected in ("missing distribution directory", "missing library directory", "public Sulfur header inventory"):
        check = subprocess.run([sys.executable, "-B", validator, "--output", incomplete], text=True, capture_output=True, env=environment)
        require(check.returncode != 0 and expected in check.stderr, f"invalid SDK was accepted: {check.stdout}{check.stderr}")
        print(f"PASS: rejected {expected}")
        if expected == "missing distribution directory":
            incomplete.mkdir()
        elif expected == "missing library directory":
            (incomplete / "lib").mkdir()
            (incomplete / "VERSION").write_text(VERSION + "\n")
            (incomplete / "manifest.json").write_text("{}\n")
    copied_openssl = incomplete / "lib" / "libcrypto.so.3"
    copied_openssl.write_text("unwanted runtime")
    check = subprocess.run([sys.executable, "-B", validator, "--output", incomplete], text=True, capture_output=True, env=environment)
    require(check.returncode != 0 and "unexpected source or OpenSSL artifact" in check.stderr,
            f"invalid SDK accepted a bundled OpenSSL runtime: {check.stdout}{check.stderr}")
    print("PASS: rejected bundled OpenSSL runtime")


def webtransport_build_isolation(temporary, startup, options):
    output_base = temporary / "bazel"
    bazel = [os.environ.get("BAZEL", "bazel"), *startup, f"--output_base={output_base}"]
    targets = ["//:sulfur-core", "//:libsulfur_core_shared", "//:sulfur-sdk-monolithic",
               f"//:libsulfur.so.{VERSION}", "//tests/unit:http_test"]
    try:
        subprocess.run([*bazel, "test", *options, "--build_tests_only=false", *targets], cwd=ROOT, check=True)
        repos = list((output_base / "external").glob("*sulfur_webtransport_*"))
        require(not repos, f"Core, monolithic and HTTP targets fetched the WebTransport stack: {repos}")
        graph = run([*bazel, "aquery", *options, 'mnemonic("CppLink|CppArchive", deps(set(' +
                     " ".join(targets) + ")))"], cwd=ROOT)
        require("sulfur_webtransport_" not in graph, "standard targets include a WebTransport build or linker input")
        print("PASS: fresh Core, monolithic and HTTP builds fetched no WebTransport dependencies")
    finally:
        subprocess.run([*bazel, "shutdown", "--repo_contents_cache="], cwd=ROOT, check=False)


def removed_artifact_checks(sdk, python_abi):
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
            check = subprocess.run([sys.executable, "-B", validator, "--output", sdk, "--python-abi", python_abi], text=True, capture_output=True)
            require(check.returncode != 0 and expected in check.stderr, f"invalid SDK was accepted: {check.stdout}{check.stderr}")
            print(f"PASS: rejected missing {path}")
        finally:
            saved.rename(artifact)


    for name in ("python", "java"):
        unwanted = sdk / "share" / "sulfur" / name
        unwanted.mkdir()
        (unwanted / "unexpected").write_text("external runtime")
        try:
            check = subprocess.run([sys.executable, "-B", validator, "--output", sdk, "--python-abi", python_abi], text=True, capture_output=True)
            require(check.returncode != 0 and "unexpected Python, Java" in check.stderr,
                    f"SDK accepted copied {name} tree: {check.stdout}{check.stderr}")
            print(f"PASS: rejected copied {name} tree")
        finally:
            shutil.rmtree(unwanted)


def provision(sdk, python_home, java_home):
    requirements = json.loads((sdk / "manifest.json").read_text())["external_runtimes"]
    home = {"embed-python": python_home, "embed-java": java_home}
    directories = {}
    for name, runtime in requirements.items():
        if name == "network-webtransport":
            continue
        root = home[name]
        require(root is not None, f"missing external {name} runtime; provide --{name.removeprefix('embed-')}-home "
                f"with {runtime['library']} ({runtime['version']}, {runtime['abi']})")
        root = root.resolve()
        candidates = [root / "lib", root / "lib64"] if name == "embed-python" else [root / "lib" / "server"]
        directory = next((path for path in candidates if (path / runtime["library"]).is_file()), None)
        require(directory is not None, f"missing {runtime['library']} for {name} under {root}")
        if name == "embed-python":
            version = runtime["version"] + ("t" if runtime["abi"] == "free_threaded" else "")
            require((directory / f"python{version}" / "encodings" / "__init__.py").is_file(),
                    f"missing CPython {version} standard library under {directory}")
        else:
            require((root / "lib" / "modules").is_file() and re.search(r'^JAVA_VERSION="25[."]',
                    (root / "release").read_text(), re.MULTILINE), f"missing compatible Java 25 runtime under {root}")
        directories[name] = directory
    return directories


def webtransport_consumers(sdk, temporary):
    manifest = json.loads((sdk / "manifest.json").read_text())
    expected = {"library": "libcrypto.so.3", "version": "3.5", "abi": "OpenSSL 3"}
    runtime = manifest["external_runtimes"].get("network-webtransport")
    require(runtime == expected, f"missing or incorrect WebTransport runtime metadata: {runtime}")
    fixtures = temporary / "credentials"
    fixtures.mkdir()
    run(["bash", ROOT / "tests/integration/distribution/webtransport_credentials.sh", fixtures])
    arguments = [str(fixtures / name) for name in (
        "webtransport-ca.pem", "webtransport-server.pem", "webtransport-server.key", "webtransport-unrelated.pem",
    )]
    source = ROOT / "tests/integration/distribution/webtransport_consumer.c"
    seen = set()
    for library in manifest["libraries"]:
        component = library["subsystem"]
        if component not in ("network-webtransport", "network-webtransport-audio"):
            continue
        mono = library["model"] == "monolithic"
        libdir = sdk / ("monolithic/lib" if mono else "lib")
        package = f"sulfur-{'monolithic-' if mono else ''}{component}"
        flags_for_source = ["-DSULFUR_WEBTRANSPORT_TEST_AUDIO"] if component == "network-webtransport-audio" else []
        for static in (False, True):
            if ("static" if static else "shared") not in library:
                continue
            env = loader_environment()
            env.update(PKG_CONFIG_PATH="", PKG_CONFIG_LIBDIR=str(libdir / "pkgconfig"))
            flags = shlex.split(run(["pkg-config", *(["--static"] if static else []), "--libs", package], env=env))
            if static:
                flags = [str(libdir / ("lib" + flag[2:] + ".a")) if flag.startswith("-lsulfur") else flag for flag in flags]
                flags = ["-Wl,--start-group", *flags, "-Wl,--end-group"]
            executable = temporary / "webtransport-consumer"
            run([os.environ.get("CC", "clang"), "-std=c23", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
                 *flags_for_source, "-I", sdk / "include", source, "-o", executable,
                 f"-Wl,-rpath,{libdir}", f"-Wl,-rpath-link,{libdir}", *flags], env=env)
            loaded = run(["ldd", executable], env=env)
            crypto = re.search(r"^\s*libcrypto\.so\.3 => (\S+)", loaded, re.MULTILINE)
            require(crypto is not None and "not found" not in loaded and
                    not Path(crypto[1]).resolve().is_relative_to(sdk), loaded)
            subprocess.run([executable, *arguments], env=env, check=True, timeout=10)
            linkage = "static" if static else "shared"
            seen.add((library["model"], linkage))
            print(f"PASS: {library['model']} {linkage} {component} consumer with system OpenSSL")
    require(seen, "SDK contains no WebTransport libraries to exercise")


def consumer(source, cwd, sdk, packages, runtimes, *, static, mono, forbidden=None, args=None):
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
    runtime_dirs = list(runtimes.values()) if source.stem == "consumer" else []
    if runtime_dirs:
        env["LD_LIBRARY_PATH"] = os.pathsep.join(str(path) for path in runtime_dirs)
        env["SULFUR_PYTHON_HOME"] = str(runtimes["embed-python"].parent)
    subprocess.run([
        os.environ.get("CC", "clang"), "-std=c23", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
        *cflags, source.name, "-o", executable, f"-Wl,-rpath,{':'.join(runtime_paths)}",
        f"-Wl,-rpath-link,{libdir}", *(f"-L{path}" for path in runtime_dirs), *libs,
    ], cwd=cwd, env=env, check=True)

    loaded = run(["ldd", executable], cwd=cwd, env=env)
    require("not found" not in loaded, loaded)
    if forbidden:
        require(not re.search(forbidden, loaded), f"{packages} loaded unrelated dependencies:\n{loaded}")
    sulfur = set(re.findall(r"^\s*(libsulfur\S+)", loaded, re.MULTILINE))
    if static:
        require(not sulfur, f"static application loaded shared Sulfur libraries: {sulfur}")
    elif mono:
        expected = {f"libsulfur.so.{MAJOR}"}
        if source.stem == "consumer":
            expected |= {f"libsulfur-{name}.so.{MAJOR}" for name in LINKED_COMPANIONS}
        require(sulfur == expected, f"monolithic application loaded an incorrect set of libraries: {sulfur}")
    elif source.stem == "scheduled_math":
        require(f"libsulfur-compute.so.{MAJOR}" in sulfur, loaded)
        require("libvulkan.so.1" in loaded, loaded)
    elif source.stem == "consumer":
        expected = {f"libsulfur-{name}.so.{MAJOR}" for name in (*PRIMARY, *LINKED_COMPANIONS)}
        require(sulfur == expected, f"modular application loaded an incorrect set of libraries: {sulfur}")
    require(all(Path(path).resolve().is_relative_to(libdir) for path in
                re.findall(r"^\s*libsulfur\S+\s+=>\s+(\S+)", loaded, re.MULTILINE)),
            f"application loaded a Sulfur library outside the relocated SDK:\n{loaded}")
    arguments = [str(sdk / "libexec"), *(str(runtimes[name]) for name in ("embed-python", "embed-java"))] \
        if runtime_dirs else []
    if source.stem == "round_trip_test":
        arguments = [str(cwd / "external-video.webm")]
        if not mono:
            require(not re.search(r"lib(?:vulkan|pipewire|wayland)|libsulfur-format-(?:audio|model|image|x3d)", loaded),
                    f"video loading links unrelated format or platform libraries:\n{loaded}")
    subprocess.run([executable, *(arguments if args is None else args)], cwd=cwd, env=env, check=True)


def modular_capabilities(cwd, sdk, config):
    scene = cwd / "load_scene.c"
    pane = cwd / "virtual_pane.c"
    video = cwd / "round_trip_test.c"
    physics = cwd / "physics_test.c"
    shutil.copy2(ROOT / "tests/unit" / physics.name, physics)
    shutil.copy2(ROOT / "tests/integration/video" / video.name, video)
    scene.write_text(r"""
#include <assert.h>
#include <string.h>
#include <sulfur/format/scene_document.h>

int main(int argc, char **argv)
{
    (void)argv;
    const char json[] = "{\"asset\":{\"version\":\"2.0\"},\"nodes\":[{}],\"scenes\":[{\"nodes\":[0]}],\"scene\":0}";
    const size_t size = (sizeof(json) + 2U) & ~3U;
    unsigned char glb[20 + size];
    memset(glb, ' ', sizeof(glb));
    const unsigned char header[20] = {
        'g','l','T','F', 2,0,0,0, sizeof(glb),0,0,0, size,0,0,0, 'J','S','O','N'
    };
    memcpy(glb, header, sizeof(header));
    memcpy(glb + sizeof(header), json, sizeof(json) - 1U);
    sulfur_scene_document *document = NULL;
    assert(sulfur_scene_document_load_memory(glb, sizeof(glb), "scene.glb", NULL, NULL, &document) ==
        SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance = NULL;
    assert(sulfur_scene_document_instance_create(document, &instance) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_document_runtime *runtime = NULL;
    assert(sulfur_scene_document_runtime_create(document, instance, NULL, &runtime) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_document_runtime_step(runtime, 0, 1) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
    const char x3d[] = "<X3D profile='Immersive' version='4.0'><Scene><Shape><Box/></Shape></Scene></X3D>";
    sulfur_scene_document_diagnostic diagnostic = {0};
    const sulfur_status status = sulfur_scene_document_load_memory(x3d, sizeof(x3d) - 1, "scene.x3d",
        NULL, &diagnostic, &document);
    if (argc > 1) {
        assert(status == SULFUR_STATUS_SUCCESS && sulfur_scene_document_get_x3d(document) != NULL);
        sulfur_scene_document_destroy(document);
    } else {
        assert(status == SULFUR_STATUS_UNSUPPORTED && document == NULL);
        assert(diagnostic.kind == SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_UNSUPPORTED);
    }
    return 0;
}
""")
    pane.write_text(r"""
#include <assert.h>
#include <sulfur/format/image.h>
#include <sulfur/graphics.h>
#include <sulfur/window.h>

int main(void)
{
    sulfur_graphics_context *graphics = NULL;
    assert(sulfur_graphics_context_create(&graphics) == SULFUR_STATUS_SUCCESS);
    sulfur_pane *pane = NULL;
    assert(sulfur_pane_create_virtual(graphics, 16, 16, &pane) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_pane_set_layout(pane, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_ROW}) ==
        SULFUR_STATUS_SUCCESS);
    unsigned char red[] = {255, 0, 0, 255};
    const sulfur_image_information info = {.width = 1, .height = 1, .stride = 4, .byte_count = 4,
        .pixel_format = SULFUR_IMAGE_RGBA8, .alpha_mode = SULFUR_IMAGE_ALPHA_STRAIGHT,
        .color_encoding = SULFUR_IMAGE_COLOR_SRGB};
    sulfur_image *image = NULL;
    assert(sulfur_image_create(&info, red, NULL, &image) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_texture *texture = NULL;
    assert(sulfur_graphics_texture_create_from_image(graphics, image, &texture) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target *target = NULL;
    assert(sulfur_pane_frame_begin(pane, &target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_clear(target, (sulfur_graphics_color){1, 0, 0, 1}) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_pane_frame_end(pane) == SULFUR_STATUS_SUCCESS);
    unsigned char pixels[16 * 16 * 4];
    assert(sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels)) == SULFUR_STATUS_SUCCESS);
    assert(pixels[0] == 255 && pixels[1] == 0 && pixels[2] == 0 && pixels[3] == 255);
    sulfur_graphics_texture_release(texture);
    sulfur_image_destroy(image);
    sulfur_pane_destroy(pane);
    assert(sulfur_graphics_context_destroy(graphics) == SULFUR_STATUS_SUCCESS);
    return 0;
}
""")
    for static in (False, True):
        linkage = "static" if static else "shared"
        installed = {library["subsystem"] for library in config["libraries"]
                     if library["model"] == "modular" and linkage in library}
        if "format-scene" in installed:
            x3d_shared = not static and "format-x3d" in installed
            consumer(scene, cwd, sdk, ["sulfur-format-scene"], {}, static=static, mono=False,
                     forbidden=r"libsulfur-(?:format-x3d|format-audio|format-video|scene-audio|audio|embed)|libvulkan",
                     args=["x3d"] if x3d_shared else [])
            if static and "format-x3d" in installed:
                consumer(scene, cwd, sdk, ["sulfur-format-x3d"], {}, static=True, mono=False, args=["x3d"])
            print(f"PASS: {linkage} GLB scene loading with independent X3D availability")
        if "physics" in installed:
            math = sdk / "include/sulfur/physics.h"
            physics_package = sdk / "lib/pkgconfig/sulfur-physics.pc"
            physics_library = sdk / ("lib/libsulfur-physics.a" if static else f"lib/libsulfur-physics.so.{VERSION}")
            require(math.is_file() and physics_package.is_file() and physics_library.is_file(),
                    f"missing {linkage} Physics SDK artifacts")
            consumer(physics, cwd, sdk, ["sulfur-physics"], {}, static=static, mono=False,
                     forbidden=r"libsulfur-(?:scene|graphics|window|pane|ui|format-|network|embed)")
            print(f"PASS: {linkage} headless rigid-body simulation with the scoped Physics package")
        if "pane" in installed:
            consumer(pane, cwd, sdk, ["sulfur-pane"], {}, static=static, mono=False,
                     forbidden=r"libsulfur-(?:window|format-|video|audio|embed)|libwayland|libxkbcommon")
            print(f"PASS: {linkage} virtual pane rendering with native image storage")
        if "format-video" in installed:
            consumer(video, cwd, sdk, ["sulfur-format-video"], {}, static=static, mono=False)
            print(f"PASS: {linkage} video round trip with the scoped format package")


def main():
    parser = argparse.ArgumentParser(description="Test the released Sulfur SDK with external C applications")
    parser.add_argument("--output", type=Path, default=DIST)
    parser.add_argument("--negative-only", action="store_true")
    parser.add_argument("--webtransport-only", action="store_true")
    parser.add_argument("--webtransport-build-isolation", action="store_true")
    parser.add_argument("--bazel-startup-option", action="append", default=[])
    parser.add_argument("--bazel-option", action="append", default=[])
    parser.add_argument("--python-home", type=Path, default=os.environ.get("SULFUR_PYTHON_HOME"))
    parser.add_argument("--java-home", type=Path, default=os.environ.get("JAVA_HOME"))
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="sulfur-sdk-consumer-") as directory:
        temporary = Path(directory)
        if args.webtransport_build_isolation:
            webtransport_build_isolation(temporary, args.bazel_startup_option, args.bazel_option)
            return
        negative_checks(temporary)
        if args.negative_only:
            return
        sdk = temporary / "sdk"
        shutil.copytree(args.output, sdk, symlinks=True)
        if args.webtransport_only:
            webtransport_consumers(sdk, temporary)
            return
        config = json.loads((sdk / "manifest.json").read_text())
        cwd = temporary / "application"
        cwd.mkdir()
        modular_capabilities(cwd, sdk, config)
        if set(NETWORK_COMPANIONS) & set(config["included_subsystems"]):
            webtransport_consumers(sdk, temporary)
        if not set(PRIMARY) <= set(config["included_subsystems"]):
            return
        abi = config["python_abi"]
        removed_artifact_checks(sdk, abi or "regular")
        runtimes = provision(sdk, args.python_home, args.java_home)
        sources = [ROOT / "tests/integration/distribution/consumer.c",
                   ROOT / "tests/integration/format/gltf_distribution_test.c"]
        for source in sources:
            shutil.copy2(source, cwd / source.name)
        math_client = cwd / "scheduled_math.c"
        math_client.write_text(MATH_CLIENT)
        mixed_client = cwd / "mixed_math.c"
        mixed_client.write_text(MIXED_CLIENT)
        for mono in (False, True) if (sdk / "monolithic").is_dir() else (False,):
            aggregate = "sulfur-monolithic" if mono else "sulfur"
            adapters = [f"{aggregate}-{name}" for name in LINKED_COMPANIONS]
            for static in (False, True):
                consumer(math_client, cwd, sdk, [aggregate], {}, static=static, mono=mono)
                consumer(mixed_client, cwd, sdk, [aggregate], {}, static=static, mono=mono)
                consumer(sources[0], cwd, sdk, [aggregate, *adapters], runtimes, static=static, mono=mono)
                consumer(sources[1], cwd, sdk, [aggregate] if mono else ["sulfur-format-model", "sulfur-graphics"], runtimes, static=static, mono=mono)
                if mono:
                    consumer(cwd / "physics_test.c", cwd, sdk, [aggregate], {}, static=static, mono=True)
                    consumer(cwd / "round_trip_test.c", cwd, sdk, [aggregate], runtimes, static=static, mono=True)
                print(f"PASS: {'monolithic' if mono else 'modular'} {'static' if static else 'shared'} external consumers")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        sys.exit(1)

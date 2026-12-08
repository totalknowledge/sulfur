<p align="center"><img src="website/assets/sulfur.png" alt="Sulfur logo" width="128"></p>

# Sulfur

[![Release](https://img.shields.io/github/v/release/totalknowledge/sulfur)](https://github.com/totalknowledge/sulfur/releases)
[![Linux SDK](https://github.com/totalknowledge/sulfur/actions/workflows/release.yml/badge.svg)](https://github.com/totalknowledge/sulfur/actions/workflows/release.yml)
[![MIT license](https://img.shields.io/badge/license-MIT-yellow)](LICENSE)
[![Documentation](https://img.shields.io/badge/docs-Sulfur-f4cf32)](https://totalknowledge.github.io/sulfur/)

[**Download Sulfur SDK 0.26.1219**](https://github.com/totalknowledge/sulfur/releases/download/v0.26.1219/sulfur-linux-x86_64.tar.gz) · [SHA-256 checksum](https://github.com/totalknowledge/sulfur/releases/download/v0.26.1219/sulfur-linux-x86_64.tar.gz.sha256) · [Changelog](https://totalknowledge.github.io/sulfur/changelog.html#0261219) · [Release issue](https://github.com/totalknowledge/sulfur/issues/40)

Sulfur is a C23 foundation for native applications. It brings together scientific computing, simulation, Vulkan rendering, desktop UI, multimedia and embedded scripting. Use it to build a numerical tool, a visualization, a desktop application or a game.

- Run native Math without Vulkan or use adaptive execution for supported bulk workloads.
- Draw 2D and 3D content in Wayland windows, virtual panes or offscreen Vulkan targets.
- Load mixed-format scenes, images, SVG, audio, video and scripts through capability-based APIs.
- Link the individual libraries you use or choose the bundled SDK.

[Website](https://totalknowledge.github.io/sulfur/) · [API reference](https://totalknowledge.github.io/sulfur/api/index.html) · [Examples](https://totalknowledge.github.io/sulfur/examples.html) · [Benchmarks](https://totalknowledge.github.io/sulfur/benchmarks.html) · [Changelog](https://totalknowledge.github.io/sulfur/changelog.html)

## Install the SDK

Download the Linux x86-64 tarball and its SHA-256 file from [GitHub Releases](https://github.com/totalknowledge/sulfur/releases). Verify the checksum with `sha256sum -c`, extract the tarball, and point `PKG_CONFIG_PATH` at the SDK's `lib/pkgconfig`. For shared linking, make the SDK's `lib` directory discoverable by the system loader.

The SDK includes modular and monolithic libraries in static and shared forms. This example uses the modular `sulfur-format-scene` package. For bundled linking use `sulfur-monolithic` from `monolithic/lib/pkgconfig`. [Installation and system dependencies](https://totalknowledge.github.io/sulfur/downloads.html)

## Load a scene

Save as `inspect.c`. The same call accepts supported scene formats from a local file, URL or registered resource provider.

```c
#include <stdio.h>
#include <sulfur/format/scene_document.h>

int main(int argc, char **argv)
{
    if (argc != 2) {
        fputs("Usage: inspect SCENE_LOCATION\n", stderr);
        return 2;
    }

    sulfur_scene_document *scene = NULL;
    sulfur_status status = sulfur_scene_load(argv[1], &scene);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s: %s\n", argv[1], sulfur_status_string(status));
        return 1;
    }
    puts("Scene loaded.");
    sulfur_scene_document_destroy(scene);
    return 0;
}
```

```bash
clang -std=c23 inspect.c $(pkg-config --cflags --libs sulfur-format-scene) -o inspect
./inspect model.glb
```

See the [quick start](https://totalknowledge.github.io/sulfur/getting-started.html) for visual resources, Math, Audio and scripting.

## Build from source

Sulfur is under active development. Linux x86-64 is the current SDK platform. A full build uses a C23 compiler, Bazel, Linux development packages and the pinned dependencies in [MODULE.bazel](MODULE.bazel).

```bash
bazel build --config=release //...
bazel test //...
./scripts/package-release /path/to/release-output
```

[Build prerequisites](https://totalknowledge.github.io/sulfur/technical-reference.html#building) · [Repository examples](examples/) · [Technical documentation](https://totalknowledge.github.io/sulfur/technical-reference.html)

## Run on Windows

The native window and graphics build supports x64 Windows 10 (version 1703 or later) and Windows 11 with a Vulkan-capable graphics driver. It builds the `sulfur_window` library and a demo using the Win32 window backend and the existing Vulkan renderer. The build includes panes, keyboard and mouse input, and local TrueType fonts.

Open an MSYS2 CLANG64 shell in the checkout. Install the build tools once, then build and run the demo.

```sh
pacman -S --needed mingw-w64-clang-x86_64-{clang,cmake,ninja,shaderc,spirv-tools,vulkan-headers,vulkan-loader}
cmake -S . -B build/windows -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_BUILD_TYPE=Release
cmake --build build/windows
./build/windows/sulfur_window_demo.exe
```

You can launch the built executable from Explorer or PowerShell. It uses the Vulkan runtime installed by your graphics driver. Run it with `--smoke` to present a frame and close automatically. The full SDK release, existing showcase, and Linux services use the Linux build above.

## Explore the graphics showcase

Run `bazel run //examples/graphics:showcase` on a Wayland desktop. Use the arrow buttons or Page Up and Page Down to browse the seven Graphics pages in one window. Start a Window demonstration with `--demo NAME`, for example `--demo virtual_pane`.

```bash
bazel run //examples:showcase -- --list
bazel run //examples:showcase -- --demo planetary_frames --frames 120
bazel run //examples:showcase -- --demo shared_animation --headless --frames 3
```

[Showcase and separate model, geometry and image galleries](https://totalknowledge.github.io/sulfur/examples.html)

## Explore the UI showcase

Run `bazel run //examples/ui:showcase` on a Wayland desktop to see the desktop controls in light and dark themes. Its tabs cover Controls (buttons, radio buttons, segmented groups, steppers, checkboxes and switches), Inputs and menus (menus, selects, typeahead, text fields and syntax-colored multiline text), Collections (list, tree and sortable table), Progress (bars and spinners) and Modals (tooltips, dialogs, popovers, cards and notifications). Each tab shows the default look next to an SVG-skinned version.

## Architectural Contract

Applications choose capabilities and supply intent and constraints. Sulfur resolves adapters, devices, execution strategies and synchronization. The [full architectural contract](https://totalknowledge.github.io/sulfur/technical-reference.html#architectural-contract) governs subsystem ownership and dependency boundaries.

## Support Sulfur

If you find Sulfur useful, please consider making a donation to support its continued development. Your support helps fund new features, testing, documentation and ongoing maintenance.

Sulfur is free and open-source software. Donations, code contributions, bug reports and GitHub stars are all greatly appreciated.

[**Donate to Sulfur on GitHub Sponsors**](https://github.com/sponsors/totalknowledge)

[Report an issue](https://github.com/totalknowledge/sulfur/issues) with a small reproduction and your platform details, or see the [contributor guide](https://totalknowledge.github.io/sulfur/contributing.html).

Sulfur is available under the [MIT license](LICENSE).

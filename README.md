<p align="center"><img src="website/assets/sulfur.png" alt="Sulfur logo" width="128"></p>

# Sulfur

[![Release](https://img.shields.io/github/v/release/totalknowledge/sulfur)](https://github.com/totalknowledge/sulfur/releases)
[![Linux SDK](https://github.com/totalknowledge/sulfur/actions/workflows/release.yml/badge.svg)](https://github.com/totalknowledge/sulfur/actions/workflows/release.yml)
[![MIT license](https://img.shields.io/badge/license-MIT-yellow)](LICENSE)
[![Documentation](https://img.shields.io/badge/docs-Sulfur-f4cf32)](https://totalknowledge.github.io/sulfur/)

[**Download Sulfur SDK 0.26.1221**](https://github.com/totalknowledge/sulfur/releases/download/v0.26.1221/sulfur-linux-x86_64.tar.gz) · [SHA-256 checksum](https://github.com/totalknowledge/sulfur/releases/download/v0.26.1221/sulfur-linux-x86_64.tar.gz.sha256) · [**Windows SDK (.zip)**](https://github.com/totalknowledge/sulfur/releases/download/v0.26.1221/sulfur-windows-x86_64.zip) · [Changelog](https://totalknowledge.github.io/sulfur/changelog.html#0261221) · [Release issue](https://github.com/totalknowledge/sulfur/issues/65)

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

Sulfur is under active development. Release SDKs are published for Linux x86-64 and x64 Windows, and the source builds natively on both. Both platforms use C23 and the pinned dependencies in [MODULE.bazel](MODULE.bazel).

```bash
bazel build --config=release //...
bazel test //...
./scripts/package-release /path/to/release-output
```

[Build prerequisites](https://totalknowledge.github.io/sulfur/technical-reference.html#building) · [Repository examples](examples/) · [Technical documentation](https://totalknowledge.github.io/sulfur/technical-reference.html)

## Run on Windows

Install Git for Windows, LLVM with clang-cl, and Visual Studio Build Tools with
the C++ workload and Windows SDK. Open a new terminal after installation. Bazel discovers these
tools and downloads pinned x64 Vulkan headers, the import library, and shader
tools. Set `VULKAN_SDK` to use an existing LunarG SDK instead.

```sh
bazelisk build --config=release //...
bazelisk run --config=release //examples/window:native
```

The wildcard build includes every example. The native demo uses the Vulkan
runtime supplied by the graphics driver. Pass `-- --smoke` to present one frame
and close. The Windows language example runs Python and JavaScript in process.
WebAssembly scripting builds in process on Windows and Linux.
The isolated worker examples, X3D script execution and PipeWire audio output
require Linux.

## Explore the graphics showcase

Run `bazel run //examples/graphics:showcase` on a Wayland desktop. Use the arrow buttons or Page Up and Page Down to browse the seven Graphics pages in one window. Start a Window demonstration with `--demo NAME`, for example `--demo virtual_pane`.

```bash
bazel run //examples:showcase -- --list
bazel run //examples:showcase -- --demo planetary_frames --frames 120
bazel run //examples:showcase -- --demo shared_animation --headless --frames 3
```

[Showcase and separate model, geometry and image galleries](https://totalknowledge.github.io/sulfur/examples.html)

## Draw charts

Run `bazel run //examples/graphics:showcase -- --demo charts` to see line, bar,
scatter and step charts of sample solar readings. Add `--headless --frames 2`
to render offscreen. See [the example](examples/graphics/graphics_demo.c) for
multiple series, fixed ranges and a legend.

Include `<sulfur/graphics.h>` and link `//:sulfur_graphics`. Within an active
frame, pass an array of XY points and a rectangle in drawing coordinates.
The caller owns the data and can reuse it as soon as the call returns.

```c
const sulfur_vec2d readings[] = {{6, 0.3}, {9, 3.6}, {12, 6.2}, {15, 4.4}, {18, 0.8}};
const sulfur_graphics_chart_series solar = {
    .kind = SULFUR_GRAPHICS_CHART_LINE,
    .points = readings,
    .point_count = sizeof(readings) / sizeof(*readings),
    .color = {0.23f, 0.88f, 0.73f, 1},
    .size = 3,
};
const sulfur_graphics_chart chart = {
    .series = &solar, .series_count = 1,
    .label_size = 14, .axis_color = {0.7f, 0.8f, 0.9f, 1},
};
sulfur_status status = sulfur_graphics_draw_chart(target, &chart, 20, 20, 480, 240);
```

Check the returned status and end the frame even on failure. The axes fit all
series by default. Set `x_min` and `x_max` or `y_min` and `y_max` to keep a
scale fixed across frames. Limits must contain the full data range, including
bar widths and zero for bar charts. Omit `label_size` for a sparkline without
a grid or labels.

## Explore the UI showcase

Run `bazel run //examples/ui:showcase` on Wayland to explore Basics, Inputs and Menus, Collections, Progress, Modals, and Controls. Use Basics to switch between light and dark themes.

On Basics, try the single slider and the **Range slider** below it. Drag either thumb or use Tab to switch between endpoints and arrow keys to adjust them. The checkboxes and switches apply to both sliders. Toggle **Thumb outline** to hide or restore the default outline. Turn on **Commit on release** to compare the preview with the committed range, then press Escape during a drag to cancel it.

Run `bazel run //examples/ui:numeric_stepper` to open Inputs and Menus. Try an integer quantity or a signed decimal offset under **Extended text input**. Type a value or hold either arrow to step repeatedly. Enter applies your edit and Escape restores the previous value. The next row demonstrates a masked password, a formatted phone number and an SSN showing only the last four digits.

Run `bazel run //examples/ui:file_selector` to start on Controls. Choose an existing file, a directory, or a C source or header file. Enter a path or double-click folders to navigate. In directory mode, select a folder or confirm the current directory. Cancel or press Escape to keep your previous selection.

Run `bazel run //examples/ui:color_selector` to try the Color selector on the same tab. Click the swatch or **Choose color**. Drag in the color area or use the arrow keys to adjust saturation and brightness. Tab to the hue and opacity sliders or enter hex and RGBA values. **Select color** applies the change. Escape keeps the original color.

Run `bazel run //examples/ui:datetime_selector` to try the date, time and combined selectors on Controls. Type a date as `YYYY-MM-DD` or open the calendar. Use the arrow keys to move by day or week and Page Up or Page Down to change months. Choose a day with Enter or click it. The hour and minute steppers use 24-hour time. The **Times** menu offers half-hour shortcuts.

## Architectural Contract

Applications choose capabilities and supply intent and constraints. Sulfur resolves adapters, devices, execution strategies and synchronization. The [full architectural contract](https://totalknowledge.github.io/sulfur/technical-reference.html#architectural-contract) governs subsystem ownership and dependency boundaries.

## Support Sulfur

If you find Sulfur useful, please consider making a donation to support its continued development. Your support helps fund new features, testing, documentation and ongoing maintenance.

Sulfur is free and open-source software. Donations, code contributions, bug reports and GitHub stars are all greatly appreciated.

[**Donate to Sulfur on GitHub Sponsors**](https://github.com/sponsors/totalknowledge)

[Report an issue](https://github.com/totalknowledge/sulfur/issues) with a small reproduction and your platform details, or see the [contributor guide](https://totalknowledge.github.io/sulfur/contributing.html).

Sulfur is available under the [MIT license](LICENSE).

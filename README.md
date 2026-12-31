<p align="center"><img src="website/assets/sulfur.png" alt="Sulfur logo" width="128"></p>

# Sulfur

[Release](https://github.com/totalknowledge/sulfur/releases) · [Linux SDK](https://totalknowledge.github.io/sulfur/downloads.html) · [MIT license](https://github.com/totalknowledge/sulfur/blob/main/LICENSE) · [Documentation](https://totalknowledge.github.io/sulfur/index.html)

**[Download Sulfur SDK 0.26.1231](https://totalknowledge.github.io/sulfur/downloads.html)** · [Windows SDK (.zip)](https://totalknowledge.github.io/sulfur/downloads.html#verify-windows) · [Changelog](https://totalknowledge.github.io/sulfur/changelog.html)

Sulfur is a C23 foundation for cross-device compute, high-level scientific math, and cross-platform 2D and 3D graphics and visualization. It pairs native FP32/FP64 mathematics and adaptive CPU/GPU execution with Vulkan rendering, mixed-format scene management, multimedia, UI and embedded scripting.

* **Cross-device compute & scheduling:** Declare SPIR-V kernels without an application-facing device argument; Sulfur handles compatible placement, synchronization and adaptive scheduling across supported CPU and GPU strategies.
* **High-level math & simulation:** Native FP32/FP64 vectors, matrices, transforms and coordinates run without Vulkan, alongside bulk reductions, sorting, FFT, statistics, ODE integration, spatial queries and rigid-body physics.
* **2D & 3D graphics and visualization:** Render vector shapes, SVG, text, textures, 3D meshes, materials, lighting, shadows and decals to Wayland windows, Win32 windows, virtual panes or offscreen Vulkan targets.
* **Modular or bundled SDK:** Load mixed-format scenes (glTF, GLB, OBJ, FBX, X3D), audio, video and scripts through capability-based APIs, and link only the libraries you use or the monolithic bundle.

[Website](https://totalknowledge.github.io/sulfur/index.html) · [API reference](https://totalknowledge.github.io/sulfur/api/index.html) · [Examples](https://totalknowledge.github.io/sulfur/examples.html) · [Benchmarks](https://totalknowledge.github.io/sulfur/benchmarks.html) · [Changelog](https://totalknowledge.github.io/sulfur/changelog.html)

## What’s new in 0.26.1231

Text drawing now reads each glyph outline edge once per pixel instead of once per coverage sample, and `sulfur_ui_render_pane` reuses an unchanged interface's last frame automatically so applications no longer maintain dirty flags. New draw-count tests, pull-request software-Vulkan timing checks, and release GPU timing verification guard against rendering regressions.

This release also adds multilingual UI text shaping and right-to-left layout mirroring, isolated AppContainer sandbox workers on Windows, Windows WebTransport verification and socket startup diagnostics, Scheduler fixed-cost split preservation, and Linux sandbox `rseq` support.

## Install the SDK

Download the Linux x86-64 tarball and its SHA-256 file from [Downloads](https://totalknowledge.github.io/sulfur/downloads.html). Verify the checksum with `sha256sum -c`, extract the tarball, and point `PKG_CONFIG_PATH` at the SDK's `lib/pkgconfig`. For shared linking, make the SDK's `lib` directory discoverable by the system loader.

The SDK includes modular and monolithic libraries in static and shared forms. For bundled linking use `sulfur-monolithic` from `monolithic/lib/pkgconfig`.

[Installation and system dependencies](https://totalknowledge.github.io/sulfur/downloads.html#system-dependencies)

## Quick start

### Native math (no Vulkan required)

Link `sulfur-math` for FP32/FP64 vectors, matrices, transforms and coordinates without initializing a graphics or compute device.

    #include <stdio.h>
    #include <sulfur/math/vector.h>

    int main(void)
    {
        const sulfur_vec3f x = {1.0f, 2.0f, 3.0f};
        const sulfur_vec3f y = {2.0f, 0.0f, 1.0f};
        printf("%g\n", (double)sulfur_vec3f_dot(x, y));
        return 0;
    }

    clang -std=c23 dot.c $(pkg-config --cflags --libs sulfur-math) -o dot
    ./dot

### Load a scene

Save as `inspect.c`. The same call accepts supported scene formats from a local file, URL or registered resource provider.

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

    clang -std=c23 inspect.c $(pkg-config --cflags --libs sulfur-format-scene) -o inspect
    ./inspect model.glb

See the [quick start](https://totalknowledge.github.io/sulfur/getting-started.html) for visual resources, compute pipelines, physics, audio and scripting.

## Build from source

Sulfur is under active development. Release SDKs are published for Linux x86-64 and x64 Windows, and the source builds natively on both using C23 and the pinned dependencies in `MODULE.bazel`.

    bazel build --config=release //...
    bazel test //...
    ./scripts/package-release /path/to/release-output

Each test has a time limit. On a slow machine, pass `--test_timeout=<seconds>` to `bazel test` to set the limit for that run.

[Build prerequisites](https://totalknowledge.github.io/sulfur/downloads.html#system-dependencies) · [Repository examples](https://totalknowledge.github.io/sulfur/examples.html) · [Technical documentation](https://totalknowledge.github.io/sulfur/technical-reference.html)

## Run on Windows

Turn on Windows Developer Mode, which Bazel needs to create symbolic links. Install Git for Windows, LLVM with `clang-cl`, and Visual Studio Build Tools with the C++ workload and Windows SDK. Open a new terminal after installation. Bazel discovers these tools and downloads pinned x64 Vulkan headers, the import library and shader tools. Set `VULKAN_SDK` to use an existing LunarG SDK instead.

    bazelisk build --config=release //...
    bazelisk run --config=release //examples/window:native

The wildcard build includes every example. The native demo uses the Vulkan runtime supplied by the graphics driver. Pass `-- --smoke` to present one frame and close. The Windows language example runs Python, JavaScript and WebAssembly in process. Windows sandbox requests use AppContainer workers for JavaScript, Python, Java and WebAssembly. X3D uses the JavaScript worker. Install the SDK in a directory readable and executable by **ALL APPLICATION PACKAGES**. Keep private application data outside that directory. The workers are in `bin`, with the Java worker in `bin/server` beside the JVM. Worker launch fails if Windows cannot establish isolation. Windows audio playback uses WASAPI; PipeWire remains the Linux backend.

For Windows WebTransport, link the libraries listed for `network-webtransport` in the SDK manifest, including `lib/libcrypto.lib`. Deploy `bin/libcrypto-3-x64.dll` beside the executable. Allow UDP on the server port. Run `bazel test //:webtransport_test //:webtransport_audio_test` with the OpenSSL CLI available to generate test certificates.

## Explore the examples

| Area | Command | What it shows |
| :--- | :--- | :--- |
| Adaptive compute | `bazel run //examples/scheduler:rotation` | Adaptive CPU/GPU execution and scheduling |
| Native math | `bazel run //examples/math:vector` | FP32/FP64 vector operations without Vulkan |
| Graphics showcase | `bazel run //examples/graphics:showcase` | Seven 2D/3D demonstrations in one window |
| Scientific visualization | `bazel run //examples/graphics:showcase -- --demo planetary_frames` | Coordinate frames and 3D transforms |
| Scene & animation | `bazel run //examples/graphics:fbx` | Animated FBX scenes and clip browsing |
| Mixed-format scenes | `bazel run //examples/graphics:x3d -- --frames 120` | X3D gallery and generic scene runtime |
| Virtual panes | `bazel run //examples/graphics:showcase -- --demo virtual_pane` | Offscreen pane rendering and compositing |

Pass `--list` to `//examples:showcase` for page names and numbers, `--frames N` for a finite run, or `--headless` for offscreen Vulkan execution. Additional galleries cover geometry, materials, OBJ, raster/SVG artwork, UI controls, video playback and embedded scripting.

[Detailed example inventory](https://totalknowledge.github.io/sulfur/technical-reference.html#examples)

## Architectural Contract

Applications choose capabilities and supply intent and constraints. Sulfur resolves adapters, devices, execution strategies and synchronization. The [full architectural contract](https://totalknowledge.github.io/sulfur/architecture.html) governs subsystem ownership and dependency boundaries.

## Support Sulfur

If you find Sulfur useful, please consider making a donation to support its continued development. Your support helps fund new features, testing, documentation and ongoing maintenance.

Sulfur is free and open-source software. Donations, code contributions, bug reports and GitHub stars are all greatly appreciated.

[**Donate to Sulfur on GitHub Sponsors**](https://github.com/sponsors/totalknowledge)

[Report an issue](https://github.com/totalknowledge/sulfur/issues) with a small reproduction and your platform details, or see the [contributor guide](https://totalknowledge.github.io/sulfur/contributing.html).

Sulfur is available under the [MIT license](LICENSE).

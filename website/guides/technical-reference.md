# Technical reference

Sulfur is a general-purpose, high-performance application development framework written in C. It is designed to provide an integrated foundation for computation, scientific modeling, physics, graphics, windowing, user interfaces, and native system interaction.

Sulfur uses Vulkan as its primary GPU execution foundation while supporting native CPU execution and operating system functionality. It is not limited to a graphics framework, game engine, mathematical library, or Vulkan wrapper.

## Capabilities

Sulfur is intended to support:

- Parallel and general-purpose computation
- Mathematical and numerical operations
- Scientific and physics simulation
- Vulkan graphics and visualization
- Native and offscreen rendering
- Window creation and presentation
- Keyboard, pointer, touch, and controller input
- Audio processing and rendering
- General-purpose desktop user interfaces
- CPU and GPU resource discovery and utilization

Capabilities are independent. A command-line numerical application should not require windowing or graphics initialization, and an offscreen graphics application should not require a window or UI.

## Architectural Contract

This contract governs new designs and changes to Sulfur. It takes precedence over conflicting implementation patterns, examples, and API recipes. Existing entry points that conflict with it are migration work for the roadmap.

### Public API

Public APIs must be generic and organized around capabilities. Applications describe what they want to accomplish. They may specify desired output formats, operational requirements, and resource constraints. Sulfur determines how to carry out the operation.

- Applications must not select computational devices or coordinate CPU/GPU execution, resource transfers, or Vulkan synchronization.
- Applications must not select or register format adapters or codec implementations, or dispatch operations by file format.
- Using a public capability must never require knowledge of a particular file format adapter, scripting engine, platform backend, codec implementation, or execution device. A language or format can identify the data or requested output while Sulfur resolves the implementation.
- A generic interface must carry out the operation through Sulfur. A wrapper that hands specific adapters or their coordination back to the caller does not satisfy this contract.

### Adapters

Adapters translate format-specific, language-specific, or platform-specific representations into Sulfur's common data and operations. They own source-specific interpretation and diagnostics. Adapters must reuse foundational functionality and add any missing general capability to its owning subsystem. Adapters must use another subsystem's supported interfaces and must never mutate its private implementation state.

X3D, glTF, GLB, FBX, and OBJ must all use the same Scene, Mesh, Math, Animation, and Graphics foundations as applicable. A scene containing resources of multiple supported formats must work through the same public operations without application-managed dispatch.

### Foundational ownership

| Subsystem | Owns |
| --- | --- |
| Math | Mathematical operations, including geometry and physics |
| Mesh | Mesh construction and manipulation |
| Scene | Scene representation and management |
| Animation | Animation processing and playback |
| Graphics | Rendering |
| Audio | Sound processing and playback |
| Video | Video processing and playback |
| Device | Automatic computational device management |
| Memory | Computational resource management |
| Scheduler | Workload distribution |
| Assets | Resource locations, provider dispatch and bounded retrieval |
| Embed | Common scripting execution and bindings |
| Event and Runtime | Event dispatch and the execution lifecycle |

Foundations own reusable functionality independently of their consumers. Foundational subsystems must never depend on specific format adapters. Device, Memory, Scheduler, and the execution infrastructure own device selection, resource placement and transfers, and execution coordination within Sulfur. Graphics owns Vulkan synchronization for rendering.

### Modularity

Every subsystem must remain independently usable wherever its operational requirements permit. Optional adapters and integrations must keep their dependencies out of unrelated foundational libraries. Native Math must operate without Vulkan. Graphics must operate without audio or video codecs. Audio must operate without Graphics. Headless Scene processing must operate without Windowing. Script execution must work with only the runtime needed for the script.

Sulfur must support modular and monolithic distributions. The build or installation determines which modules and adapters are available. Sulfur resolves the available implementations internally. Computation remains independent of Graphics. A central application object, mandatory event loop, or application-specific entity model is unnecessary.

### Implementation discipline

1. Identify the foundational subsystem that owns the capability.
2. Check the repository for equivalent functionality.
3. Extend the existing generic implementation and route consumers through it.
4. Check the public interface for unnecessary implementation details and responsibilities that belong inside Sulfur.
5. Verify that the dependency direction and the modular and monolithic builds preserve subsystem independence.

## Project Layout

```text
include/sulfur/    Public Sulfur headers
src/device/       Vulkan device discovery and logical devices
src/core/          Framework infrastructure
src/system/        Operating system and hardware integration
src/memory/        Vulkan buffer allocation, mapping and transfers
src/compute/       Vulkan computational programs and execution
src/scheduler/     Adaptive partitioning across computational devices
src/math/          Mathematical and numerical computation
src/math/physics/  Rigid-body and scientific simulation
src/graphics/      Vulkan graphics and visualization
src/window/        Native window and presentation support
src/input/         Input discovery and event handling
src/audio/         Audio contexts, device discovery and platform backends
src/ui/            General-purpose user interface support
src/internal/      Private implementation definitions
tests/unit/        Isolated unit tests
tests/integration/ Cross-subsystem integration tests
examples/          Independent supported examples
sandbox/           Experimental and exploratory applications
benchmarks/        Performance benchmarks
docs/              Documentation
dist/              Generated Linux SDK (ignored by Git)
tools/dependencies/ Bazel dependency build metadata
```

The source directories define organizational boundaries, not mandatory implementation dependencies.

## Graphics frame example

Run `bazel run //examples/graphics:showcase -- --demo window` on a Wayland desktop. The [window example](../../examples/window/window.c) shows the requested and effective decorations above the same Vulkan content in each mode.

## Geometry example

Build the optimized example with `bazel build --config=release //examples/graphics:showcase`, then run `bazel run --config=release //examples/graphics:showcase -- --demo geometry` on a Wayland desktop. The planar geometry page renders a non-indexed, per-vertex colored triangle, an indexed quadrilateral, and a custom indexed shape through `sulfur_graphics_draw`. The quadrilateral is drawn twice with different uniform RGBA colors to demonstrate reuse and alpha blending. The source is [examples/window/geometry.c](../../examples/window/geometry.c).

## Spatial example

Run `bazel run //examples/graphics:showcase -- --demo spatial` on a Wayland desktop. Three intersecting, rotating meshes reuse one indexed, per-vertex colored cube geometry. The camera moves around the meshes, and the example alternates between perspective and orthographic projection. A planar rectangle remains visible over the spatial scene. The source is [examples/window/spatial.c](../../examples/window/spatial.c).

## Dimensions example

Run `bazel run //examples/graphics:showcase -- --demo dimensions` on a Wayland desktop to see five panes built with the same Graphics API: traditional 2D, transformed 2D, an isometric scene in a buffered pane, camera-facing spatial sprites rendered into a virtual pane, and perspective meshes from a three-quarter camera with screen-coordinate text and planar overlays. The virtual pane is composited into the fourth window pane. Run `bazel run //examples/graphics:showcase -- --demo dimensions --headless` to render its mixed-dimensional virtual scene without a window. The source is [examples/window/dimensions.c](../../examples/window/dimensions.c).

Run `bazel run --config=release //examples/graphics:showcase -- --demo graphics_demo` for the integrated decorated-window example. It combines animated depth-tested geometry, a scrolling planar map, an isometric view, sprite-derived textured geometry, text and shape overlays, a virtual pane shown as a texture, an independently buffered static pane, and partially and completely overlapping panes. Resize or move the window between displays to exercise logical sizing and display scaling; the map, spatial, and isometric panes keep independent mappings, while two panes move continuously. Set `--retention 0.0..1.0` after `--` to choose the hybrid rendering preference, and optionally `--frames N` to stop after a finite number of frames. Use `--headless --frames N` for the finite offscreen virtual-pane demonstration. The example creates its geometry and texture resources once, reuses them across frames, and prints pane retention and GPU memory statistics every 120 window frames. The source is [examples/graphics/graphics_demo.c](../../examples/graphics/graphics_demo.c). Use `--list` to find the focused pages in the same executable.

Run `bazel run //examples/graphics:showcase -- --demo vulkan_interop` to see Sulfur geometry, an application-owned Vulkan pipeline drawing the same indexed vertex buffer, and a later Sulfur overlay in one pane and frame. Add `--headless --frames 1` to render and verify an offscreen frame. The source is [examples/window/vulkan_interop.c](../../examples/window/vulkan_interop.c).

## Polygons example

Run `bazel run //examples/graphics:showcase -- --demo polygons` on a Wayland desktop to render a rectangle, star, irregular concave polygon, and polygon with an interior hole. Each uses `sulfur_graphics_polygon_create`; the star also uses generated texture coordinates. The first contour is the outer boundary and any later contours are interior holes. Contours may use either winding direction, but self-intersections, touching contours, and nested holes are rejected. Geometry is triangulated once at creation and then drawn through the generic geometry API. The source is [examples/window/polygons.c](../../examples/window/polygons.c).

## Sprite geometry example

Run `bazel run //examples:sprite_geometry` on a Wayland desktop to compare rectangular textured sprites with low, medium, and high fidelity silhouette meshes. The example uses generated RGBA images, including an image with a hole and a disconnected island. It overlays mesh vertices and triangle edges, and prints vertex counts and generation times. Run `bazel run //examples:sprite_geometry -- --headless` to generate and inspect the meshes without opening a window. `sulfur_graphics_sprite_geometry_create` accepts decoded RGBA pixels and alpha threshold, maximum contour error in image pixels, vertex limit, and edge padding in source pixels. Pixels with alpha greater than the threshold are visible. An unchanged update reuses the existing mesh; image or setting changes regenerate it. Boundaries that touch at a pixel corner use exact pixel-run triangles to preserve their visible cells. `SULFUR_STATUS_INVALID_RANGE` reports a vertex limit that cannot accommodate the requested fidelity, with the required count in `required_vertices`. Mesh views and geometry pointers are borrowed until the next successful update or destruction. Image file decoding is a separate work unit. The source is [examples/window/sprite_geometry.c](../../examples/window/sprite_geometry.c).

## Bouncing balls example

Build with `bazel build //examples/graphics:showcase`. On a Wayland desktop, `bazel run //examples/graphics:showcase -- --demo balls` shows balls moving and colliding inside a pane. [examples/window/balls.c](../../examples/window/balls.c) owns the positions, velocities, radii, and inverse masses; `sulfur_circles_step_f32` performs motion and collision calculations. The corresponding FP64 operation is also available. Both use caller-owned arrays and run without a graphics context.

## Textures example

Run `bazel run //examples/graphics:showcase -- --demo textures` on a Wayland desktop to render a generated 128 × 128 RGBA texture atlas across indexed quads and non-indexed triangles sharing one texture, demonstrating nearest and linear sampling, partial atlas regions, transparent sprites, and live partial texture updates via `sulfur_graphics_texture_update`. The source is [examples/window/textures.c](../../examples/window/textures.c).

## Virtual pane example

Run `bazel run //examples/graphics:showcase -- --demo virtual_pane` to demonstrate offscreen virtual panes. The example draws animated geometry into a 256 × 256 virtual pane, composites it into a second virtual pane, and displays both GPU textures with different transformations and sampling modes. Add `--headless` to run the same composition offscreen. The source is [examples/window/virtual_pane.c](../../examples/window/virtual_pane.c).

## Buffered panes example

Run `bazel run //examples/graphics:showcase -- --demo buffered_panes` on a Wayland desktop to display a moving, transparent buffered foreground over an animated direct background. The foreground is drawn once and its GPU image is composited again as its position and stacking order change. The example prints foreground render and reuse counts every 120 frames; normally the render count remains at one while reuse grows. The source is [examples/window/buffered_panes.c](../../examples/window/buffered_panes.c).

## Hybrid rendering example

Run `bazel run //examples/graphics:showcase -- --demo hybrid --retention 0.0`, `0.5`, or `1.0` on a Wayland desktop. The same geometry and pane drawing calls are used at each setting. The example prints direct and buffered pane counts, cache hits, pane redraws and retained GPU image bytes. The source is [examples/window/hybrid.c](../../examples/window/hybrid.c).

## Text example

Run `bazel run //examples/graphics:showcase -- --demo text` (optionally passing `--font /path/to/font.ttf`) on a Wayland desktop to render UTF-8 text at multiple sizes, alignments, colors, opacities, and static/animated rotations over textured geometry and within overlapping panes. The source is [examples/window/text.c](../../examples/window/text.c).

## Technology

- C23
- Bazel 9.3.3
- Bzlmod
- `rules_cc`
- Clang by default; GCC remains supported
- Vulkan 1.4 SDK tooling
- cmocka

The public Bazel target for execution and adaptive Math is `//:sulfur`. Public headers live under `include/sulfur/`, and public symbols use the `sulfur_` prefix.
The Bazel toolchain selects Clang through `.bazelrc`. To build with GCC instead, pass `--repo_env=CC=gcc` to Bazel.

## Building

Bazel retrieves the pinned Vulkan SDK, parsers and scripting runtimes. A
full Linux x86-64 build uses a C23 compiler, binutils, Python 3, `xxd`,
`wayland-scanner`, Wayland protocols with stable tablet, cursor shape, and
XDG toplevel icon support, and Wayland, xkbcommon, libdecor, and seccomp
development packages.
Install a Vulkan loader and driver and the libcurl runtime for execution.
The X3D unit tests use DejaVu Serif from the system fonts package
(`fonts-dejavu-core` on Debian and Ubuntu). Build native Math independently
with `bazel build //:sulfur_math_native`.

```bash
bazel build //...
bazel build --config=debug //...
bazel build --config=release //...
bazel build --config=asan //...
bazel build --config=tsan //...
bazel clean
```

## Linux SDK distribution

```bash
./scripts/distribute
./scripts/distribute --monolithic
python3 -B tools/distribution/validate_distribution.py --monolithic
python3 -B tools/distribution/test_distribution.py --python-home /opt/cpython-3.15 --java-home /opt/jdk-25
```

The default stages a shared library and a regular static archive for
every subsystem and all four language adapters. Use `--shared-only`,
`--static-only`, or one or more `--subsystem NAME` flags to select a
smaller SDK. Subsystem selection includes dependencies automatically.
Use `--python-abi free_threaded` for the pinned free-threaded CPython
variant, and pass the same selection to the standalone validator.
`--output DIRECTORY` selects a different destination. The staging command
validates a temporary tree before it replaces an existing generated copy.

Find headers under `dist/include`, libraries and pkg-config files under
`dist/lib`, workers under `dist/libexec`, and notices under
`dist/share/sulfur/licenses`. The manifest records SHA-256 checksums, SONAMEs,
and external runtime ABIs. The SDK uses the host Vulkan loader and ICD,
libcurl, Wayland, xkbcommon, and seccomp. Native windows require a Wayland
session. Provision CPython and Java separately for their adapters and workers.

- The Python adapter requires CPython 3.15 with `libpython3.15.so.1.0` or the
  free-threaded `libpython3.15t.so.1.0`, according to the SDK variant. Sulfur
  discovers the standard library near the loaded library. To set a different
  installation prefix, pass `sulfur_embed_python_config.home` or set
  `SULFUR_PYTHON_HOME` before first initialization.
- The Java adapter requires a compatible Java 25 runtime. Point the loader at
  the runtime's `lib/server` directory. Sulfur resolves the runtime image from
  the loaded `libjvm.so`.
- Make external libraries discoverable with the host loader configuration or
  `LD_LIBRARY_PATH`. Static consumers also supply the external library
  directories with `-L` or `LIBRARY_PATH` when linking with `pkg-config --static`.
- Use `sulfur_sandbox_create` for workers whose dependencies are visible through
  the system loader configuration. With a separate runtime, pass its absolute
  library directory to `sulfur_sandbox_create_with_runtime`. The worker uses it
  during bootstrap. Landlock and seccomp restrict script execution after
  initialization.
- The structural validator checks artifacts, SONAMEs, and external dependency
  metadata. The consumer test checks relocation, linking, adapter initialization
  and worker startup with the provisioned runtimes.

The pinned development builds and upstream sources are recorded in
[MODULE.bazel](../../MODULE.bazel).

```bash
export PKG_CONFIG_PATH=/path/to/sdk/lib/pkgconfig
cc -std=c23 app.c $(pkg-config --cflags --libs sulfur) -o app
```

Use the package for the capability you need.

| Package | Capability |
| --- | --- |
| `sulfur-image` | Image storage, pixel access, and image creation |
| `sulfur-format-image`, `sulfur-format-svg` | Raster decoding, SVG parsing, and visual resource loading |
| `sulfur-format-model`, `sulfur-format-scene` | Model parsing and the generic scene document runtime |
| `sulfur-format-x3d` | X3D adapter, discovered on demand by shared scene loading |
| `sulfur-format-audio`, `sulfur-format-opus`, `sulfur-format-video` | Audio formats, standalone Opus, and video loading and recording |
| `sulfur-graphics`, `sulfur-graphics-svg`, `sulfur-graphics-video` | Rendering and the optional SVG and video bridges |
| `sulfur-pane`, `sulfur-window` | Virtual panes and layout, and native Wayland windows |

For static X3D loading, include `sulfur-format-x3d` on the link line.
`sulfur-format` is a pkg-config bundle for the format modules. The `sulfur`
package selects the primary modular libraries, and `--monolithic` also builds
the bundled library. Link to
`sulfur-embed-javascript`, `sulfur-embed-python`,
`sulfur-embed-webassembly`, or `sulfur-embed-java` to use that adapter, and
to `sulfur-audio-pipewire` for the PipeWire Audio backend.
`sulfur-scene-audio` connects Scene occurrences to Audio. The aggregate
`sulfur` module does not require PipeWire.
Configure the executable's runtime search path for the SDK's `lib`
directory. `pkg-config --static` adds static dependency flags. Select
the actual `.a` files explicitly, or use a static-only SDK. Python and Java
still need the bundled runtime shared libraries when Sulfur is linked
statically. Use the external Python runtime’s library directory and the external
Java runtime’s `lib/server` directory.

`--monolithic` also stages `monolithic/lib/libsulfur.a` and the versioned
`libsulfur.so`. Add `monolithic/lib/pkgconfig` to the pkg-config search path
and use `sulfur-monolithic`. Use its companion
`sulfur-monolithic-embed-*` entries for adapters with the monolithic
runtime and `sulfur-monolithic-audio-pipewire` for PipeWire. The
monolithic library itself does not link PipeWire. Keep one Sulfur linkage
model per process.

The SDK keeps native Math free of Vulkan. Compute owns the existing
scheduled Math and GPU entry points. Scene packages Animation, neutral
Mesh and appearance, and native font outline processing. Audio owns audio
contexts, device discovery, formats, buffers and playback streams without
Vulkan or platform audio libraries.
The PipeWire backend is the separate `sulfur-audio-pipewire` library.
Embed owns the isolated worker infrastructure. Core owns events, runtime, input,
execution policy, and native scheduling.

Set the release with `python3 tools/release/update_version.py major.YY.MMDD`.
The module declaration is the release source used by Bazel, the public
version API, and the staged metadata.

## Testing

```bash
bazel test //...
bazel test --config=debug //...
bazel test --config=asan //...
bazel test --config=tsan //...
```

Unit tests use cmocka and must not require physical Vulkan hardware. Integration tests may require a local Vulkan implementation and should be run with current hardware discovery enabled.

## Examples

```bash
bazel run //examples/device:discovery
bazel run //examples/memory:buffer
bazel run //examples/compute:rotation
bazel run //examples/scheduler:rotation
bazel run //examples/math:arithmetic
bazel run //examples/math:vector
bazel run //examples/math:matrix
bazel run //examples/math:quaternion
bazel run //examples/math:transform
bazel run //examples/math:reduction
bazel run //examples/math:benchmark
```

All examples depend only on Sulfur's public API. The Graphics, UI and Window executables open native Wayland windows and stay open until closed. Pass `--frames N` for finite execution. UI galleries still accept `--once`. Examples with an explicit `--headless` path exercise offscreen Vulkan or synthetic event handling. The virtual-pane and Vulkan interoperability examples present their work in a native window by default. The non-graphical machinery example and the headless Runtime example are outside the visual gallery.

### Visual example audit

The native checks requested two frames per executable on an isolated Wayland compositor, observed Vulkan buffer submissions to the Wayland surfaces, and checked process shutdown. Readback checks inspected actual pixels for the shared Scene demos and the offscreen Graphics integration fixtures. Input behavior and resize handling are implemented in the demos through the existing Window, Event and Input APIs. The finite run exercises initial configure, rendering and cleanup.

| Example target | Previous behavior | Changes made | Visible window | Verification result |
| --- | --- | --- | --- | --- |
| `graphics:geometry` | Separate `mesh`, `normals`, `materials`, and `shadows` executables | Consolidated Geometry, Normals, Materials, Lighting, and Shadows gallery with UI category/demo controls and shared resource reuse | Yes | Two-frame native run and offscreen readback across all nine demonstrations |
| `graphics:showcase -- --demo graphics_demo` | Pane gallery with automatic offscreen fallback | Spatial, planar, sprite, buffered and offscreen drawing | Yes | Two-frame native run and offscreen retention test |
| `graphics:images` | Separate `svg`, `png`, and `jpeg` executables | Consolidated PNG, JPEG, SVG, and WebP gallery with UI navigation, sampling/scale controls, and external image loading | Yes | Two-frame native run and offscreen readback per format (`png`, `jpeg`, `svg`, `webp`) |
| `graphics:obj` | Interactive imported OBJ viewer | Existing native path retained | Yes | Two-frame native run |
| `graphics:fbx` | Imported meshes, skin and morph animation | Uses resolved visibility, bounds and shared material variants | Yes | Two-frame native run and offscreen deformation readback |
| `graphics:showcase -- --demo mixed_coordinates` | Four independent marker definitions and meshes | One shared definition and mesh in three frames | Yes | Two-frame native run and offscreen readback |
| `graphics:showcase -- --demo balls` | 2D rigid bodies | Circle contacts with compound plane boundaries | Yes | Two-frame native run and offscreen readback |
| `graphics:showcase -- --demo physics_3d` | 3D rigid bodies | Angular integration and crate contacts | Yes | Two-frame native run and offscreen readback |
| `graphics:showcase -- --demo planetary_frames` | Moving and geodetic frames | FP64 N-body simulation with automatic execution strategy | Yes | Two-frame native run and offscreen readback |
| `graphics:showcase -- --demo custom_coordinates` | Nonlinear mapping and warped geometry | Uses the Graphics Scene renderer | Yes | Two-frame native run and offscreen readback |
| `graphics:showcase -- --demo particles` | Local and world dust, animated sprites, sparks and lit mesh debris | Explicit simulation steps and shared Scene rendering | Yes | Two-frame native run and offscreen readback |
| `graphics:showcase -- --demo procedural_forest` | Standalone example | Shared trees with independent placement and density controls | Yes | Two-frame native run and offscreen readback |
| `graphics:showcase -- --demo shared_buildings` | Standalone example | Repeated windows and doors with shared and per-building edits | Yes | Two-frame native run and offscreen readback |
| `graphics:showcase -- --demo shared_animation` | Standalone example | Shared morph animation and independent playback phases | Yes | Two-frame native run and offscreen readback |
| `ui:buttons` | Styled interactive gallery with `--once` | Added finite multi-frame execution | Yes | Two-frame native run |
| `ui:checkboxes` | Styled checkboxes with `--once` | Added finite multi-frame execution | Yes | Two-frame native run |
| `ui:sliders` | Continuous and stepped sliders with `--once` | Added finite multi-frame execution | Yes | Two-frame native run |
| `ui:panes` | Direct, buffered and virtual UI panes with `--once` | Added finite multi-frame execution | Yes | Two-frame native run |
| `ui:runtime` | Event-driven UI with `--once` | Runtime schedules successive frames in finite mode | Yes | Two-frame native run |
| `window:window` | Decoration comparison | Automatic, native libdecor, Sulfur Vulkan, and borderless | Yes | Two frames per mode |
| `window:geometry` | Built-in shapes and indexed geometry | Redraw on size or scale change and finite mode | Yes | Two-frame native run |
| `window:spatial` | Perspective and orthographic animation | Added finite mode | Yes | Two-frame native run |
| `window:dimensions` | Five pane approaches with automatic headless fallback | Native default and finite mode | Yes | Two-frame native run |
| `window:polygons` | Static triangulated shapes and textures | Redraw on size or scale change and finite mode | Yes | Two-frame native run |
| `window:sprite_geometry` | Tessellation error comparison | Redraw on size or scale change and finite mode | Yes | Two-frame native run |
| `window:panes` | Moving and overlapping panes | Added finite mode | Yes | Two-frame native run |
| `window:coordinates` | Independent pane coordinate mappings | Added finite mode | Yes | Two-frame native run |
| `window:balls` | Fixed-timestep bouncing balls | Added finite mode | Yes | Two-frame native run |
| `window:textures` | Filtering and textured panes | Added finite mode | Yes | Two-frame native run |
| `window:buffered_panes` | Direct and retained pane rendering | Added finite mode | Yes | Two-frame native run |
| `window:hybrid` | Cached and direct panes with retention control | Finite mode can be combined with retention | Yes | Two-frame native run |
| `window:virtual_pane` | Offscreen setup followed by window compositing | Direct native path and separate headless mode | Yes | Two-frame native run |
| `window:text` | Font metrics and animated pane typography | Finite mode can be combined with a font path | Yes | Two-frame native run |
| `window:vulkan_interop` | Offscreen setup followed by native interop | Direct native path and separate headless mode | Yes | Two-frame native run |

Top-level example aliases delegate to the same executables. The test runs the readback cases by default. Set `SULFUR_TEST_WAYLAND_DISPLAY` to the socket of an isolated compositor to enable the native portion.

```bash
bazel test //tests/integration/graphics:visual_examples_test --test_output=all
bazel test //tests/integration/graphics:visual_examples_test --strategy=TestRunner=local --test_env=SULFUR_TEST_WAYLAND_DISPLAY=/tmp/private-wayland
```

For interactive review, run `bazel run //tests/integration/graphics:visual_review`.
Use `-- --list` to list examples or `-- --directory ui` to review the UI examples.

## Device Discovery

This section documents the existing Vulkan discovery interface for diagnostics and maintenance. Explicit device selection in the following low-level interfaces is migration work under the [architectural contract](#architectural-contract).

Public API:

```c
sulfur_status sulfur_device_init(sulfur_device_context **context);
sulfur_status sulfur_device_count(const sulfur_device_context *context, size_t *count);
sulfur_status sulfur_device_get(const sulfur_device_context *context, size_t index,
                                sulfur_device_info *info);
void sulfur_device_destroy(sulfur_device_context *context);
```

The API reports device identity, memory heaps and types, queue families, computational capabilities, specialized hardware properties (`subgroup_size`, `subgroup_size_control`, `VK_KHR_cooperative_matrix` shapes/component types/scopes, `VK_KHR_ray_query`/`VK_KHR_acceleration_structure`/`VK_KHR_buffer_device_address`, and `VK_KHR_shader_integer_dot_product`), and device limits, explicitly distinguishing extension availability, supported features, and enabled logical device features. Vulkan types and state remain internal. Device information is valid for the lifetime of the owning discovery context.

Discovery itself does not create logical devices, acquire queues or require presentation surfaces. CPU, integrated GPU, discrete GPU, virtual GPU and other Vulkan implementations are eligible for discovery.

Run the discovery example with:

```bash
bazel run //examples/device:discovery
```

## Logical Devices and Buffers

The current low-level `sulfur_device_open(context, index, requested_features, &device)` interface opens a discovered device by index. A null feature request enables only the built-in capabilities needed for memory transfers. Requested optional features must be available or opening returns `SULFUR_STATUS_UNSUPPORTED`. `sulfur_device_enabled_features` reports the enabled set separately from the discovered capabilities. Opening requires a transfer-capable queue, with a compute-capable queue preferred; graphics and presentation are not required. Multiple logical devices can be open at once.

Graphics and Scheduler automatically reuse a compatible open logical device.
Device checks the enabled features and queue capabilities. For a window, it
also checks swapchain support and presentation to that surface. Graphics
prefers an existing device within the same hardware or CPU preference tier.
Each consumer owns its resources and command state. The native device and
instance stay alive until their last owner releases them, and Sulfur
serializes host access to a shared queue. Scheduler and compute can run
without creating windows, surfaces, or swapchains.

Create a buffer with `sulfur_buffer_create(&description, &buffer)`. Sulfur selects a device and memory type from the requested usage and placement properties. `description.usage` specifies one or more of storage, uniform, transfer source, transfer destination, vertex, index and indirect use. The implementation enables transfer access internally for reads, writes and copies regardless of the declared usage. `description.preference` selects automatic, host, device, shared, upload or readback placement. Host, shared, upload and readback require host-visible memory. Device and automatic prefer device-local memory. `description.required` specifies mandatory device-local, host-visible, coherent or cached properties; `description.preferred` only affects selection. A request with no compatible memory type returns `SULFUR_STATUS_UNSUPPORTED`. Device-local does not necessarily mean dedicated GPU memory, and shared placement does not make unsynchronized simultaneous host and device access safe.

`sulfur_buffer_get_info` returns the requested size, actual allocation size, usage, actual memory properties. Public allocations keep their device private. `sulfur_device_memory_stats` reports active buffers and allocations, current and peak bytes allocated by Sulfur, transfer totals, and per-heap budget and usage where supported. The allocation totals include temporary staging allocations while they exist; they are not total system GPU consumption. Vulkan memory budgets are advisory and can change before an allocation.

```c
uint32_t values[4] = {1, 2, 3, 4};
uint32_t output[4] = {0};
sulfur_buffer_desc description = {
    .size = sizeof(values),
    .usage = SULFUR_BUFFER_STORAGE,
    .preference = SULFUR_MEMORY_DEVICE,
};
sulfur_buffer *buffer = NULL;
sulfur_status status = sulfur_buffer_create(&description, &buffer);
if (status == SULFUR_STATUS_SUCCESS) {
    status = sulfur_buffer_write(buffer, 0, values, sizeof(values));
}
if (status == SULFUR_STATUS_SUCCESS) {
    status = sulfur_buffer_read(buffer, 0, output, sizeof(output));
}
sulfur_buffer_destroy(buffer);
```

`sulfur_buffer_write`, `sulfur_buffer_read` and `sulfur_buffer_copy` take byte offsets and a nonzero byte length. They validate ranges without overflowing. A successful call has completed its transfer before returning. Host-visible buffers use mapping; other buffers use bounded staging transfers. Cross-device copies use bounded host memory and synchronize both devices. Same-buffer copies with overlapping ranges are rejected. These calls are synchronous, and they do not synchronize external compute work; a future compute caller must complete its writes before transferring and establish the required dependency before device reads.

`sulfur_buffer_map` maps a host-visible range for read, write or read-write access. The pointer is valid only until `sulfur_buffer_unmap`, which flushes noncoherent writes. Mapping for reading invalidates noncoherent data. Only one mapping per buffer is allowed, and buffer reads, writes and copies are rejected while mapped. The caller must avoid concurrent host and device access to mapped memory, even when it is host-coherent. Explicitly unmap before destroying a buffer if the unmap result matters.

Destroy the buffer when it is no longer needed. The buffer retains its
allocation and the device that backs it. Serialize operations on the same
buffer. Sulfur coordinates access to shared Vulkan queues internally.

Run the memory example with:

```bash
bazel run //examples/memory:buffer
```

## Compute Execution

The public [compute API](../../include/sulfur/compute.h) accepts SPIR-V bytes in memory. A program description names a `GLCompute` entry point, declares its local workgroup dimensions, descriptor bindings, push constant size, shared memory use and required device features. Sulfur validates the SPIR-V header, instruction boundaries, entry point and declared static `LocalSize` before passing the module to Vulkan. Programs using specialization-constant `LocalSizeId` are not supported. Applications must declare metadata that matches their shader; Sulfur does not perform general SPIR-V reflection or compile shader source at runtime.

Call `sulfur_compute_prepare(program, &pipeline)` to create a reusable pipeline
handle. Sulfur selects a compatible device at submission, when the buffer
bindings and workgroup counts are known. It reuses resident buffers on the
selected device and transfers needed ranges when placement differs. Shader
writes to transferred buffers are available after wait or synchronous
execution. Sulfur checks enabled features, binding offsets and ranges,
workgroup limits and shared memory requirements before submitting work.

`sulfur_compute_submit_batch` and `sulfur_compute_execute_batch` record multiple dependent compute stages (potentially across different pipelines, bindings, push constants, and workgroup dimensions) into a single Vulkan command buffer and queue submission, emitting explicit compute memory barriers for declared RAW, WAR, and WAW dependencies and optional per-stage GPU timestamp measurements (`measure_stages`). `sulfur_compute_submit` and `sulfur_compute_execute` share this execution infrastructure for single-stage dispatches. `sulfur_compute_wait` waits on an operation's fence and reports host submission-to-wait time plus total and optional per-stage device timestamp time when supported. Its timing also reports validation, resource preparation, command recording, submission time, stage count, and barrier count. `sulfur_compute_execution_destroy` waits if needed and releases the handle; reusable resources remain with the pipeline or logical device until their owners are destroyed. A waited handle remains valid while a later dispatch reuses internal resources. The shader must handle invocations outside its application-level element count. A dependent batch runs on one compatible device. Use
`sulfur_scheduler_execute` for a workload that can be partitioned across devices.

`sulfur_compute_device_stats` reports cumulative descriptor, command buffer, fence, query pool, and submission creation or reuse counts for a logical device. These counters include all pipelines prepared on that device and reset when the logical device is closed.
`sulfur_compute_timing` separates resource acquisition, descriptor updates, command recording, queue submission, fence waiting, timestamp retrieval, and synchronous handle cleanup. The phase values are diagnostic subsets; `complete_host_seconds` is the whole synchronous call.

Pending execution keeps its bound buffers alive. A buffer destroy during a pending execution is deferred until completion; that pointer becomes invalid immediately for the caller. Pipeline and program destruction return `SULFUR_STATUS_RESOURCE_BUSY` while dependent objects exist. Buffer reads, writes, mapping and copies on a device with pending compute work return `SULFUR_STATUS_RESOURCE_BUSY`. A successful wait makes shader writes available to subsequent Sulfur memory reads and dependent compute submissions. Serialize use of the same pipeline and its bound buffers. Sulfur synchronizes shared queue submissions. Program preparation and destruction must also be serialized by the caller. The compute API returns status values for malformed programs, unsupported features, invalid bindings or dispatch sizes, allocation and pipeline failures, submission failures and device loss.

The [rotation example](../../examples/compute/rotation.c) uses row-major 3 × 3 matrices stored as nine tightly packed FP32 or FP64 scalars. It computes `R × M` for each independent matrix, keeping intermediate values within one shader invocation. It accepts `--matrices`, `--iterations`, `--precision fp32|fp64`, `--axis X|Y|Z`, `--angle` in radians, and `--repeat`. Defaults are 262144 matrices, 1024 rotations per matrix, FP32, Z axis, 0.01 radians and one measured repetition. The default path uses automatic placement. For diagnostic benchmarks, use `--device INDEX` to measure one discovered device or `--device all` to compare compatible devices and combined partitions. It reports upload, host execution, device timestamp where available, readback and end-to-end times separately; repeated runs report medians. A sampled native C reference verifies finite results with an absolute tolerance of `2e-4 + iterations × 5e-7` and relative tolerance `1e-4` for FP32, or `1e-10 + iterations × 1e-12` and `1e-9` for FP64.

Bazel compiles `examples/compute/rotation.comp` to FP32 and FP64 SPIR-V with the project-local SDK's `glslc`, validates each binary with `spirv-val`, and embeds generated C byte arrays in the executable. Changing the shader rebuilds those outputs. No shader file or compiler is needed at runtime. The SDK tools are exposed to Bazel through a local repository in `MODULE.bazel` because the SDK resides under the workspace's `external/` directory.

Build first, then run the resulting executable:

```bash
bazel build --config=release //examples/compute:rotation
./bazel-bin/examples/compute/rotation --matrices 262144 --iterations 1024 --precision fp32 --repeat 3
./bazel-bin/examples/compute/rotation --matrices 262144 --iterations 1024 --precision fp64 --repeat 3
```

Use `bazel run --config=release //examples/compute:rotation -- <options>` when you want Bazel to build and run it in one command. The release configuration is recommended for performance comparisons.

## Adaptive Scheduler

Context-enabled Math operations submit work estimates and implementation capabilities to the Scheduler. The Scheduler owns strategy exploration, native and Vulkan timing profiles, the shared native worker pool, and persistent Vulkan workers for partitioned and resident work. Small submissions can execute inline without discovering Vulkan devices. Integer array arithmetic and reductions currently supply native implementations. Compatible out-of-place floating-point arrays, ray–sphere queries and Mandelbrot batches can combine a native range with discrete GPU work when measured costs predict a benefit. Software Vulkan compute shares the host CPU budget with native parallel work.

The [native Scheduler API](../../include/sulfur/scheduler_native.h) submits independent ranges synchronously without linking Vulkan. The caller describes the element count and estimated arithmetic work, provides a range callback, and keeps its data valid until the call returns. Callbacks can run concurrently and receive disjoint half-open ranges. The return value is the participating worker count, which also gives the number of results to combine when callbacks produce per-worker partial results. Scene visible bounds, morphing and skinning use this service.

The Scheduler migration verified all eight workloads in a before-and-after release run using the small preset, one warmup and three measured repetitions on a Ryzen 9 3950X with Lavapipe. The table reports median wall times in milliseconds.

| Workload | Before | After |
| --- | ---: | ---: |
| Floating-point arrays | 0.270 | 0.259 |
| Integer arrays | 0.154 | 0.132 |
| Scalar math | 1.930 | 1.914 |
| Reductions | 0.199 | 0.166 |
| Ray–sphere queries | 2.467 | 0.579 |
| N-body gravity | 12.715 | 13.487 |
| Collision detection | 0.060 | 0.056 |
| Compaction | 0.512 | 0.503 |

The [scheduler API](../../include/sulfur/scheduler.h) executes independently partitionable, host-resident workloads across compatible Vulkan compute devices. Create one `sulfur_scheduler` and reuse it across executions. A workload supplies a compute program, a 64-bit logical element count, binding descriptions, and a partition callback. Each binding describes either a per-element host input/output range or a read-only shared input. The callback receives a contiguous logical offset and count and fills the program's push constants and three dispatch dimensions. The shader must limit accesses to that partition and produce the same result as processing the corresponding range in the full workload. Sequential dependencies between partitions are unsupported.

`sulfur_scheduler_execute` is synchronous and returns a result with per-device allocation, partition, transfer and timing diagnostics. The caller owns the host data and program and must keep them alive until execution finishes. Destroy the result with `sulfur_scheduler_result_destroy`, then destroy the scheduler before destroying a program it has used. A scheduler and its program must not be used concurrently by multiple host threads. On failure, output ranges from completed partitions remain written; other ranges are unspecified. Callbacks must be safe to invoke concurrently and must not have externally visible side effects because a failed partition may be incomplete. FP32 and FP64 results may differ slightly across devices and dispatch sizes.

The scheduler discovers devices once, retains logical devices and pipelines, and reuses bounded partition and staging buffers. One active and one alternate compatible buffer collection can be retained per device; staging remains available when the computational layout changes. Idle alternate collections are evicted on allocation pressure or when a third incompatible layout replaces them. The scheduler checks reported memory budgets before retaining an alternate collection. It respects workgroup, buffer binding and available memory limits; allocation failure reduces a device's partition capacity. For unfamiliar large workloads, devices complete useful exploratory partitions before receiving larger assignments. Subsequent assignments use separate estimates for upload, device computation, host submission overhead and readback. Compatible repeated workloads reuse their measured profiles, pipelines and buffers; `profile_key` should represent execution-relevant parameters such as iteration count and precision. Concurrent device workers are created when needed, remain idle on condition variables between calls, and are joined when the scheduler is destroyed. A single participating device executes on the calling thread. The current implementation supports 1D independent ranges and host-resident data; it does not manage arbitrary device-resident data or dependent workloads. Memory transfers remain synchronous per device, while separate devices can progress concurrently.

The [scheduler rotation example](../../examples/scheduler/rotation.c) uses the same generated shaders as the explicit-device compute example. It accepts `--matrices`, `--iterations`, `--precision fp32|fp64`, `--axis X|Y|Z`, `--angle`, and `--repeat`. It chooses devices and partitions automatically, verifies sampled results against a native C reference, and prints diagnostics for each run. `elapsed_seconds` includes the complete scheduler call; `execution_seconds` isolates worker execution, while `initialization_seconds` and per-device buffer setup expose preparation costs within the total. Repeated executions report the median and range of subsequent elapsed times separately from the first execution.

Build first, then run:

```bash
bazel build --config=release //examples/scheduler:rotation
./bazel-bin/examples/scheduler/rotation --matrices 262144 --iterations 1024 --precision fp32 --repeat 10
./bazel-bin/examples/scheduler/rotation --matrices 262144 --iterations 1024 --precision fp64 --repeat 10
```

## Mathematics Library

Headless applications can link `sulfur-math` for one-shot and streaming SHA-256 and Ed25519 signature verification. Initialize a `sulfur_sha256_stream`, feed chunks with `sulfur_sha256_update`, and call `sulfur_sha256_finish` for a digest of the current stream. Finishing leaves the stream available for further updates. `sulfur_ed25519_verify` accepts a 32-byte public key and a 64-byte signature. A completed verification returns success and writes the signature verdict to `valid`. The SDK ships the BSD-2-Clause license for Monocypher 4.0.3. Scheduled and Vulkan batch SHA-256 remain available through Math Compute. [Monocypher 4.0.3](https://github.com/LoupVaillant/Monocypher/releases/tag/4.0.3)

### Build boundaries

Use `<sulfur/math.h>` with either public Bazel target.

- `//:sulfur_math_native` provides context-free arithmetic, vectors, fixed matrices, dynamic matrix storage and native operations such as inversion, single power-of-two FFTs, windowed-sinc FIR kernel design, Legendre polynomials, real spherical harmonics and their rotation matrices, quaternions, transformations, coordinate systems and reference frames, curves, scalar intersections, and native mesh geometry. It links the same Math Core and Geometry archives used by the full target. The previous `//:sulfur_math_curves` label is a compatibility alias.
- `//:sulfur` provides the full Math API, including context-taking operations even when the caller opts into their native path by passing a null context. It owns bulk dispatch, the scheduler-enabled geometry operations, numerical solvers, reductions, and Math/Physics. Device, Compute, GPU memory and Scheduler are dependencies of the full target, through the existing execution runtime.

The common Math status enum and messages live in `<sulfur/status.h>`. The device header still exposes them. Include `<sulfur/device.h>` explicitly for Device APIs. Individual Math headers can also be included directly from C23 or C++.

Math Core depends on the common status declarations and the C runtime. Geometry consumes Core. Format, Scene and Animation use this native implementation. Full Math uses the same native objects and adds its execution layer. Keep one Bazel owner per native source. Optimized native and Vulkan execution variants must preserve the mathematical contract and be checked both numerically and with benchmarks.

The previous build compiled six source files twice with mutually exclusive branches. Inspecting the two archives found no shared exported definitions in that configuration. The duplicated compilation and conditional ownership were removed as follows.

| Source family | Native owner | Execution retained by the full target |
| --- | --- | --- |
| Arithmetic | Scalar FP32, FP64 and integer operations | Bulk arrays, worker partitions and shaders |
| Vector | Fixed vector operations, normalization and validation | Bulk vector operations and shaders |
| Matrix | Fixed matrices and context-free dynamic storage, transpose, trace, matrix-vector operations, determinant and inverse | Bulk matrix operations, direct and tiled GEMM, solvers and shaders |
| Quaternion | Quaternion algebra, normalization, rotation and interpolation | Bulk quaternion products and rotations |
| Transform | Scalar affine transforms, projections and conversion helpers | Bulk point, direction and matrix transforms |
| FFT | `sulfur_fft_1d_native_f32` and `sulfur_fft_1d_native_f64`, the CPU radix-2 kernel for one transform; `sulfur_mdct_native_f32` and `sulfur_imdct_native_f32`, the unnormalized MDCT pair through a quarter-length complex FFT; sine and Kaiser-Bessel-derived windows | Batches, worker partitions and shaders through `sulfur_fft_1d_f32` and `sulfur_fft_1d_f64` |
| Geometry | Curves, scalar ray tests, the shared native ray loops, mesh algorithms and primitives | Ray-query acceleration, shader dispatch and native fallback selection |

Fixed-size 3×3 and 4×4 inversion and dynamic inversion now share the same pivoting and elimination loop. Fixed-size calls retain their stack storage and the FP64 scratch threshold of 1e−12. Dynamic FP32 retains its 1e−7 pivot threshold. The fixed-size 2×2 closed-form path remains intact. Fixed and dynamic determinants share their elimination loop while retaining their prior pivot handling and result types. Dynamic determinant now rejects dimensions whose FP64 scratch size would overflow. Scalar and native batch ray-triangle tests reject a NaN hit distance, matching the shader distance predicate. Shader algorithms, SPIR-V validation, device selection, adaptive policies, worker pools and GPU resource reuse retain their existing execution code.

Coordinate conversion shares the native overlap and size validation helpers. The curve implementation uses Math Core's FP64 π constant. Both changes remove local copies of common definitions.

The Bazel architecture test checks dependency direction, unique source ownership, obsolete build switches, archive symbol definitions, a native executable without Vulkan linkage, and combined full-Math, Graphics, Format, Scene and Animation linkage. The same native contract test runs against both public targets.

```bash
bazel run //examples/math:primitives
bazel run //examples/math:transform
bazel test //tests/integration/math:math_architecture_test
```

The first example uses scalar, vector, matrix, quaternion, transform and geometry routines without device discovery. The second compares scalar, native bulk and adaptive bulk results and reports partitions, transfer time and device participation when the scheduler selects Vulkan.

### Build-boundary benchmark comparison

Before and after builds used optimized Clang 21 on a Ryzen 9 3950X with an RTX 3080 Ti and llvmpipe available. The existing benchmark runner verified 51 applicable workload and backend combinations across native single-threaded, native multithreaded, raw Vulkan, Sulfur Compute and Sulfur Math execution. Twelve combinations were skipped because the selected backend did not support the workload.

| Workload | Backend | Before median | After median |
| --- | --- | ---: | ---: |
| Scalar FP32 absolute value | Native single-threaded | 0.934 ms | 0.932 ms |
| Vector FP64 cross product | Native single-threaded | 0.858 ms | 0.859 ms |
| Fixed FP64 matrix multiplication | Native single-threaded | 1.979 ms | 1.931 ms |
| Fixed FP64 matrix inversion | Native single-threaded | 3.618 ms | 3.446 ms |
| FP64 quaternion rotation | Native single-threaded | 2.890 ms | 2.759 ms |
| Dense FP32 matrix multiplication | Sulfur Math, tiled resident GEMM | 0.528 ms | 0.529 ms |
| Ray–triangle intersection | Sulfur Math | 0.405 ms | 0.403 ms |
| Composite midpoint integration | Sulfur Math | 0.258 ms | 0.248 ms |
| N-body gravitational simulation | Sulfur Math | 0.586 ms | 0.549 ms |
| Sphere mesh generation | Native single-threaded | 25.703 µs | 25.708 µs |
| Surface normal generation | Native single-threaded | 9.875 ms | 9.834 ms |
| Conversion of 1,048,576 affine points | Native multithreaded | 1.837 ms | 1.833 ms |
| Conversion of 1,048,576 affine points | Sulfur Math, two devices | 5.328 ms | 5.298 ms |

The sphere, surface-normal and inverse timings are medians of alternating runs. An initial normals measurement varied by over 20%. The isolated rerun with device discovery disabled did not reproduce the difference, and the optimized normal generator had identical machine code before and after.

The two-device workload verified identical results, used two partitions and submissions, and uploaded 48 MiB in both builds. Its cold time was 386.09→385.37 ms, upload time 2.49→2.26 ms and readback time 2.20→2.19 ms. Peak device allocations were 116.37→114.64 MiB. The final warm sample recorded three allocations and one reuse, compared with zero allocations and two reuses before. The runner reports allocation counts and synchronization diagnostics with the phase timings. The mixed-workload run's process peak RSS was 396,196→394,068 KiB.

The [mathematics API](../../include/sulfur/math.h) provides hardware-independent mathematical operations across scalar, vector, matrix, quaternion, transform, reduction, physics, computational geometry, statistics, sorting and convolution disciplines:

- `include/sulfur/math/arithmetic.h` — FP32/FP64 and integer scalar utilities and bulk array operations
- `include/sulfur/math/vector.h` — 2D/3D/4D vector algebra and batch operations
- `include/sulfur/math/matrix.h` — fixed 2×2/3×3/4×4 and general row-major matrices, dense multiplication, transpose, inverse, determinant, and linear solvers
- `include/sulfur/math/quaternion.h` — unit quaternion conventions (`{x, y, z, w}`), rotations, SLERP/NLERP, and batch vector rotation
- `include/sulfur/math/transform.h` — right-handed 4×4 affine/projection transforms and batch point/direction transforms
- `include/sulfur/math/reduction.h` — compensated sum, product, min, max, mean, dot product, and composite midpoint numerical integration
- `include/sulfur/math/physics.h` — N-body leapfrog integration, circle stepping, electrostatics, heat diffusion and elastic vibration
- `include/sulfur/physics.h` — independent rigid-body worlds and spatial collision queries
- `include/sulfur/math/geometry.h` — Möller-Trumbore ray-triangle intersection, analytical ray-sphere intersection, and exact batched 3D nearest-neighbor search
- `include/sulfur/math/statistics.h` — deterministic 2D random walk ensembles with portable counter-based PRNG
- `include/sulfur/math/sort.h` — global sorting for `u32`, `u64`, `f32`, and `f64` with total IEEE-754 float ordering (`-Inf < negative < -0.0 < +0.0 < positive < +Inf`, `NaN` rejected without modifying input) and per-stage diagnostics via `sulfur_math_last_sort_diagnostics`
- `include/sulfur/math/convolution.h` — normalized Gaussian kernels and 2D separable Gaussian convolution with clamp-to-edge boundaries, halo-aware partitioning, multi-pass safety, and explicit input/output aliasing guarantees (distinct buffers supported directly with no extra single-pass temporary allocation; exact in-place `input == output` supported safely; partial overlap rejected with `SULFUR_STATUS_INVALID_ARGUMENT`)
- `include/sulfur/math/fractal.h` — FP32/FP64 Mandelbrot escape-time evaluation on a configurable numerical grid

Applications pass an optional `sulfur_math_context *` (which lazily initializes the adaptive scheduler only when beneficial) or `NULL` for direct native CPU execution. Small workloads execute natively without GPU setup overhead; larger workloads automatically route through the adaptive scheduler, operation-local device residency, batched dependent execution, and validated SPIR-V shaders:

- **Dependent Execution & Operation-Local Residency**: Multi-step N-body simulation (`gravity`), multi-pass and large-radius separable Gaussian convolution (`convolution`), global parallel GPU radix sort (`sorting`), and dense/tiled matrix multiplication (`matrix`) keep intermediate state resident on device across stages with explicit slot validity tracking (never inferring residency validity from host pointer equality) and record dependent stages into single-submission command batches with device-side memory barriers. Multi-device heterogeneous execution uses measured complete-operation costs and bounded host-staged cross-device region exchange when beneficial, falling back cleanly to bounded-memory partitioning or native execution when device limits are exceeded.
- **Specialized Hardware Acceleration**:
  - **Subgroups (Vulkan 1.1+)**: Reductions, dot products, numerical integration, and parallel GPU radix sort automatically select subgroup-accelerated SPIR-V variants (`subgroupAdd`/`Mul`/`Min`/`Max`, `subgroupExclusiveAdd`) handling arbitrary subgroup sizes and preserving compensated summation, with automatic Vulkan 1.0 shared-memory fallback.
  - **Cooperative Matrices (`VK_KHR_cooperative_matrix`)**: Sulfur discovers all supported `M×N×K` shapes, component types, and scopes. Full-precision `SULFUR_MATH_F32` / `SULFUR_MATH_F64` GEMM never silently substitutes reduced-precision FP16/BF16/INT8 matrix modes; when hardware lacks a compatible full-precision cooperative matrix mode, Sulfur retains full-precision compute GEMM and reports the exclusion reason in diagnostics.
  - **Hardware Ray Queries (`VK_KHR_ray_query`)**: FP32 batch ray-triangle intersection automatically selects between hardware BVH traversal (`VK_KHR_ray_query` + `VK_KHR_acceleration_structure`, preserving all-hits `hit_count` and closest `t, u, v, closest_triangle` in a single BLAS/TLAS build + trace submission) and compute traversal based on measured complete-operation cost. FP64 intersection remains on the double-precision compute shader with explicit diagnostic exclusion reporting.
  - **Extended Diagnostics**: `sulfur_math_diagnostics` reports queue submissions, dispatches, memory barriers, upload/readback/cross-device byte volumes, device residency, selected execution variant, and specialized-feature exclusion reasons.

Remaining limitations: operation-local residency is scoped to a single public math call (transparent cross-call persistence and arbitrary user-defined computational graphs are out of scope); global radix sort executes single-device; Vulkan runtime execution under ThreadSanitizer is unsupported by external GPU drivers (unit tests run cleanly under TSan).

## Rigid-body physics

Include `<sulfur/physics.h>` and link `//:sulfur_physics` or the
`sulfur-physics` SDK package. Create a context and one or more worlds.
Each world owns its bodies, joints, event dispatcher and Math execution
context. Serialize calls on each world. Different worlds can run
concurrently. The specification for a body and its geometry can be
discarded after adding it to a world. Body and joint IDs are valid only
in their owning world and become invalid on removal.

Choose 2D or 3D through `sulfur_physics_world_defaults`. In 2D use
positions and linear vectors in XY and angular vectors along Z. The
three signed axis indices describe the world directions for right,
up and front. Set gravity using those world coordinates. Use coherent
mass, length and time units for all inputs and name their physical scale
with `kilograms_per_unit`, `meters_per_unit` and `seconds_per_unit`.
For example, velocity is in length units per time unit and inertia is in
mass units times squared length units. Angular values use radians.
FP64 is the default. FP32 uses float broad-phase bounds and rounds the
stored motion state after each substep. Contact geometry and solver
intermediates use double precision in both modes.

The world takes elapsed time in its configured time units. A positive
`fixed_step` accumulates elapsed time and runs up to `max_steps` fixed
steps per call. Pass zero elapsed time to drain accumulated steps. A
zero `fixed_step` consumes the supplied duration as one step. Each step
runs `substeps` and `solver_iterations`. Forces and torques are held
across the fixed steps completed by the call and cleared when it commits
a step. Impulses apply immediately. A kinematic target travels to its
pose over the specified duration and stops on arrival. Setting its
velocity switches it to velocity-driven motion.

A body's pose is its center of mass. Each shape has a body-local pose.
Supply several shapes for a compound. Capsules extend along their local
Y axis. Infinite planes represent the half-space below the plane, with
the unit normal pointing out and the offset measured along that normal.
Triangle meshes are two-sided and supported for static and kinematic
3D bodies. Use convex hulls or compounds for moving concave objects.
A zero inertia component requests the estimated moment. A centered ball
uses its analytic inertia. Other automatic estimates use the extents
of the body's local bounds. Supply positive diagonal moments about
the body axes when a simulation requires precise mass properties.

Both bodies' layer masks must accept the other body's layers for a
pair to interact. Trigger pairs generate events without applying
impulses. Use `continuous` for fast objects. The world sweeps enabled
pairs over relative linear and angular motion with a finite iteration
budget. Increase substeps or the iteration budget for demanding motion.
Raycasts and shape sweeps return the closest hit, with `body == 0` for
a miss. Supply displacement over the whole cast. A hit fraction is
between zero and one. Query normals point out of the hit shape. An
initial overlap has fraction zero. Simulation contact normals point from
manifold body A to body B. Overlap queries can count first by passing a
null array and zero capacity.

Subscribe to the world's Sulfur Event context using the collision,
contact or trigger event type. Each type delivers begin, persist and end
for a body pair. Physical pairs publish both collision and contact
events, with manifold data in the payload. Contacts include touches
during a fixed step, so a fast crossing can begin in one step and end
in the next. Delivery is synchronous after commit. The world and event
payload can be inspected during callbacks. Apply world mutations after
delivery. A contact array returned by `sulfur_physics_world_get_contacts`
is borrowed until the next step or body removal.


### Scene and authored physics

Use the body setters to change mass and inertia, motion, material, filters,
triggers or shapes on an existing body. Shape replacement is validated before
publication and preserves the body handle and its joints. Applications with a
seconds-based clock can use `sulfur_physics_world_step_seconds`.

Link `//:sulfur_scene_physics` or `sulfur-scene-physics` when using a
Scene instance. Bind a body to an occurrence with a single transform
authority. For a scene-driven kinematic body, evaluate animation, then
call `sulfur_scene_physics_pull` before stepping. After stepping, call
`sulfur_scene_physics_push` and evaluate Scene before rendering.
Use `sulfur_scene_physics_bind_instance` to bind the application-defined root
placement. Pass `sulfur_scene_document_runtime_evaluate_instance` to
`sulfur_scene_physics_pull_evaluated` to evaluate a document before sampling its
kinematic placements. The last argument is the document runtime.
A physics-driven occurrence claims its evaluated world transform, so
authored local and animation updates resume control when the binding is
released. Scene retains its parent-child hierarchy and geometry
transform. The bridge converts length units and signed axes using Math.
Keep the Scene instances and the world alive until the bridge is
destroyed. To claim an occurrence directly, use
`sulfur_scene_instance_set_external_world` with a stable authority token.
Pass the same token and a null transform to release the claim. Shape derivation snapshots triangle geometry or a convex hull
from an occurrence. Explicit shapes can be attached to an occurrence
without a mesh.

`sulfur_scene_document_visit_physics` exposes authored physics through
the generic scene document loader. The X3D adapter translates top-level
rigid-body collections and fixed or dynamic bodies with Box and Sphere
collidables. It provides collection units and axes, body poses, velocities
and diagonal inertia. The visitor calls the collection callback before
its body callbacks. A body descriptor and its shapes are valid for the
duration of the callback. Unsupported authored fields, collidables and
joints are reported through the scene document diagnostic.
[Web3D rigid-body physics specification](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/rigidBodyPhysics.html)

For native Vulkan examples, run `bazel run //examples/graphics:showcase
-- --demo balls` or `bazel run //examples/graphics:showcase -- --demo
physics_3d`. Both accept `--frames N` and `--headless` through the
showcase. Run `bazel run //examples/physics:headless -- --steps 360` for
a headless drop test with contact events. The N-body, electrostatic,
elastic and diffusion APIs in `<sulfur/math/physics.h>` remain available
independently of rigid-body worlds.

## Scene particles

Link `//:sulfur_scene` or `sulfur-scene` and include `<sulfur/scene.h>`. Create an emitter with `sulfur_scene_particle_emitter_create` on an instance. Pass an occurrence ID for a mounted emitter or `UINT32_MAX` for world identity. Scene owns the emitter and copies its key array. Explicit emitter destruction and Scene instance destruction release this storage. Emitter mutation and sample enumeration follow Scene's owning-thread rules. Sample indices can change after a simulation step.

Use `sulfur_scene_particle_emitter_default` as the starting description. Rate is particles per second and lifetime is in seconds. The X dimension is the length of a line along X, the radius of a sphere or disc, or the base radius of a cone. A box takes full dimensions on all three axes. The disc lies in XZ. The cone extends from its apex at the origin toward its base at the supplied Y height. The line, box, sphere, cone and disc sample uniformly over their length, area or volume. Initial velocity is component-wise velocity plus a directional speed drawn within the angular spread. Variation fields sample uniformly on either side of their initial value. Gravity and acceleration are additive in emitter coordinates. Initial rotation and angular velocity use radians and radians per second. Lifetime keys have increasing times in `[0,1]` and interpolate linear RGBA and size multipliers. A zero capacity disables births. Bursts return the admitted count when capacity is limited, and continuous emission skips scheduled births while full.

Evaluate occurrence transforms before calling `sulfur_scene_instance_advance_particles` with a nonnegative elapsed simulation step. Continuous births are timed within the step using the evaluated occurrence transform for that step. World particles keep their birth frame. Local particles use their current mount frame. Visibility follows the mount while attached. On removal of the occurrence, emission stops and the last evaluated mount frame remains available while particles drain. Stop without clear lets particles age, pause freezes simulation for the emitter, and restart clears, resets its random stream and starts emission. Reconfiguration affects new birth properties and applies the current lifetime keys and presentation to all live particles. Stop and clear before reducing capacity below the current count.

For Vulkan presentation, use `//:sulfur_graphics_scene` or `sulfur-graphics` and include `<sulfur/graphics_scene.h>`. Set `presentation.mesh` to an existing Scene mesh with its materials and textures. The default billboard uses a unit quad. Custom billboard geometry uses XY with +Z forward. Axis billboards turn around the supplied local axis and mesh particles use the supplied spin axis. Atlas cells advance from left to right and then top to bottom. With a positive frame rate they loop, and with zero frame rate they play once in each particle's lifetime. Particle geometry is shared by Vulkan instances, opaque and masked particles can write depth, and blended sections share the Scene's back-to-front order. Lit mesh particles use the Scene light and material paths. Prepare and draw as usual for each target or camera while retaining the same simulation state.


## Computational Benchmark Suite

The standalone [benchmark utility](../../benchmarks/BUILD.bazel) (`//benchmarks:benchmark`) compares five execution backends across seven computational disciplines without becoming a dependency of `//:sulfur`:

- `native-single` — single-threaded native C23 baseline
- `native-multi` — multithreaded native C23 using a persistent POSIX thread pool scoped to `benchmarks/`
- `raw-vulkan` — standalone Vulkan 1.0 compute runner with no Sulfur dependencies
- `sulfur-compute` — direct Sulfur Device/Memory/Compute execution on the same selected GPU using the exact same SPIR-V binary as `raw-vulkan`
- `sulfur-math` — exclusively Sulfur's public `<sulfur/math.h>` API with automatic hardware and execution-path selection

Use `--list` to print the registered benchmarks and their size profiles. Each benchmark supports deterministic seeded input generation, `small|medium|large|extreme` size presets, warm-up and repeated measurement, detailed timing breakdowns, numerical verification, a consolidated summary, and optional structured JSON output (`--json`). The summary reports version 1 scores, calculated as `max(1, 1000 - mean milliseconds)` for verified runs, plus scores over the common verified workload set. The public Math function inventory is in [math_api_coverage.csv](../../benchmarks/math_api_coverage.csv).

Sulfur Compute host timing now includes its full synchronous execution call, matching the raw Vulkan runner's execution boundary. Scheduled Sulfur Math reports active, cached, staging, retained, and peak allocation bytes when available. A missing memory measurement is shown as unavailable. Phase timings may not add up to total latency because host preparation and postprocessing are separate costs and concurrent device phases overlap. Multi-stage operations report their complete public-call time.
The signed `phase-gap` field shows the median total minus the separately reported median upload, compute, and readback phases. A positive value includes host work and other unmeasured costs; a negative value can reflect overlap or differences between independently calculated medians. It is not an additional execution phase.

Build in release mode and run:

```bash
bazel build --config=release //benchmarks:benchmark
./bazel-bin/benchmarks/benchmark --list
./bazel-bin/benchmarks/benchmark --size medium --repeat 5
./bazel-bin/benchmarks/benchmark matrix convolution --size large --precision fp32 --json results.json
./bazel-bin/benchmarks/benchmark sorting --size medium --type u32 --dist uniform
./bazel-bin/benchmarks/benchmark sorting --size large --precision fp64 --sort-algo radix
./bazel-bin/benchmarks/benchmark sorting --size medium --precision fp64 --sort-algo bitonic
./bazel-bin/benchmarks/benchmark ray-sphere --rays 1000000 --spheres 16 --precision fp32
./bazel-bin/benchmarks/benchmark nearest --points 1024 --queries 1024 --precision fp64
./bazel-bin/benchmarks/benchmark reduction --elements 1000000 --reduce-op dot --precision fp32
./bazel-bin/benchmarks/benchmark mandelbrot --width 512 --height 512 --iterations 128 --precision fp64
./bazel-bin/benchmarks/benchmark solar --bodies 100 --steps 365 --precision fp64
./bazel-bin/benchmarks/benchmark array-float --elements 1000000 --precision fp64 --operation lerp --in-place 1
./bazel-bin/benchmarks/benchmark descriptive-float --elements 1000000 --operation product
```

`ray-sphere` reports the nearest nonnegative ray parameter, hit count, and lowest-index closest sphere; it treats a tangent and a ray starting inside a sphere as hits. `nearest` performs exhaustive exact search and returns Euclidean distance and the lowest-index point in a tie. `reduction` benchmarks sum, minimum, maximum, and dot product through `--reduce-op sum|min|max|dot`; its Math backend uses the existing public reduction operations. These workloads use the same embedded SPIR-V for raw Vulkan and explicit Sulfur Compute. Their GPU paths require inputs that fit the selected device's storage-buffer ranges; unsupported configurations are reported as skips.

`mandelbrot` computes escape iteration counts on a half-open complex-plane rectangle. `--min-x`, `--max-x`, `--min-y`, and `--max-y` set its bounds; `--iterations` sets the escape limit. The default rectangle is `[-2, 1) × [-1.5, 1.5)`. Raw Vulkan and Sulfur Compute use the same shader, and Sulfur Math distributes independent output rows automatically when acceleration is beneficial.

`solar` reuses the existing N-body engine for repeated orbital updates in astronomical units, years, and solar masses. It initializes a central star, eight planets at representative orbital radii and masses, and additional low-mass bodies. The benchmark reports trajectory agreement with its native reference plus relative energy and angular-momentum drift. Its GPU backends keep positions and velocities device-resident between dependent time steps.

For `sorting`, `gravity`, and `convolution`, `raw-vulkan` and `sulfur-compute` use single-submission batched command buffers with compute memory barriers between dependent stages so framework overhead is measured separately from batching and specialized hardware acceleration. Use `--sort-algo auto|radix|radix4|bitonic` to select between equivalent 8-bit parallel GPU radix (default for `auto`), 4-bit parallel GPU radix, and GPU bitonic sorting for `raw-vulkan` and `sulfur-compute`, while `sulfur-math` always exercises automatic public `<sulfur/math.h>` selection. Both console and JSON output report extended Sulfur Math diagnostics (submissions, dispatches, barriers, upload/readback/cross-device bytes, residency, selected variant, and exclusion reasons) alongside sorting stage diagnostics, distinguishing `unavailable`/`null` from `0.00ms`.

## Current Status

Bazel is the sole supported build system. Device discovery, logical devices, buffers, transfers, compute execution, the adaptive scheduler (with partial reduction collection and halo-enabled partitioning), the mathematics library, the standalone computational benchmark suite, unit tests, integration tests and all examples are registered as native Bazel targets. Bazel tests rerun instead of reusing cached results, so integration results reflect the current device environment.

Graphics provides Vulkan presentation, 2D primitives, blending, and TrueType text for native Linux Wayland windows. Input supports Wayland keyboard, pointer, and touch through Windowing and application-provided devices for headless use. UI provides buttons, checkboxes, sliders, and SVG skins. Verification availability depends on the local Vulkan implementation and validation layers.

## Embedded languages

`//:sulfur_embed` is the C23 embedding harness. Call `sulfur_embed_context_open` with `"javascript"`, `"python"`, `"webassembly"`, or `"java"` to initialize an independent context. Use this entry point when bindings must be installed before loading code. Use `sulfur_embed_load` to initialize a context and load a location, or `sulfur_embed_load_memory` to load bytes with an explicit language. Locations use the shared asset resolver. Sulfur recognizes JavaScript `.js` and `.mjs`, Python `.py`, WebAssembly `.wasm`, and Java `.class` and `.jar`. Memory loads accept JavaScript or Python source and WebAssembly or Java artifacts.

Available languages are determined by the build and installation. Link the relevant adapter targets in Bazel, link their packages in a static SDK build, or install the companions alongside the shared Embed SDK. The selected language's external runtime must be available where applicable. The descriptor API and application-owned registry remain available for custom adapters.

Each context has one owner thread at a time. With `SULFUR_EMBED_THREAD_HANDOFF`, the owner can release an idle context and another thread can acquire it, including a native Scheduler worker. Release runtime-owned values and detach Event handlers, timers, Runtime hooks, and pending tasks before handing off a context. The new owner can register them again. CPython contexts configured to allow Python threads refuse handoff. Supported adapters can process an interrupt request from another thread while the owner is executing. A failed destruction due to retained values has already detached its Event and Runtime registrations.

The independent `//:sulfur_embed_python` target embeds CPython 3.15.2 on Linux x86-64. Select the pinned free-threaded distribution with `--define sulfur_python=free_threaded`. Each context owns a subinterpreter with isolated interpreter state. Process-wide initialization is shared. If the adapter initialized CPython, the initializing thread can call `sulfur_embed_python_finalize` after destroying all contexts and stopping other Python clients. Native extension modules must support subinterpreters and the selected threading ABI. Python interruption and time limits are cooperative at trace events.

The independent `//:sulfur_embed_javascript` target embeds QuickJS. It supports ES modules, native module exports, typed arrays, promises and explicit pending-job processing. Register native modules before importing them. Ordinary module imports resolve loaded modules and registered native modules. The adapter supports memory limits and module policy callbacks. Runtime isolation is scoped to interpreter state. Run only trusted code and load only trusted bytecode from the matching engine version. QuickJS artifacts are native engine bytecode and Python artifacts are marshalled code objects.

Use `sulfur_embed_register_typed_binding` to share a native function across JavaScript, Python, Java, and WebAssembly. Declare the parameter and result kinds with `sulfur_embed_signature`. Typed bindings support signed and unsigned 64-bit integers, double-precision numbers, booleans, strings, bytes and guest callbacks. The callback receives borrowed arguments. Use `sulfur_embed_value_retain` to keep a value beyond the call, and release retained guest callbacks on the owning thread. The Java adapter maps guest callbacks to `Function<Object[], Object>` and uses `BigInteger` for values above `Long.MAX_VALUE`. Sandbox bindings transfer serializable values across the process boundary. Live callback handles stay in their owning context.

JavaScript and Python also support installing native constants and classes with binding descriptors. A borrowed buffer can be exported without copying when it has a retained storage owner and the adapter accepts its layout. The native caller provides CPU-accessible storage and synchronizes access. Python supports multidimensional and strided views. QuickJS zero-copy exports require writable, contiguous, aligned native-endian vectors. Other contiguous vectors are copied into script-owned typed arrays and converted to native byte order as needed. QuickJS-created typed arrays are copied back to C because JavaScript can detach their backing buffers.

Link `//:sulfur_embed_runtime` to run code through an existing Sulfur Event context, Event Loop, or Runtime. Drain QuickJS jobs explicitly or install a Runtime job hook at the phase the application chooses.

```bash
bazel run //examples/embed:languages
bazel run --config=release //benchmarks/embed:embedding
bazel test //tests/unit/embed:embed_test //tests/integration/embed:runtime_test //tests/integration/embed:adapters_test
bazel test --define sulfur_python=free_threaded //tests/integration/embed:adapters_test
```

### Execution policy and Linux workers

The host can pass a `sulfur_execution_policy` to Embed. Explicit trusted and restricted policies authorize bindings by name. A binding or module grant with `descendants = true` includes complete dot-delimited namespace segments. For module paths containing `/`, the separator is `/`. Exact-name and filesystem grants retain their existing matching rules. An in-process context snapshots the policy and rejects requested capabilities and limits it cannot enforce. QuickJS and WebAssembly support restricted in-process contexts. This mode blocks direct native-context access and loading source from filesystem paths. WebAssembly can load a validated binary module and checks each declared native import against the module policy. Other compiled runtime artifacts are blocked in restricted mode. Use a dedicated worker for untrusted scripts or when the required restrictions need operating-system enforcement.

Use `sulfur_execution_policy_default` for X3D, game mods, engine scripts or scientific workloads. X3D defaults to a persistent sandbox. Game mods default to a finite sandbox. Engine and scientific profiles default to trusted finite execution. All begin with an empty grant list. `sulfur_execution_policy_default_with_lifetime` selects lifetime independently of the profile's authorization mode. Engine and scientific hosts can explicitly select sandboxing and disable unrestricted module imports before launching a worker. The in-process adapter rejects persistent policies that require the worker's enforcement.

`//:sulfur_sandbox` runs a host-selected dedicated executable on unprivileged Linux x86-64. The worker starts with a cleared environment apart from `LANG=C` and an explicit Unix socket descriptor. It applies Linux Landlock, a libseccomp syscall filter, capability removal, `no_new_privs` and address-space limits before receiving request bytes. Sandbox startup requires Linux headers, libseccomp development files, pidfds and Landlock ABI 3 or newer. The Java worker also requires Landlock ABI 8 for thread synchronization. The worker refuses startup when a required restriction fails, and the host can inspect the failed stage and system error. [Linux Landlock documentation](https://docs.kernel.org/userspace-api/landlock.html)

The default kernel profile denies direct filesystem, network, device, process and thread creation, executable mappings and native library loads. Worker startup may load the host-selected runtime and built-in libraries before the isolation handshake. The JVM can read its pinned module image through one preopened descriptor with positional reads. The generic worker rejects policies granting direct filesystem, network, environment, native library, process or thread access. To expose such operations, implement explicitly authorized broker functions in the host.

| Limits | Finite worker | Persistent worker |
| --- | --- | --- |
| `limits.memory_bytes`, `limits.resources` | Address-space ceiling and live broker handle ceiling. Zero memory rejects launch. Zero handles prevents issuance. | The same ceilings apply throughout the session. Interpreter allocations remain charged while retained. |
| `limits.events`, `limits.output_bytes` | Lifetime broker calls and worker-to-parent payload bytes. Zero calls allows none. Zero output rejects launch. | Optional lifetime broker calls and bidirectional broker/reply payload bytes. Zero omits the corresponding lifetime cap. |
| `limits.cpu_time_ns`, `limits.wall_time_ns` | Lifetime process CPU and elapsed time, enforced by kernel timers and `RLIMIT_CPU`. Zero rejects launch. | Optional lifetime process CPU and elapsed time. Zero omits that lifetime cap. A configured lifetime CPU ceiling also sets a kernel `RLIMIT_CPU` backstop. |
| `session.broker_calls_per_request`, `session.output_bytes_per_request` | Applies only to persistent policies. | Defaults are 256 broker calls for X3D and 1,024 for the other profiles, with 256 KiB of output. Zero is invalid. |
| `session.broker_calls`, `session.output_bytes`, `session.cpu_ns` | Applies only to persistent policies. | Required `{burst, per_second}` rates. Defaults are 2,048 calls at 1,024/s, 4 MiB at 2 MiB/s, and 1.25 CPU-seconds at 0.25 CPU-seconds/s. Both members must be positive. Rates must be below 18,446,744,073 units/s. |
| `session.request_cpu_ns`, `session.request_wall_ns` | Applies only to persistent policies. | Defaults are 100 ms CPU for X3D and 250 ms for other profiles, with a 2 s wall deadline. Zero is invalid. |
| `session.startup_cpu_ns`, `session.startup_wall_ns`, `session.shutdown_wall_ns` | Startup and shutdown draw on the lifetime allowance. | Defaults are 1 s startup CPU, 2 s startup wall time, and 500 ms for graceful close. Zero is invalid. |
| `session.idle_wall_ns` | Applies only to persistent policies. | Zero, the default, omits an idle deadline. Idle CPU always draws on the sustained budget. |

Each channel accepts one outstanding request and retains at most one 64 KiB reply in user space. The socket has a bounded kernel queue. The protocol and typed value limits also apply to broker payloads and results. X3D separately caps its pending inputs at 256 entries and 256 KiB per script and retains Event cascade identity for asynchronous callbacks. Trusted host bindings should complete promptly and retain resources only under host limits.

A successful submit starts a persistent request budget. The host or watchdog can observe a valid final reply and end the request deadline while the reply waits for the application. Broker traffic cannot extend that deadline. Each broker attempt is charged before authorization. Broker requests, broker responses and final replies draw on the same byte allowance, including serialized console and event payloads. Successful traffic updates cumulative usage telemetry. Sustained buckets refill from the host monotonic clock up to a fixed burst. A quota violation stops the worker. A protected host watchdog samples kernel process CPU time across runtime threads and kills via pidfd even when the application has stopped polling. It checks wall deadlines against the same monotonic clock. CPU measurement can overshoot by the CPU consumed between samples. The process-wide persistent limits allow 64 live workers and share buckets of 16,384 calls at 8,192/s, 64 MiB at 16 MiB/s, and 2 CPU-seconds at one CPU-second/s.

Link `//:sulfur_embed_sandbox` to submit Embed requests and receive typed values and diagnostics asynchronously. Pass the absolute path to the dedicated worker executable to `sulfur_sandbox_create`. Submit after the worker enters the idle state. Use `sulfur_sandbox_attach` with the application Event Loop, or poll the worker's descriptor directly. Ready callbacks run on the Event Loop owner thread. `sulfur_sandbox_close` starts graceful close from idle or reply state. Continue polling to observe and reap the exit, then destroy the handle. Destroy also supports immediate cancellation and reaping. Destroy or detach workers before destroying the borrowed Event Loop. Output owned by Embed can outlive the worker. A raw sandbox reply is borrowed until the next operation that changes its storage.

`sulfur_embed_get_binding_capabilities` reports the types and optional argument support of the active adapter. A typed signature's `optional_count` applies to its trailing parameters. The callback receives the supplied argument count and may receive null for an explicitly omitted optional value. Use `sulfur_embed_sandbox_broker_add_typed` to give the broker the same signature as an isolated worker.

WebAssembly imports pass arrays, maps and contiguous typed buffers as a guest pointer and a byte count. Use `sulfur_embed_value_encode` and `sulfur_embed_value_decode` for the portable representation. A structured import result takes a guest output pointer and capacity after the input operands and returns the byte count. Each optional operand is preceded by an i32 presence flag. Guest memory ranges are checked and decoded values own a copy. Typed buffers include element type, byte order and shape. Decoded buffers are read-only.

WebAssembly artifacts can expose structured functions and callbacks to the ordinary Embed call operation. For an Embed call to `render`, the artifact exports `__sulfur_embed_v1_render` with signature `(i32 offset, i32 size) -> i64`. The adapter writes the encoded argument array to guest scratch memory. An immutable `i32` global export named `__sulfur_embed_scratch_v1` points to a descriptor containing two little-endian `u32` fields for the scratch offset and capacity. The export returns one encoded Embed value with its offset in the low 32 bits of the result and byte count in the high 32 bits. The adapter checks the signature and both memory ranges before use. The artifact provides the scratch space in its own linear memory, and the single guest call uses the existing instruction limit. Structured exports take precedence over numeric exports with the same Embed name.

The artifact uses the portable Embed encoding for data values. Within the WebAssembly adapter, the callable tag `12` is followed by a little-endian `u32` byte count and the UTF-8 logical export name. Callables can name structured or numeric exports. They belong to the current Embed context and can be retained and invoked with `SULFUR_EMBED_CALL`.

Java uses `Object[]` for arrays, `Map<String, Object>` for maps, and
`SulfurJavaBridge.TypedBuffer` for buffers. The last type exposes the
element type, shape and a read-only, byte-order-aware `ByteBuffer`.

The sandbox transport accepts source and artifact requests up to 16 MiB, including encoding overhead. The worker memory policy and adapter limits still apply. Replies and broker calls use the 65,536-byte packet limit. A callable returned by a worker can be invoked or passed as an argument through a subsequent Embed request to the same worker. The worker retains at most `limits.resources` live callbacks. A zero resource limit disables worker callbacks. Releasing the last host reference queues the worker reference for release with the next Embed request. Destroying the worker ends the lifetime of its callables, and host values for those callables can still be released safely. Broker bindings continue to use portable data and broker resource tokens. For QuickJS bytecode and CPython code artifacts, compute the policy name with `sulfur_embed_sandbox_artifact_policy_name` and add an exact module grant for the approved bytes. Submit the artifact with `SULFUR_EMBED_LOAD_ARTIFACT` to the matching worker.

| API inventory | Visibility and owner | SDK library |
| --- | --- | --- |
| `execution_policy.h` adds the lifetime selector, session limits and rate types, profile metadata, and the explicit-lifetime profile initializer. | Public, Execution Policy | `libsulfur-core` |
| `sandbox.h` adds graceful close, scoped diagnostics, diagnostic formatting, and cumulative request, broker and process CPU telemetry. `SULFUR_SANDBOX_EVENT_LIMIT` retains value 10 and has the broker-specific alias `SULFUR_SANDBOX_BROKER_LIMIT`. | Public, Sandbox | `libsulfur-embed` |
| Persistent launch marker, limit failure payload, token buckets and Linux watchdog | Internal protocol and private Sandbox implementation | `libsulfur-embed` and matched worker executables |
| Packet serialization size reporting | Internal, Embed | `libsulfur-embed` |

The execution policy, diagnostic and usage structs grew. The SDK SONAME major advances to 2 so applications built against the previous ABI continue to require their original libraries. Recompile SDK consumers for this release and deploy the matching worker executables for persistent mode. Finite workers retain the legacy launch arguments and wire layout. Public Event APIs and X3D script configuration keep their layouts.

The broker checks each registered binding against the policy and validates its declared argument and result kinds. Register one broker per worker. Broker functions run on the host owner thread with borrowed arguments and should complete promptly. To expose a resource, issue a broker token under the permitted Resource or Scene identity. The host binding resolves the token against the broker and must revoke that identity when the resource is destroyed. Process-local object addresses and driver handles stay in the host.

The QuickJS, CPython, WAMR and Java executables are available as `//:sulfur_embed_javascript_worker`, `//:sulfur_embed_python_worker`, `//:sulfur_embed_webassembly_worker` and `//:sulfur_embed_java_worker`. QuickJS has bounded stack and heap, and imports only modules explicitly loaded by the host. CPython uses the regular or free-threaded pinned distribution, initializes with site configuration disabled and can access built-in Python modules loaded during initialization. Its Linux isolation governs operating-system access. Both workers accept source through Embed evaluation requests.

The WebAssembly adapter uses the WAMR 2.4.6 classic interpreter and per-call instruction metering. Independent contexts share runtime initialization and enforce their own memory limits and imports. A typed import uses `i32` for booleans, `i64` for integers and `f64` for floating-point values. Strings, bytes and callback export names use a linear-memory `(offset, length)` pair. String, byte and callback results use a caller-supplied `(offset, capacity)` pair and return the bytes written as `i32`. Start sections, automatic constructor exports, WASI, built-in host libraries, JIT and AOT are disabled. The Java adapter uses Eclipse Temurin OpenJDK 25.0.5.1 in interpreted mode. Independent contexts share one JVM and use separate class loaders and bindings. JVM process state and memory are shared. A dedicated worker applies operating-system restrictions to the Java or Python process, including its access to files and the network. [WAMR release](https://github.com/wasm-micro-runtime/wasm-micro-runtime/releases/tag/WAMR-2.4.6) [Eclipse Temurin release](https://github.com/adoptium/temurin25-binaries/releases/tag/jdk-25.0.5.1%2B2)

The integration tests exercise direct kernel denials, worker crashes, malformed messages, CPU and wall-time termination, cancellation, output and request quotas, and broker handle revocation. These tests cover specific enforced operations on Linux. The security boundary also depends on the trusted worker and broker code, the pinned runtimes and the operating system.

```bash
bazel test //tests/integration/embed:sandbox_test
bazel test --define sulfur_python=free_threaded //tests/integration/embed:sandbox_test
```

## Resource loading

Pass a path, `file://` URL, HTTP(S) URL, `data:` URI, or application URI
to the loader for the resource you need. Use
`sulfur_scene_load` for scenes, `sulfur_visual_load` for raster or vector artwork,
`sulfur_font_load` for fonts, `sulfur_audio_load` for encoded audio,
`sulfur_video_load` for video, and `sulfur_embed_load` for scripts with a
recognized suffix. The specialized WebM reader retains seekable reads for plain local paths. The memory entry points accept
bytes directly. Scene memory loads can use a URL or provider URI as their
source when relative dependencies need a base. The generic scene, image
and audio loaders identify the encoding from the content.

AV1 loading, playback, and WebM recording select Vulkan Video automatically when the installed adapter, device, and codec configuration support the operation. Encode and decode are negotiated independently. The optional `sulfur-video-vulkan` SDK library supplies acceleration and libaom handles configurations outside the hardware path. Current native paths support 8-bit and 10-bit 4:2:0. Lossless encoding and streams with AV1 film grain use libaom. Vulkan encoding supports constant quality and uses CBR or VBR when the device supports the requested mode. The decoder selects its session after reading the stream's sequence header.

Use `sulfur_video_playback_backend` after reading a frame and `sulfur_video_recording_backend` to inspect the active codec. On a shared Vulkan device, Graphics converts hardware-decoded frames from a GPU buffer. Accessing the frame's CPU planes triggers readback. Recording CPU-backed input uploads the frame to the encoder.

Register a custom URI scheme once with `sulfur_asset_provider_register`
from `<sulfur/format/asset.h>`. For example, register `catalog` and pass
`catalog://project/models/room.gltf` to the scene loader. The callback
receives the containing source, canonical resource URI and byte limit.
It supplies immutable bytes and may provide an effective URI in the same
scheme. Sulfur resolves nested references against that effective URI and
reuses successful provider and HTTP reads within a composed load. Independent
loads retrieve fresh bytes by default. Local filesystem dependencies stay
within the loader's allowed root.

For reuse across loads, create a `sulfur_asset_cache` and call
`sulfur_asset_cache_run` with the same cache around the ordinary load
operations. A zero budget selects 64 MiB. Local file reads use the identity
and version of the authorized open file. Remote reads use the canonical URI
and HTTP policy or provider registration. HTTP responses that require
revalidation or prohibit storage are fetched again. Providers can vary
results by containing source. The cache owns its copy of provider data.

Eligible decoded images, parsed X3D documents, and prepared X3D, glTF, GLB,
OBJ, and FBX scenes share the Asset budget. Prepared scenes retain their
source dependencies and share immutable geometry and material descriptions.
Scene instances own their evaluated state and runtime overrides. Load
configurations with custom parser options or resolvers retain their normal
loading behavior.

Calls to `sulfur_asset_cache_run` can use the same cache on multiple threads.
Deferred jobs from a scene document loaded with the cache inherit it.
Keep the application-owned cache handle alive through calls using that
handle and release it with `sulfur_asset_cache_destroy`. Use
`sulfur_asset_cache_invalidate` with the source and reference used for
retrieval, or `sulfur_asset_cache_clear` to refresh the entire cache.
Outstanding byte, image, and document handles remain valid.

The generic `sulfur_cache` also retains compatible resident resources. Scheduler
selects the Graphics device and its residency budget. Scene renderers on the
same Graphics context can reuse immutable mesh buffers and material image
uploads. Environment maps reuse preprocessing for equivalent source and
quality settings. Graphics and Compute can reuse shader modules and Vulkan
pipeline compilation data on the same logical device. Resource handles
retain their entries while in use. Device-specific entries are released
before the device closes.

Provider callbacks may run concurrently. Keep their state and returned
bytes valid until Sulfur calls the resource's release callback, or until
the provider is successfully unregistered for static borrowed bytes.
Unregistering a provider with outstanding reads or retained provider-owned resources
returns `SULFUR_STATUS_RESOURCE_BUSY`. For direct byte access,
`sulfur_asset_load` returns a resource released by
`sulfur_asset_resource_release`. `sulfur_asset_resolve` also accepts a
containing source and optional HTTP policy and cancellation settings.

## Formats and SVG

`//:sulfur_format_svg` uses pinned Expat 2.10.0 for namespace-aware XML parsing. It retains a Sulfur-owned element tree, text, attributes, dimensions, ViewBox, and an ID index. Loading from strings, explicit-length memory, and files does not initialize or link Vulkan. The parser rejects document types and external entities and enforces source, retained-storage, depth, element, attribute, and ID limits. `sulfur_svg_get_info` and `sulfur_svg_has_element` are available without Graphics.

`//:sulfur_graphics_svg` draws SVG into an active Graphics target and creates offscreen SVG textures. Vulkan supplies both window and offscreen rendering. The renderer supports basic shapes and path commands, adaptive curves and arcs, fill rules, stroke dashes and joins, nested transforms and viewports, local references, and named elements. Formats resolves styles from presentation attributes, inline and document CSS, and replacement stylesheets. The supported CSS subset includes type, class, ID, attribute, child and descendant selectors, specificity, inheritance, and custom properties. `sulfur_svg_revision` changes after stylesheet replacement. Graphical properties such as `paint-order`, `mix-blend-mode` and CSS transform origins report an unsupported status and a diagnostic when encountered.

The Vulkan renderer supports linear and radial gradients, gradient stops and spread modes, path clip unions, alpha and luminance masks, repeated patterns, and group opacity. Its filter subset includes Gaussian blur, offset, flood, color matrix, component transfer, blend, composite, merge, drop shadow, morphology, convolution, displacement, and lighting. Filter graphs can use `SourceGraphic`, `SourceAlpha`, and named results. Unsupported primitives include turbulence, filter images, tiling and background-image inputs. Some parameters are outside the supported subset, including `kernelUnitLength` and blur radii above 128 framebuffer pixels. Filter intermediates use offscreen targets and still incur separate submissions and fence waits.

SVG text uses the default Sulfur TrueType font or the caller's borrowed explicit font with `sulfur_graphics_draw_svg_with_font`. It handles UTF-8 through the shared Graphics glyph support, mixed text and spans, chunk anchoring, single-value position attributes, font sizes, fill and stroke. CSS font-family selection, text on a path, glyph position lists, complex shaping, and automatic text wrapping are outside the supported subset. See the Graphics text section for supported font formats and codepoints.

The standalone Formats image decoder supports binary PGM (`P5`) and PPM (`P6`) with maximum sample value 255, uncompressed 24-bit BGR and 32-bit BGRA BMP, static PNG, and baseline or progressive JPEG. SVG images accept base64 or percent-encoded data URIs and external raster or
SVG locations. Loading an SVG by location provides the base for its relative
images. Rendering supports at most eight nested SVG image documents.

### glTF 2.0 and GLB inspection

Link `//:sulfur_format_gltf` and include `<sulfur/format/gltf.h>`. Use
`sulfur_gltf_document_load_memory` with an explicit byte count or
`sulfur_gltf_document_load_file`. The loaders recognize glTF JSON and GLB 2.0.
Inspect asset metadata, object tables, primitives, extension declarations, and
extras. The document also exposes its sized JSON chunk for fields beyond the
typed inspection surface.

Buffers can come from a GLB binary chunk, a binary data URI, a file below the
approved asset root, an HTTP(S) URL, or a registered provider. A plain file
load defaults to the source directory. Memory input can name a remote or
provider source for relative references. A per-load resolver can override
the default resolution policy.

Use `sulfur_gltf_accessor_read_f32` for normalized floating-point values,
`sulfur_gltf_accessor_read_u32` for exact unsigned values, and
`sulfur_gltf_accessor_read_raw` for unnormalized components. Each accepts an
element range and output capacity in scalar components. Matrices return
column-major components without storage padding. The loader handles byte
strides, zero-initialized bases and sparse replacements.

The document owns the parsed data and its copy of memory input. Buffer views,
JSON and metadata pointers are borrowed until document destruction. A resolver
can transfer ownership with a release callback or lend immutable data and
location strings for the document's lifetime. The loader enforces byte and
request limits and checks cancellation and a monotonic deadline. Host
callbacks that block must arrange their own cooperative interruption.

Load failures include a format diagnostic with a relevant object index and
embedded resource diagnostic. `sulfur_gltf_document_validate` reports
unsupported required extensions on documents that can be inspected safely.
Optional extensions remain visible. The common model loader publishes the
selected glTF or GLB scene with shared meshes, materials and texture resources.
Render it with the same Scene renderer used by native assets and other model
formats. PNG and JPEG textures, metallic-roughness PBR, unlit materials, explicit
alpha coverage, and per-binding UV sets and transforms are supported.

glTF and GLB publish perspective and orthographic cameras as Scene occurrences.
Use `sulfur_graphics_scene_camera_prepare` with the chosen occurrence. Perspective
cameras support an authored aspect ratio and an infinite far plane. The Scene
renderer also uses authored directional, point and spot lights from
`KHR_lights_punctual`, with linear color, lux or candela, and the authored
range and cone angles. Exposure and tone mapping remain application-controlled.

glTF and GLB publish selected-scene animation clips through
`sulfur_model_get_scene(model)->clips`. Advance playback with
`sulfur_animation_playback_advance` and apply or blend clips with
`sulfur_animation_apply`. Tracks drive translation, rotation, scale, and
morph weights with step, linear, or cubic spline interpolation. Each Scene
instance owns its pose and weights. Mesh and skin data are shared across
equivalent bindings, including when node weights override mesh defaults.
The Scene renderer combines position, normal, and tangent morphs with
skinning through the shared CPU and Vulkan deformation paths.

X3D Inline accepts X3D XML, glTF and GLB in authored URL order. The selected
source and its dependent buffers and images use the same relative resource
provider. The X3D gallery's **X3D, glTF and GLB Inline** entry renders a mixed
scene from embedded resources.

Applications can prepare model data on a worker and publish it on the
Scene instance's owning thread with `sulfur_scene_instance_replace_subscene`.
The replacement takes the optional owner callback on success. With a null
callback and owner, Scene retains native assets and borrows flat assets.
`sulfur_scene_get_subscene` returns the borrowed child asset and its
definition and resource offsets. Applications can sample the child's clips
with the corresponding Animation definition or occurrence mapping.

A failed replacement leaves the published asset unchanged and does not call
the owner callback. Other instances of the same asset keep their hierarchy.
Scene releases a subscene's owner and remapped skins once no published
asset references its definitions or resources. Images are reference
counted: `sulfur_image_retain` adds an owner, and Graphics meshes retain the
images they upload from, so `sulfur_image_destroy` frees the pixels after
the last owner.

| Phase 6 API inventory | Visibility and owner | SDK library |
| --- | --- | --- |
| `sulfur_scene_subscene_mapping`, `sulfur_scene_instance_replace_subscene`, `sulfur_scene_get_subscene` | Public, Scene | `libsulfur-scene` |
| `sulfur_scene_add_subscene` for static X3D composition | Internal, Scene, exported for the X3D adapter | `libsulfur-scene` |
| `sulfur_image_retain` | Public, Image | `libsulfur-image` |
| `sulfur_model_config.resolve_relative`, `sulfur_gltf_scene_sources.accounted_bytes` | Public, Format Model and glTF | `libsulfur-format-model` |
| `sulfur_x3d_inline_info.loading` | Public, X3D runtime | `libsulfur-format-x3d` |
| Embedded `data:` resolution in `asset_resolve` | Internal, Asset | `libsulfur-network` |

`sulfur_model_config`, `sulfur_gltf_scene_sources` and
`sulfur_x3d_inline_info` grew, so recompile SDK consumers against these
headers. The distribution consumer publishes a subscene and retains an
image through the modular, monolithic, shared and static SDKs.

See the [glTF Phase 3 material and texture guide](gltf-phase3-api.md) for
limits, lifetime rules, extension support, and native usage. The
[Phase 1 API inventory](gltf-phase1-api.md) records the original document
and accessor contracts.

glTF and GLB material variants use the same Scene instance API as native
assets. See [runtime material variants](gltf-phase3-api.md#runtime-material-variants)
for selection, reset, and override precedence.

### glTF geometry extensions and GPU instancing

glTF and GLB accept `KHR_mesh_quantization`, `EXT_meshopt_compression`,
`KHR_draco_mesh_compression`, and `EXT_mesh_gpu_instancing`. Meshopt
decodes buffer views for the common accessor reader, while Draco decodes
primitive attributes and connectivity. Both codecs use pinned upstream
decoders included in the Format library.

Call `sulfur_graphics_draw_mesh_instances` with an uploaded mesh and an
array of model transforms to submit a Vulkan instanced draw per material
section and winding run. The supplied array contains complete model
transforms. The function supports opaque and masked sections. Scene can
batch compatible adjacent occurrences and draws blended sections in
depth order. Compare `sulfur_graphics_scene_renderer_get_mesh_draw_calls`
with `draw_sections` to measure batching after drawing.

### Loading and drawing PNGs

Use `sulfur_image_load_file`, `sulfur_image_decode_memory_with_limits`, or `sulfur_image_decode_data_uri_with_limits` to load an owned image by content. These APIs require only Formats. The `sulfur_image_limits` fields cap source bytes, dimensions, pixel count, decoded bytes, and temporary heap bytes. Zero selects the default for a field. The defaults are 64 MiB of source data, 16,384 pixels per dimension, 64 Mi pixels, 256 MiB of decoded pixels, and 640 MiB of temporary storage. Temporary storage includes the file or URI payload when the decoder owns it.

PNG supports all five standard color types at their legal bit depths, Adam7, the five scanline filters, and all three DEFLATE block types. Decoded pixels are straight-alpha sRGB RGBA8. Sixteen-bit samples are rounded to the nearest 8-bit value after transparency keys are matched at source precision. Untagged images use sRGB. The decoder honors sRGB, converts `gAMA` and `cHRM` to sRGB, and recognizes explicit full-range sRGB `cICP`. Other `cICP` encodings and embedded ICC profiles without a supported higher-priority encoding return `SULFUR_STATUS_UNSUPPORTED`. Animated PNG supplies its static default image. [W3C PNG specification](https://www.w3.org/TR/png-3/)

Create or update a texture with `sulfur_graphics_texture_create_from_image` or `sulfur_graphics_texture_update_from_image`, then destroy the decoded image when its pixels are no longer needed. Updates accept a destination region matching the decoded image dimensions and invalidate retained panes that use the texture. Use the same texture with ordinary or spatial geometry, surface materials, and UI controls. `sulfur_graphics_sprite_geometry_create_from_image` builds reusable silhouette geometry with the existing sprite settings. `sulfur_window_set_title_icon` uploads an image for Sulfur-drawn title bars and `NULL` clears it.

Inspect an image with `bazel run //examples/format:png -- image.png`. Open the consolidated image gallery with `bazel run --config=release //examples/graphics:images` and optionally pass an image path (`.png`, `.jpg`, `.svg`, `.webp`). Use `--list` to inspect available demonstrations, `--edges` to show sprite triangles, and `--headless --frames 3` to render offscreen.

The shared image API decodes lossy, lossless, and animated WebP into straight-alpha sRGB RGBA8. MIT-licensed Little CMS converts embedded RGB ICC profiles to sRGB and preserves alpha. Animated frames use libwebp canvas composition with transparent disposal. The decoded-byte limit covers all retained frame pixels. A zero frame delay is displayed for 10 ms, and encoded cycle durations above libwebp's signed millisecond range return `SULFUR_STATUS_INVALID_RANGE`. The existing source, dimension, pixel, and temporary-memory limits also apply.

`sulfur_image_get_pixels` returns the first canvas. Use `sulfur_image_get_animation_info` for the frame count, cycle duration, and loop count, where zero loops means continuous playback. `sulfur_image_get_animation_frame` borrows a canvas and its timing for the lifetime of the image. `sulfur_image_animation_frame_at` maps elapsed milliseconds to a frame, repeating or holding the final frame according to the loop count. Create a texture with `sulfur_graphics_texture_create_from_image` and upload each new frame with `sulfur_graphics_texture_update_image_frame` before recording draws that use it. The image gallery uses `sulfur_animation_playback_advance` to play external animated WebP files.

In glTF and GLB, `EXT_texture_webp` selects the WebP source and can use an authored PNG or JPEG fallback for an optional WebP source that fails to load. The extension path uses static, unmodified texture samples.

Run the WebP transparency and sprite example with `bazel run //examples/graphics:images -- --demo webp`.

### Loading KTX2 textures

The shared image loaders accept KTX2 textures with R8, RG8, RGB8, BGR8, RGBA8, BGRA8, BC1–BC7, ETC2, EAC, or ASTC LDR payloads, straight alpha, and Zstandard or ZLIB supercompression. Supported texture shapes include 1D and 2D textures, 1D and 2D arrays, cubemaps and cube arrays, and 3D volumes. Block-compressed textures start at 2D. Vulkan textures require device support for their format and image type. KTX2 3D arrays can be inspected through Formats.

`sulfur_image_get_layout` reports the dimension, base depth, layer and face counts, and any orientation and swizzle remaining on the stored bytes. `sulfur_image_get_mip_level` returns one tightly packed mip in layer, face, and depth order, with `stride` giving the bytes per row of texels or blocks and `byte_count` giving the entire level size. Compute the depth of mip `n` as the larger of 1 and `depth >> n`. Formats normalizes byte-per-channel data on decode. Graphics applies compressed swizzles through Vulkan views and uses a GPU pass to normalize non-default compressed orientations. Flipped compressed textures use an uncompressed Vulkan image after that pass.

`sulfur_graphics_texture_create_from_image` uploads the authored levels. `sulfur_graphics_texture_get_native` returns the borrowed Vulkan view type and descriptor for custom rendering. To use a cubemap for skybox, diffuse, and specular lighting, set the environment source type to `SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP` and supply either the decoded image or an uploaded cube texture. Cubemap faces follow KTX2's +X, −X, +Y, −Y, +Z, −Z order.

glTF and GLB use the native Basis Universal decoder through `KHR_texture_basisu`. The shared image loader decodes BasisLZ ETC1S and UASTC LDR to RGBA8, including multidimensional textures, orientation and swizzle metadata, and Zstandard-supercompressed UASTC. For default orientation and swizzle it can also prepare compressed mip blocks for 2D textures, arrays, and cubemaps. UASTC transcodes to ASTC 4×4, BC7, and ETC2. ETC1S supplies ETC2 and can also supply BC7.

Vulkan prefers ASTC for UASTC and ETC2 for ETC1S. It checks image shape, mip levels, and sampling support on the selected device before using a compressed representation. Color and numeric maps must support their respective sRGB and linear views. The shared image budget controls which variants are kept. RGBA8 supplies a fallback and allows mip generation for a 2D image that supplies only its base level. An optional glTF Basis source that fails to load can use an authored PNG or JPEG fallback.

Use `sulfur_image_mip_level_count` to inspect the mip count and `sulfur_image_get_mip_level` to borrow one level and its layout. Existing pixel accessors report the base level of uncompressed images. Compressed levels expose encoded blocks through the mip accessor, with the stride measured in bytes per block row. `sulfur_graphics_texture_create_from_image` uploads authored levels through the ordinary texture path. For textures with multiple authored levels, `sulfur_graphics_texture_update_from_image` takes a complete chain with the same format, extent, and mip count.

Native applications can pass BC, ETC2/EAC, or ASTC LDR blocks to `sulfur_image_create`. Supply dimensions in texels and the stride in bytes per block row. A single-level compressed Vulkan texture supports subregion updates starting at a block boundary. The width and height must cover whole blocks, with partial blocks allowed at the right and bottom edges.

Parse and render entry points apply the limits in `sulfur_svg_config`. Dimensions, pixel counts and output bytes are all checked before embedded raster allocation. Intermediate Vulkan images and buffers are charged against a per-draw budget of four times `max_output_bytes`, including resources awaiting deferred destruction. The caller owns returned documents, images and textures. An offscreen texture obtained with `sulfur_graphics_target_get_texture` is borrowed. `sulfur_graphics_target_take_texture` transfers ownership to the caller.

Decoded images and Vulkan-read-back CPU images expose straight-alpha, sRGB RGBA8. Graphics keeps offscreen and SVG textures premultiplied in linear light and converts as needed when copying to ordinary uploaded textures or updating from straight-alpha CPU pixels. Drawing SVG and creating SVG textures keep pixels on the GPU. Formats provides geometric bounds and mathematical point hits for supported geometry. Graphics provides pixel alpha hits and rendered ink bounds through a transparent Vulkan raster, with readback available for caching. Ink bounds use raster coordinates and reflect clipping and supported effects. An isolated selection requires geometric bounds, so text-only selections should use layer mode for rendered ink bounds.

```bash
bazel run //examples/format:svg
bazel run //examples/format:svg_elements
bazel run //examples/graphics:images -- --demo svg
bazel run //examples/graphics:images -- --demo svg --frames 3
bazel run //examples/graphics:images -- --demo svg --headless
bazel test //tests/unit/format:svg_test //tests/integration/format:svg_graphics_test //tests/integration/graphics:images_test
bazel run //benchmarks:svg_benchmark
```

The consolidated `//examples/graphics:images` example opens a Wayland window by default, provides Previous/Next UI controls to cycle PNG, JPEG, and SVG demonstrations, and refreshes its cached SVG artwork when the display or zoom scale changes. Its explicit `--headless` mode exercises PNG, JPEG, and SVG textures, stylesheet replacement, and sprite geometry on an offscreen target. The SVG benchmark reports file input, XML parsing, CSS interpretation, path preparation, draw recording, submit and wait, texture creation, readback, full rasterization, and cached UI rendering. Draw recording can include synchronous intermediate filter passes. `--trace` runs a short 128-pixel artwork case for Vulkan API tracing.

## Loading and drawing JPEGs

The shared Formats image loader detects JPEG by its signature in files, explicit-length buffers and data URIs. It supports 8-bit Huffman-coded baseline sequential (SOF0) and progressive (SOF2) DCT, including multiple scans, interleaved and noninterleaved scans, and restart intervals. The frame header must declare the height. The Formats example reports source and decoded dimensions, process, precision, scans, color representation, sampling factors, density, orientation, pixel memory and file load plus decode time. It runs without Vulkan. [ITU-T T.81](https://www.w3.org/Graphics/JPEG/itu-t81.pdf)

The decoder returns opaque sRGB RGBA8 and assumes sRGB for unprofiled output. It handles grayscale, RGB and YCbCr with bilinear upsampling based on the frame's sampling factors. Samples are centered by default, with co-sited samples supported when specified in EXIF. Adobe transform markers determine the color model when present. For three-component files without Adobe metadata, JFIF indicates YCbCr, explicit `R`, `G`, `B` IDs indicate RGB, and remaining layouts use YCbCr. CMYK and YCCK use an approximate conversion that accounts for Adobe's inverted CMYK convention. Four components without recognized CMYK IDs or an applicable Adobe transform return `SULFUR_STATUS_UNSUPPORTED`.

The loader applies all eight EXIF orientations during decode. `sulfur_image_get_jpeg_info` reports the original dimensions, EXIF orientation and source density. Physical JFIF density takes precedence, followed by EXIF resolution and then JFIF aspect ratio. Embedded ICC profiles, including complete split APP2 profiles, return `SULFUR_STATUS_UNSUPPORTED`. Missing or duplicate ICC segments are invalid. The default limits include 64 MiB of input, 16,384 pixels per axis, 64 Mi pixels, 256 MiB of decoded pixels, 512 MiB of coefficients, 640 MiB of temporary memory and 256 scans. Applications can override these with `sulfur_image_limits`.

Upload JPEGs with `sulfur_graphics_texture_create_from_image` or `sulfur_graphics_texture_update_from_image`. The gallery reuses textures across planar cards, a rotating cube and a lit diffuse material. Its bundled images cover baseline, progressive and grayscale JPEG. Use `--headless` to run offscreen or pass a JPEG path to use it throughout the gallery. Reference tests allow up to three 8-bit levels per channel for IDCT rounding and chroma interpolation. The baseline and progressive fixtures encoded from the same samples decode identically.

On a Ryzen 9 3950X, the release inspector's median file load and decode time over seven warm runs on a 1921 × 1081 YCbCr 4:2:0 image was 70.5 ms for baseline and 76.6 ms for progressive.

```sh
bazel run --config=release //examples/format:jpeg -- image.jpg
bazel run --config=release //examples/graphics:images -- --demo jpeg
bazel run --config=release //examples/graphics:images -- image.jpeg --headless --frames 3
bazel test //tests/unit/format:jpeg_test //tests/integration/format:image_graphics_test

corpus=$(mktemp -d)
cp tests/unit/format/jpeg_fixtures/*.jpg "$corpus"
bazel run --config=asan --copt=-fsanitize=fuzzer-no-link //tests/unit/format:jpeg_fuzz -- -runs=100000 "$corpus"
```

## Wavefront OBJ and MTL

Run the native Wayland viewer with the bundled model or a local model of your own.

```sh
bazel run //examples/graphics:obj
bazel run //examples/graphics:obj -- /path/to/model.obj
bazel run //examples/graphics:obj -- --geometry-only /path/to/model.obj
bazel run -c opt //benchmarks:obj_benchmark
```

The viewer frames the model from its bounds and rotates it automatically. Drag with the left mouse button to orbit, scroll to zoom, press **R** to reset, **P** to switch projection, **L** to switch lighting, **T** to toggle material maps, or **Esc** to close. The window stays open by default. `--frames N` runs a finite session. Use `--headless` for offscreen Vulkan rendering and `--without-maps` to start with the texture maps disabled. The bundled OBJ, MTL, and texture are original Sulfur sample assets.

### Loading and ownership

Link `//:sulfur_format_obj` and include `<sulfur/format/obj.h>` for CPU-only loading. Call `sulfur_obj_load_file`, `sulfur_obj_load_memory` with an explicit byte count, or `sulfur_obj_load_string`. Pass `NULL` for the default config, or initialize a config with `sulfur_obj_config_default` before changing its fields. Each loader returns a `sulfur_status` and can fill a diagnostic with a file, one-based logical statement line, and failure reason. Filesystem failures before parsing use line zero. Standalone material libraries use `sulfur_mtl_load_file` or `sulfur_mtl_load_memory` and expose their materials and images through the same owned handle.

`sulfur_obj_get_mesh` borrows a `sulfur_mesh_asset` with shared positions, optional vertex attributes, indices, ordered sections, materials, decoded images, and bounds. Section ranges describe triangle lists, line lists, or points. Consecutive primitives with the same object, group, topology, and material share a section. A group string records the names listed in its `g` statement. Bounds cover the referenced geometry and include an AABB, its center and dimensions, and a sphere centered on the AABB center. `sulfur_obj_get_material_libraries` borrows the distinct library references in order. `sulfur_obj_destroy` releases the handle and everything it owns.

Link `//:sulfur_graphics_obj` for the loader and Graphics integration, or `//:sulfur_graphics_mesh` for procedural assets. Once a window or offscreen target selects the Graphics device, call `sulfur_graphics_mesh_create` with the imported view or an application-populated `sulfur_mesh_asset`. The asset can be destroyed after upload completes. Graphics owns one vertex buffer, one index buffer, and one Vulkan allocation per distinct decoded image, with views and samplers shared across materials. Use `sulfur_graphics_draw_mesh` inside an active target or window frame and pass the model, view, projection, depth state, and optional lights. Finish the frame before destroying the mesh. Invalidate or destroy retained panes that reference it before calling `sulfur_graphics_mesh_destroy`. The mesh must be destroyed before its Graphics context.

### Supported geometry and materials

- OBJ supports `v`, `vt`, `vn`, `f`, `l`, `p`, `o`, `g`, `s`, `mtllib`, and `usemtl`. Indices are one-based or negative relative to the preceding records. Faces can use every combination of position, texture coordinate, and normal indices, including mixtures within one face. Lines can specify texture coordinates. Points use position indices. The parser accepts decimal and scientific notation, comments, tabs, LF and CRLF, and trailing backslash continuation between tokens.
- Source positions, winding, scale, and axes are preserved. `v x y z w` accepts the rational weight and uses XYZ for polygonal geometry. `v x y z r g b` accepts RGB in [0, 1]. Seven-component vertex records are ambiguous and are rejected. Texture coordinates use U and V, with omitted V defaulting to zero. A third texture component is accepted and ignored for 2D sampling. Images retain their decoded row order, and OBJ maps flip V once after applying scale and offset. [Wavefront OBJ format appendix](https://paulbourke.net/dataformats/obj/obj_spec.pdf).
- Supplied nonzero normals retain their source values in the CPU asset. Graphics normalizes them on upload. Missing normals use flat face normals with smoothing off. With smoothing enabled, they use an area-weighted sum keyed by source position and smoothing group, including across UV seams. If opposing contributions cancel, the first face normal supplies the direction. Explicit normals override generated values.
- Math projects a polygon onto the dominant axis plane and triangulates concave faces while preserving winding. Self-intersection, repeated or collinear corners, and degenerate triangles produce diagnostics. A face is nonplanar when a vertex lies more than `1e-5` times the face extent away from its plane through the first vertex. Nonplanar faces are rejected. Free-form curves, surfaces, and execution directives such as `call` and `csh` are unsupported. The loader ignores unrelated metadata statements.
- MTL supports `newmtl`, `Ka`, `Kd`, `Ks`, `Ke`, `Ns`, `d`, `Tr`, `illum`, `Pr`, and `Pm`. The last `d` or `Tr` determines opacity. Material names are case-sensitive and duplicate definitions fail. Unassigned geometry uses a white default material, and undefined material names retain their assignments with default values. A material uses metallic–roughness PBR when it supplies `Pr`, `Pm`, `map_Pr`, or `map_Pm`. Other materials retain their traditional `illum` behavior. An untextured material defaults to roughness 1 and metallic 0. A metallic map with no explicit `Pm` uses a factor of 1 so the map supplies the full value. [Alias|Wavefront MTL reference](https://paulbourke.net/dataformats/mtl/) · [Original PBR extension proposal](https://ben3d.ca/blog/extended-wavefront-obj-mtl-for-pbr/)

| MTL statement | Sulfur behavior |
| --- | --- |
| `map_Ka` | Modulates traditional ambient color in linear light. |
| `map_Kd` | Modulates diffuse or PBR base color in linear light. Uses source alpha for coverage. |
| `map_Ks` | Modulates traditional specular color in linear light. |
| `map_Ns` | Multiplies the traditional `Ns` exponent by a sampled linear scalar. The highlight calculation uses a minimum exponent of 1. |
| `map_Ke` | Modulates emissive color in linear light. Defaults to white emission when `Ke` is omitted. |
| `map_d` | Multiplies opacity by a sampled scalar. |
| `bump`, `map_Bump`, `map_bump` | Perturbs the shading normal from height gradients. |
| `norm` | Samples linear RGB tangent-space normals with +X along U, +Y along the transformed V axis, and +Z along the surface normal. An active normal map takes precedence over bump. Both are retained. |
| `map_Pr`, `map_Pm` | Multiply roughness and metallic factors by linear scalar channels, defaulting to red. Packed textures can share one decoded image and one Vulkan texture. |
| `refl` | Preprocesses a material-specific reflection environment. `sphere` uses a mirror-ball projection. Six matching square `cube_*` faces take precedence over a sphere. Incomplete or incompatible face sets remain available as metadata. Material reflections override the specular environment for that material. Global diffuse environment lighting remains independent. |
| `disp` | Retains the image and map options for geometry displacement. Displacement rendering is deferred. |

| Texture option | Sulfur behavior |
| --- | --- |
| `-s`, `-o` | Independent U/V scale and offset. The optional third component is retained as metadata. |
| `-clamp` | Selects edge clamping or repeat addressing. |
| `-imfchan` | Selects scalar luminance (`l`), red, green, blue, or alpha (`m`). |
| `-bm` | Sets bump or normal strength. Signed bump strength can invert the perturbation. Displacement strength is retained as metadata. |
| `-mm` | Applies base plus gain times the sampled value, after decoding to linear light or linear scalar data. Invalid for RGB normal maps. |
| `-blendu`, `-blendv` | Selects linear interpolation or nearest sampling independently along each axis. |
| `-texres` | Retains the requested resolution as metadata. |
| `-type` | Selects sphere or cube right, left, top, bottom, front, or back on `refl`. Cube order corresponds to +X, −X, +Y, −Y, +Z, −Z. |

Map options are validated for the statement they modify. Later occurrences of an option set its value. Material paths may be quoted or contain spaces. Vendor-specific sheen, clearcoat and anisotropy statements, spectral and XYZ material colors, and procedural material maps are outside the supported subset.
- Maps decode through the shared image loader, which supports JPEG, PNG, BMP, and binary portable graymap and pixmap. The shader modulates diffuse color with vertex colors and the diffuse map. It multiplies opacity by vertex alpha, diffuse alpha, and the selected opacity-map channel. Map transforms and repeat or clamp-to-edge addressing apply independently. Opacity-map color channels are sampled as scalar data. Graphics performs lighting and blending in linear light with sRGB input colors. `illum 0` uses unlit rendering, `illum 1` uses ambient and Lambert diffuse, and higher values enable Blinn-Phong specular highlights. Emission is supported in both paths.
- Mesh drawing records opaque sections first. It sorts translucent sections back to front by view-space bounds center, retaining depth tests and disabling depth writes for those sections. Ordering is approximate for intersecting surfaces and triangles within one section. Applications drawing multiple translucent meshes control their mesh submission order.

### Resource resolution and limits

File loads resolve libraries relative to the OBJ and maps relative to their MTL. The source directory is the default filesystem root. Set `asset_root` to an approved ancestor when assets use sibling directories. The filesystem resolver accepts regular files and rejects rooted or URI references, paths escaping the root, and symlink components in external references. Missing libraries and missing or undecodable textures fail the load, with the referencing statement in the diagnostic. Set `load_textures = false` to keep material metadata without opening texture files, or `load_materials = false` to load geometry and material names without opening libraries.

Memory and string loads accept a URL or provider URI as their source. For a legacy path resolver, pass a virtual root-relative `source_name` such as `models/part.obj` if references require a base directory. The callback receives a normalized root-relative path, an upper byte bound, and its application context. Returned bytes remain valid until the optional release callback runs, or until the load returns if the callback is absent. Without a resolvable source, OBJ loads geometry and material names and retains library references for inspection.

Defaults allow 64 MiB per source or referenced file, 64 MiB across resolved external files, 64 KiB per logical line, 256 MiB of tracked live parser and retained asset data, and 64 MiB of decoded RGBA pixels. Defaults bound the source positions, normals, texture coordinates, and faces to two million each, unified vertices to four million, indices to twelve million, materials to 4,096, and external references to 256. Images are limited to 8,192 pixels per side. Faces have a default limit of 256 corners and a hard configurable ceiling of 4,096. A cumulative polygon work budget bounds triangulation and intersection validation. The image decoder also uses temporary scratch bounded separately by the encoded file and decoded image limits. Profile peak tracks importer buffers and retained pixels.

### Benchmark

`//benchmarks:obj_benchmark` measures the bundled sample and a generated 256 × 256 textured quad grid. It reports file reads, parser work, triangulation, vertex deduplication, normal generation, image decoding, upload, completed offscreen frame time, tracked CPU memory, and actual mesh-owned Vulkan allocations. Triangulation, shared-vertex lookup, and grouping depend on parser output and perform irregular CPU work. The benchmark also compares direct CPU and adaptive Math normalization across the two vertex counts and a million vectors, including any device transfers. The importer keeps mesh preparation on the CPU and uploads the final buffers once.

## FBX scenes and animation

`//:sulfur_format_fbx` imports binary and ASCII FBX from files or explicit-size memory buffers. Initialize `sulfur_fbx_config` with `sulfur_fbx_config_default` to select geometry, materials, textures, skeletons, animation, morph targets, cameras and lights independently. `sulfur_fbx_get_scene` returns a borrowed scene valid until `sulfur_fbx_destroy`. The importer copies mesh and scene data and bakes clips before releasing the parser's scene. The importer and Animation library link without Vulkan. `//:sulfur_format_model` selects OBJ or FBX by signature and text headers with an extension fallback, and accepts a shared resolver. Applications can attach the imported hierarchy beneath any application transform through `sulfur_scene_instance_set_root`.

Scene nodes are parent-first. `UINT32_MAX` marks an absent parent, mesh, camera or light. Local affine matrices preserve the imported rest pose, and geometry transforms apply to the node's attachment. ufbx resolves pivots and rotation conventions and inserts helper nodes for special scale inheritance. Runtime animation uses baked translation, quaternion rotation and scale on those nodes. Source coordinates and units are preserved by default. Set `target_axes` and `target_unit_meters` to choose conversion. The front axis points toward the viewer. Camera optics and node transforms are available separately, with a local camera forward direction of −Z and up direction of +Y.

Mesh assets retain indexed polygon-corner attributes, bounds, material sections and control-point correspondence. Mesh instances share geometry and can supply their own material assignments. Graphics can share uploaded textures across meshes with the same image ordering, and material variants share the original mesh geometry and images. Imported material maps use the existing Graphics sampling and color paths. One UV set is selected per material section. Conflicting UV sets, rotating UV transforms, separate wrap modes per axis, layered textures and procedural textures have limited support and can generate diagnostics. Applications may select supported point, directional and spot lights for a draw. FBX decay metadata is retained separately from Graphics' existing attenuation model.

External textures resolve within the approved asset root. Relative references use the source directory within that root. The default filesystem resolver rejects absolute, URI, parent-directory and symlink paths. Memory loads can provide a remote or provider URI as their source or use an explicit resolver. Embedded images decode from memory. Missing or unsupported textures produce diagnostics and leave their material values usable. Parser allocations, depth, scene and geometry counts, decoded images, external and embedded resources, animation work and retained data have configurable limits.

`//:sulfur_animation` is shared by all scene sources. Use `sulfur_scene_instance_create` with a scene whose lifetime covers the instance. Mutable pose, root, morph weights and material overrides belong to each instance. Sample clips by absolute time, advance independent playback with caller-supplied elapsed time, or blend two sampled clips with an application-supplied crossfade weight. Baked FBX steps use adjacent double timestamps and rotations use shortest-path spherical interpolation. Caller-authored tracks also support stepped, linear and Hermite interpolation for vectors and scalar values. Scalar tracks are available for application sampling. Use `sulfur_animation_bind` with an independently loaded clip to resolve paths and check hierarchy, unit scale and rest matrices, or provide explicit target node indices. Full retargeting, arbitrary property application and layered animation at runtime are outside the supported subset.

Linear and rigid skinning use per-mesh joint bind data. Additional influences are reduced to the strongest configured count and renormalized. Morph deltas and intermediate shape weights are applied before skinning. CPU deformation writes caller-owned arrays. The optional Graphics deformer owns a separate output vertex buffer per instance and reads the same base mesh on CPU or Vulkan. Vulkan Compute writes the final Graphics vertex buffer directly on the Graphics device. Automatic deformation uses the Scheduler's work estimate and recurring timings on the Graphics device. Applications may still provide an explicit vertex threshold or select the CPU or Vulkan mode. Workloads with a graphics-only queue use CPU deformation. Release frame and retained-pane references before updating a deformer or destroying it. Destroy deformers and variants before the source Graphics mesh, and destroy scene instances before their CPU asset. A static mesh uploaded without a deformer is independent of the imported CPU asset.

The gallery opens a decorated Wayland window by default. Its original bundled assets demonstrate multi-material geometry, textured mesh instances, a transform animation, two-joint skinning, a progressive morph, a camera and light, and a separate ASCII clip file. Use the arrow keys to orbit, plus or minus to zoom, M to select meshes, Tab to choose clips, Space to play or pause, square brackets for speed, comma and period to seek, R for the rest pose, B to show joints, J or K to adjust morph weight, G to switch deformation paths, and C to use the imported camera.

```sh
bazel run //examples/graphics:fbx
bazel run //examples/graphics:fbx -- /path/to/model.fbx --animation /path/to/clip.fbx
bazel run //examples/graphics:fbx -- --inspect
bazel run //examples/graphics:fbx -- --headless --gpu --frames 24
bazel test //tests/unit/format:fbx_test //tests/integration/format:fbx_graphics_test
bazel run --config=release //benchmarks:fbx_benchmark
```

The FBX benchmark reports parser, geometry, texture and baking timings, CPU and Vulkan deformation timings, upload and memory measurements, and animation and palette sampling costs. Its deformation workloads replicate the bundled panel at 256, 8,192 and 131,072 vertices per instance. The offscreen tests compare CPU and Vulkan positions, normals and tangents to a tolerance of `2e-5`, compare rendered pixels, and verify that animation changes the image.

Additive and dual-quaternion skinning, vertex caches, non-mesh procedural geometry, FBX area-light translation and renderer-specific material graphs are outside the supported subset. Applications can use imported geometry with their own collision and physics state and apply resulting transforms to scene instances.

FBX parsing uses ufbx v0.23.1, copyright Samuli Raivio, under the MIT license. The Bazel archive is pinned by SHA-256 and includes the upstream license. [ufbx documentation](https://ufbx.github.io/) · [upstream license](https://github.com/ufbx/ufbx/blob/v0.23.1/LICENSE)

## UI buttons

`//:sulfur_ui` registers labels, buttons, checkboxes, sliders, radio buttons, and switches as independent controls through [include/sulfur/ui.h](../../include/sulfur/ui.h). The UI context borrows Event and optionally Input and Graphics. Each control has a stable ID within its context and can be destroyed individually. Shared operations set bounds, visibility, enabled state, stacking, navigation order, hit testing, input participation, focusability, and accessibility. Use `sulfur_ui_control_measure` to get the constrained preferred size. Setting either dimension to zero requests its preferred size.

Create a static label with `sulfur_ui_label_create` and set its text with `sulfur_ui_control_set_text`. The returned control uses shared sizing, pane layout, alignment, styles, and optional image content. Labels skip focus and hit testing by default and expose `SULFUR_UI_ROLE_LABEL` with the displayed text as their default accessible name. Use `sulfur_ui_label_destroy` for early removal or let the UI context clean up its labels.

Visual stacking uses `sulfur_ui_control_set_stacking`. Tab and controller navigation use `sulfur_ui_control_set_navigation_order` with lower values first and registration order for ties. Navigation skips hidden, disabled, unfocusable, and input-disabled controls. `sulfur_ui_control_set_hit_testable` controls geometry queries independently of input participation. A control that participates in hit tests and has input disabled can be returned by `sulfur_ui_hit_test` and lets pointer input reach eligible controls behind it.

With Input attached, UI subscribes to normalized events at the configured priority. Configure the context's window ID and logical region for overlapping panes or windows. A captured interaction follows its initiating device and window, plus the contact ID for touch, until release or cancellation. Controls handle their own keys before global navigation and default actions. UI queues semantic events with numeric context and control IDs. Dispatch the Event queue again after Input dispatch to deliver those events. Button activation and optional held-repeat behavior remain available through the button API.

Shared styling supports light and dark themes, state overrides, font selection, focus appearance, and layout of optional text and image content. Artwork can use borrowed parsed SVG documents or documents owned by the control through memory and file setters. Keep borrowed textures, fonts, decoded images, and SVG documents alive while their controls use them. SVG layers use named elements and can use stretch, contain, cover, natural, or nine-slice sizing. Buttons support skins and overlays, checkboxes style their indicator and mark, and sliders style layers such as the track and handle. Cached artwork refreshes on the next draw when its sizing, display scale, or SVG revision changes. The shared SVG alpha hit region uses a cached Vulkan raster.

Call `sulfur_ui_render` inside an active Graphics frame with a logical-coordinate orthographic projection. UI uses Graphics clipping and restores the caller's mapping and clip. Set an invalidation callback to request a Runtime render, or call `sulfur_ui_is_dirty` when rendering on demand. UI and its controls can also run with a shared Event Loop. UI releases its owned textures and geometry through Graphics, which keeps recorded resources alive through their final draw. The Graphics release calls transfer ownership immediately, including when an active frame or retained pane still holds a reference.

## Pane layout

Ordinary panes keep their explicit coordinates. Set `sulfur_pane_set_layout` on the default pane or an existing child pane to arrange a row or column. Use `sulfur_pane_insert_pane` and `sulfur_pane_insert_control` to insert or move children. The position is the final index, and the current child count appends. A pane or control has one layout parent. Membership borrows the child. Removal or parent destruction detaches it, and its original owner remains responsible for its lifetime. `sulfur_pane_create_detached` provides panes for modal composition, offscreen applications, and layout tests without a Graphics context. The root returned by `sulfur_ui_modal_get_pane` belongs to the modal.

Each layout item sets width and height independently. Use Fixed for pixels, Content for preferred size, Percent for a value from 0 to 100, and Fill with a positive weight. Width and height include borders and padding. Margins are additional and cumulative. Percentages along the arrangement axis use the content space after participating margins and gaps. Intrinsic measurement uses preferred sizes for Percent and Fill until a definite allocation exists. A zero maximum leaves the dimension unconstrained. Opt-in shrink weights handle shortages. Use wrapping with a line gap, or select Clip, Scroll, or Visible overflow. Scroll viewports use their configured preferred size during intrinsic measurement.

Read double-precision outer and content coordinates with `sulfur_pane_get_layout_bounds`. Window roots track window size. Call `sulfur_pane_arrange` to set a detached root's allocation or `sulfur_pane_resolve_layout` to apply pending changes explicitly. Native pane frames clip to the content and its ancestors. Application drawing inside a native pane is pane-local. Shared UI rendering uses the coordinates of its context. Keep window-backed layout controls in a window-sized UI context and render that context using the window projection. Modal layout uses its own presentation boundary. Custom Graphics panes can pass unhandled wheel or touch deltas to `sulfur_pane_scroll_at` in the root's layout coordinates.

Run `bazel run //examples/ui:layout` for a resizable layout with a persistent toolbar and footer, a scrollable sidebar, direct and buffered drawing, and a pane-based modal. Use `--headless` for Vulkan readback or `--frames N` for finite windowed rendering. Run `bazel run //benchmarks:ui_benchmark -- --layout` to measure construction, measurement, resize, child edits, and reparenting without GPU allocation.

### Pane decorations

Attach decorations with `sulfur_ui_tabs_create`, `sulfur_ui_splitter_create`, and
`sulfur_ui_scrollbar_create`. Use the existing UI context and control styling for
themes, focus, and SVG layers. Pane layout accounts for reserved decorations,
padding, and borders in the application content bounds. The native pane frame
records decorations with direct and buffered drawing. Virtual panes record
them with their own frame, and detached panes use the UI context or modal that
contains them.

Tabs borrow the child panes supplied to `sulfur_ui_tabs_insert`. The selected
child fills the application's content area. Other children retain their state
while hidden. Tabs can sit on any edge and their strip scrolls when it fills.
Apply an image or SVG icon through `sulfur_ui_tabs_control`. An application
accepts a close request by calling `sulfur_ui_tabs_remove` with the requested
pane ID. Removal or destruction of the tab set detaches the children, and the
application can reparent or destroy them. Destroying or reparenting a child
removes its tab automatically.

Create a splitter between two adjacent children of an unwrapped row or column.
The splitter respects the children's dimension limits and applies proportional
Fill sizing by default. Enable fixed sizing to keep the resulting sizes in
pixels. Preview mode commits on release. Destruction removes the divider and
keeps the pane sizes from the last committed resize. The pane or UI context
owns the attachment lifetime.

Scrollbars can reserve viewport space or overlay content. With automatic
visibility, a reserved scrollbar can make the other axis overflow. An
always-visible scrollbar is disabled when that axis has no range. Both axes
use the existing pane scroll offset, including changes from `sulfur_pane_set_scroll`.
Use the UI context's input handling for wheels and touch, and focus a scrollbar
to adjust it with navigation keys or a controller.

Subscribe to `sulfur_ui_pane_event_type` for selection, close requests,
reordering, resizing, and scroll changes. Events carry `sulfur_pane_id`
identifiers that remain valid as identifiers after pane destruction. The tab
event identifies the affected child and the splitter event includes bounds
of the two resized panes.

Run `bazel run //examples/ui:pane_decorations` for nested tabs, splitters,
scrolling, and custom SVG controls. The gallery accepts `--frames N` and
`--headless` for finite and offscreen execution.

#### Collapsible areas and accordions

Use `sulfur_ui_collapsible_create` with a host pane and two direct children for
the header and content. Arrange them in a column for vertical collapse or a
row for horizontal collapse. The header can contain other controls, alongside
the disclosure control returned by `sulfur_ui_collapsible_control`. Configure
its indicator with SVGs and set `transition_ns` to animate the reveal through
the UI event loop. Collapsed content retains its layout and control state and
is excluded from layout and focus traversal. Subscribe to
`sulfur_ui_pane_event_type` for expansion and collapse.

After `sulfur_ui_card_configure`, attach a disclosure with
`sulfur_ui_card_make_collapsible`. Supply the footer to reveal it together
with the body. To control each independently, leave the footer out of that
attachment and give it a separate disclosure in the same header.
Use `sulfur_ui_card_set_skin_svg` for a borrowed SVG background. The skin
follows the card's arranged size as the body and footer expand or collapse.

Create an accordion on the pane whose direct children are the collapsible
hosts. The independent and multiple policies let each member toggle on its
own. Exclusive permits an empty group and required exclusive keeps a member
expanded whenever the group has members. Horizontal and vertical groups can
nest inside a member's content.

### Text fields

Create a single-line field with `sulfur_ui_text_field_create`. Typeahead uses
the same editor. Configure multiline mode, a grapheme limit, text validation,
wrapping, line height, and read-only mode with `sulfur_ui_text_field_configure`.
Set alignment on the underlying control. A Content height grows between the
configured line limits. Fixed, Percent and Fill heights use the allocated
pane viewport. Scrollbars appear when multiline text overflows. Selection
offsets are UTF-8 byte positions at grapheme boundaries.

Switching to single-line mode retains the text and displays existing newlines
as spaces. Switching back displays those same line breaks again. In multiline
mode, Enter inserts a newline and CR and CRLF normalize to LF. In single-line
mode, Enter emits `SULFUR_UI_ACTIVATED`. Tab navigates by default, and multiline
fields can opt into tab insertion. Text and selection changes use
`sulfur_ui_event_type`. See the editors in `bazel run //examples/ui:dropdowns`.

### Modal variations

Use `sulfur_ui_modal_configure` on a new modal to set up a tooltip, dialog,
floating card, popover or notification. The original positioning, sizing,
appearance and dismissal setters remain available. A tooltip is passive.
A hover card is a popover with hover activation. An `Event Loop` drives delays,
timeouts and optional animations. Dialog and notification actions publish
`sulfur_ui_modal_result_event_type` with the modal and action IDs.

Use `sulfur_ui_modal_get_regions` to borrow the modal-owned header, body and
footer panes. Use `sulfur_ui_card_configure` to arrange the same regions in an
ordinary pane. An embedded card borrows its supplied panes. Applications can
draw its background with `sulfur_pane_draw_background` when using a detached
layout. A stacked notification uses the shared bottom-right column. Disable
stacking to position a notification explicitly or anchor it to a pane.

### Collections and progress

`sulfur_ui_collection_create` builds a list or tree using one viewport and
scrollbar. Items have stable IDs and own copies of their labels. Artwork,
textures, user data and optional content panes are borrowed. Insert a tree
parent before its children. A model callback supplies item metadata and the
collection allocates drawing resources for the visible range. Use the individual
item APIs to edit an existing model and the view callbacks to filter or sort it.
Selection survives filtering, scrolling and collapsed branches. Bulk expansion
and collapse events use item ID zero. Lazy requests carry the requesting
branch's ID. Attach custom content to individual items with detached panes.

Use `sulfur_ui_progress_configure` to switch between determinate bars,
indeterminate bars and spinners. Set numeric range, text or percentage labels,
orientation, direction, state and timing on the same control. Use the shared
SVG background, Track, Track Content, Indicator and Overlay layers to style it.
`bazel run //benchmarks:ui_benchmark -- --collections` compares list and tree
operations and Vulkan drawing at 1,000, 10,000 and 100,000 items.

### Tables

Create a table with `sulfur_ui_table_create` and insert its control into a
pane. Both axes accept the same track definition. IDs are nonzero and scoped
to the table axis. Supply a parent before its children. Sulfur copies the
definitions and heading text for each instance. Content sizing supports
preferred, minimum and maximum dimensions. Percent values range from 0 to
100 and Fill values are positive weights.

Use `sulfur_ui_table_set_text` for simple content or
`sulfur_ui_table_set_cell` for images, SVG icons, custom Vulkan drawing,
controls and detached panes. A detached pane can host another table or a
collapsible detail area. Span members are explicit stable IDs and each member
list includes the anchor ID. Full-width and full-height spans follow the
tracks on their axes. Overlapping cells are rejected. Style fields inherit
from the table, then column, then row, then cell. A track's heading or footer
style applies to that region. Table configuration can provide shared heading,
footer and group styles and adjust separator width and color.

Use `sulfur_ui_table_set_track_model` for bulk axis metadata and
`sulfur_ui_table_set_cell_model` for cells supplied on demand. Explicit
cells take precedence at their intersections. The table copies text supplied
by a cell callback before requesting another cell. Supply a release callback
when a provider mounts controls or panes. Keep other callback resources
alive until that release or until the cell provider is replaced. Explicit
cells and headings borrow non-text resources. A mounted control or pane should
belong to one cell or heading. Use track `preferred` values for virtual
content sizing. Scrolling reuses the visible materialization and releases
offscreen provider cells, with an active editor retained until editing ends.

Leading and trailing frozen tracks remain visible as the middle band scrolls.
Filter and sort callbacks operate on stable tracks while preserving their
parent relationships. A Summary Only track displays its data cells when
collapsed and displays its descendants and group heading when expanded.
Applications supply summary values and respond to lazy child requests by
inserting tracks. Optional resizable and reorderable flags enable header
dragging. The programmatic resize API can reset to the authored sizing or
size a track from measured content.

Use `sulfur_ui_table_event_type` for selection, activation, heading actions,
structure, resizing and editing. Cell controls continue to emit their own UI
events. `sulfur_ui_table_edit` records editing transitions and uses the
application's edit callback to validate an action. Query a table, row, column
or cell by stable ID with `sulfur_ui_table_get_accessibility`. Pass zero for
the axis that does not apply.

## Interactive UI examples

```bash
bazel run //examples/ui:controls
bazel run //examples/ui:controls -- --headless
bazel run //examples/ui:buttons
bazel run //examples/ui:checkboxes
bazel run //examples/ui:sliders
bazel run //examples/ui:selection_controls
bazel run //examples/ui:showcase
bazel run //examples/ui:modal_variations
bazel run //examples/ui:collections
bazel run //examples/ui:tables
bazel run //examples/ui:collapsible
bazel run //examples/ui:progress
bazel run //examples/ui:panes
bazel run //examples/ui:runtime
bazel run //examples/ui:buttons -- --headless
bazel test //tests/unit/ui:button_test //tests/integration/ui:ui_render_test
bazel run //benchmarks:ui_benchmark
bazel run //benchmarks:ui_benchmark -- --render
```

The examples open decorated Wayland windows and redraw on interaction and window changes. The combined controls gallery shares one context across standard and SVG controls. It has commands to change the theme, swap overlapping controls, change values, show a hidden control, add or remove a button, and switch between direct and buffered panes. Start in buffered mode with `--buffered` before the usual window arguments. The headless run exercises touch, dynamic control changes, and Vulkan readback. Each control gallery includes standard and SVG-styled controls. Tab and Shift+Tab move focus. Use Space to activate the focused button or checkbox and the arrow keys to adjust a slider. The slider gallery shows live and committed values and includes a slider with wheel adjustment. Buttons and checkboxes have light and dark themes. The panes example shows overlapping direct and buffered panes alongside a composited virtual pane. The Runtime example shows rendering on demand and displays its frame count. Each example also accepts `--headless` for a deterministic run.

Grouped controls can share a native windowed gallery. Include representative behavior and standard and SVG-styled appearances.

The benchmark measures button creation, preferred-size measurement, hit testing, normalized event handling, optional offscreen rendering, resident-memory change, and idle thread CPU time at 10, 100, 1,000, and 10,000 buttons. GPU results depend on the available Vulkan device and fonts.

## UI radio buttons, selection groups, and switches

Create one `sulfur_ui_selection_group` per mutually exclusive choice. A group
registers shared controls in insertion order and uses their context-local
control IDs. Group IDs are also stable within the context. A member belongs to
at most one group, and members may occupy different panes in the same UI
context and modal scope. Add a radio to its pane or modal before assigning it
with `sulfur_ui_radio_button_set_group`. That function can also move a radio
between compatible groups or detach it. A detached radio has an independent bit
that activation sets. Use `sulfur_ui_radio_button_set_selected` to clear its bit.

Required groups select the first member when added. Select a different initial
member with `sulfur_ui_selection_group_select` or the radio setter. Optional
groups allow an empty selection, represented by member ID zero, and support
explicit clearing. Repeated activation keeps the current radio selected.
Programmatic selection can select hidden or disabled members. Hiding or
disabling a selected member preserves its value. Removing the selected member
from a required group searches forward from its old position, wrapping to the
start and preferring visible, enabled members. It falls back to the next
remaining member if none are eligible. Removing the selected member from an
optional group clears the selection. Group membership borrows controls.
Destroying a control removes it from its group. Destroying a group detaches its
members, which become unselected independent controls. The context owns the
lifetime of remaining groups and controls. A pane move that would split a group
across modal scopes is rejected. A scope change caused by removing or destroying
a pane detaches any member whose new scope differs from its peers.

Ordinary buttons can join the same groups with `sulfur_ui_button_set_group`.
Use `sulfur_ui_button_set_selected` or the group API for a programmatic change.
Group changes use `sulfur_ui_selection_event_type`. Standalone toggle buttons
continue to emit `SULFUR_UI_SELECTED_CHANGED`.

Enable connected button styling on a row or column pane with
`sulfur_ui_pane_set_buttons_connected`. The pane's gap sets the spacing. A zero
gap shares one border between aligned neighbors. The pane's stretch and fill
settings size and align its buttons. Each visible run resolves its ends from
the current pane layout, including when a row wraps. Selection group membership
and connected styling can be configured independently.

A group uses its first registered member's navigation position as one Tab stop.
Focus enters at the selected eligible member or at the first eligible member in
registration order. Shift+Tab moves in reverse order. Arrow navigation follows
membership order, skipping ineligible controls and moving focus with
selection. Groups default to both axes and wrapping. Use
`sulfur_ui_selection_group_set_navigation` to change these settings.
`controller_selection_previous` and `controller_selection_next` default to
D-pad Left and Right. The separate `controller_previous` and
`controller_next` bindings move between Tab stops. Setting focus directly
preserves selection. Space, Enter, the configured controller activation
binding, pointer, and touch activate radio buttons and switches on release
after a completed press.

Use `sulfur_ui_switch_set_value` for a Boolean update, with optional
notification, and `sulfur_ui_switch_toggle` for a notifying programmatic
toggle. Programmatic value setters also work while a control is disabled.
`sulfur_ui_switch_set_geometry` configures the track, thumb, spacing, and gap
in logical units. `sulfur_ui_switch_set_track_text` copies optional labels for
the space beside the thumb. An optional track-content SVG layer can supply
icons. Switches use a 150 ms thumb transition with a borrowed Event Loop.
The Boolean value commits immediately and a reversal starts at the displayed
thumb position. Use `sulfur_ui_switch_set_transition_duration` to configure the
duration in nanoseconds, with zero for an immediate transition, or
`sulfur_ui_set_animations_enabled` to control animation across a UI context.
Hidden switches and switches in closed modals or without an Event Loop snap
to their committed value. A single UI timer runs while visible transitions
are active. Keep the Event Loop alive through UI destruction.

Use `sulfur_ui_radio_button_control` or `sulfur_ui_switch_control` for the
shared content, style, hit testing, accessibility, placement, layout, and
preferred-size APIs. `sulfur_ui_radio_button_set_indicator_geometry` configures
the outer diameter, border, mark diameter, and gap. Indicators accept leading,
trailing, above, and below placement. Accessibility exposes radio and switch
roles and the state in `selected`. Radios expose group ID, one-based position,
and member count.

Load raster or SVG artwork with `sulfur_visual_load` or `sulfur_visual_load_memory`.
Use `sulfur_ui_control_set_icon` for control content. Pass positive dimensions
for a specific display size, or pass zero for both to use the visual's intrinsic
pixel dimensions. Use `sulfur_ui_control_set_skin` to apply loaded artwork to a
supported control layer. `sulfur_ui_control_set_skin_memory` and
`sulfur_ui_control_set_skin_file` load and own the artwork. The file setter also
accepts URLs and registered provider locations.

Radio layers cover the background, ring, mark, overlay, and focus. Switch
layers cover the background, track, thumb, optional track content, overlay,
and focus. Each layer accepts separate selected/on and unselected/off visuals
and normal, hovered, pressed, or disabled variants. A variant falls back to the
same value's normal artwork, then to unselected/off artwork for shared
layers. Marks and track content are value-specific. SVG skins support copied
element IDs and revision-aware rendering. Raster skins use the image's native
pixels for nine-slice source insets. Keep borrowed visuals, SVG documents, fonts,
images, and textures alive through their use by the control. The UI reuses
cached artwork when only the thumb position changes.

Subscribe to `sulfur_ui_selection_event_type` and
`sulfur_ui_switch_event_type` for previous and committed values, IDs, activation
source, and monotonic timestamp. The whole transition is committed before
enqueueing a change. A completed activation queues the shared release event,
then any semantic change, then the shared activation event. An unchanged
value produces no semantic change. Membership and policy changes that change
the selection publish a group event. Group destruction silently detaches
members. Enqueue failures report an error with the committed state intact.

```bash
bazel run --config=release //examples/ui:selection_controls
bazel run //examples/ui:selection_controls -- --headless
bazel test //tests/unit/ui:selection_controls_test //tests/integration/ui:selection_render_test
bazel run //benchmarks:ui_benchmark -- --selection-render
```

The gallery demonstrates the application controller input path with **Controller
step**, which publishes a normalized D-pad event through the shared Input
context. The Vulkan render test samples default, disabled, focused, and SVG
controls and checks SVG cache reuse during thumb movement. Finite native runs
use `--frames N`. Use `--selection` for the CPU benchmark or
`--selection-render` for the first and warmed Vulkan frames up to 1,000
controls. Both measure up to 10,000 controls for creation, destruction,
preferred size, selection changes, normalized input, RSS, and idle CPU time.

## UI dropdown menus, selects, and typeahead

Create a control with `sulfur_ui_dropdown_create` and choose
`SULFUR_UI_DROPDOWN_MENU`, `SULFUR_UI_DROPDOWN_SELECT`, or
`SULFUR_UI_DROPDOWN_TYPEAHEAD`. Insert its shared control into a pane or set
explicit bounds. The dropdown owns its pane-based popup and restores focus to
the opener on dismissal. The popup uses the space below the opener or flips
above it when more room is available. Set its maximum height with
`sulfur_ui_dropdown_set_popup_height`. Long lists scroll with the wheel,
touch drags, or keyboard navigation. Up and Down move among eligible rows,
Right and Left open and close submenus, Enter commits, Escape dismisses, and
Tab moves out of the dropdown. Controller equivalents use the shared UI
bindings, with D-pad navigation and the south button available by default.

Supply items through `sulfur_ui_dropdown_set_items`. Assign each item a
distinct nonzero ID and an application-defined value. In menus, list a parent
item before its children and set each child's `parent_id`. Menus report
actions, including the item ID and value, while preserving the trigger label.
Use item flags for disabled rows, separators, checked state, or actions that
keep the menu open. Set a shortcut string to display the shortcut alongside
the item. Register the actual accelerator in the application. For selects,
the first eligible item becomes the initial selection. Opt into a placeholder
and empty selection with `sulfur_ui_dropdown_set_allow_empty`. Pass ID zero to
`sulfur_ui_dropdown_select` to clear an optional selection.

Typeahead starts with an empty selection. It handles UTF-8 edit transactions,
native Input text sessions, and the Input clipboard. Search matches use
case-insensitive substring matching by default. Supply a filter callback for
custom matching and keep it free of UI mutations. Escape restores the
committed label. Enable custom values explicitly. Enter commits unmatched
text as a custom value when enabled, and Ctrl+Enter commits it even when a
matching item is highlighted. A custom choice has ID zero, a label, and
`custom = true`. An empty choice has ID zero and a null label.

Enable asynchronous sourcing with `sulfur_ui_dropdown_set_async` and
subscribe to `sulfur_ui_dropdown_event_type`. A request event carries a query
and request ID. Start application work from that event, then call
`sulfur_ui_dropdown_supply` on the owning UI thread with the same ID.
Completions for older queries or a closed dropdown return
`SULFUR_STATUS_INVALID_RANGE`. The application owns the provider's work and
must avoid completing it against a destroyed control. Provider results
preserve the committed choice even when it is absent from the latest list.
Action and selection-change events carry copied labels that are valid
through dispatch. Programmatic selection can suppress the event.

The dropdown copies item labels and shortcuts. SVG documents and fonts are
borrowed. In particular, keep a selected icon alive until the choice changes
or the dropdown is destroyed. The shared item control returned by
`sulfur_ui_dropdown_item_control` is borrowed until item-list replacement.
Use shared style and SVG methods on it or the trigger, and
`sulfur_ui_dropdown_set_popup_svg` to skin the popup. The dropdown
accessibility query exposes expanded state, editability, shortcut labels, and
the committed value alongside the shared role and focus metadata.

```bash
bazel run //examples/ui:dropdowns
bazel run //examples/ui:dropdowns -- --headless --frames 2
bazel test //tests/unit/ui:dropdown_test //tests/integration/ui:dropdown_render_test
```

## UI sliders

Create a slider with `sulfur_ui_slider_create` and use `sulfur_ui_slider_control` for shared bounds, visibility, enabled state, focus, padding, and accessibility. The default range is 0 to 100. A zero step is continuous; a positive step snaps to increments anchored at the minimum, with the maximum always reachable. Values halfway between permitted points snap upward. Range and step changes normalize the current value. `sulfur_ui_slider_set_value` can publish a value-change event or update silently.

Sliders support horizontal and vertical layouts, reversed direction, pointer and touch dragging, arrow and Home/End/Page keys, configurable controller button bindings, and optional wheel adjustment. The wheel is disabled until its increment is set. Live updates are the default; commit-on-release retains a preview value until release and discards it on cancellation. Subscribe to `sulfur_ui_slider_event_type` for slider events, and dispatch the Event queue after input handling. The default track, fill, handle, and focus indicator draw through Vulkan Graphics in light or dark themes. The accessible slider record includes its numeric range, value, step, and orientation; operating-system screen-reader integration is not implemented.

Sliders can use separate SVG skins for the background, track, filled track, handle, ticks, foreground, and focus indicator. Each layer accepts memory, a file or a borrowed parsed SVG, with optional named elements and state-specific artwork. The filled layer caches the full artwork and clips it to the value as the handle moves. `sulfur_ui_slider_set_ticks` enables a uniform count of ticks with optional numeric labels. `sulfur_ui_slider_set_value_display` shows the live or preview value.

```bash
bazel run //examples/ui:sliders
bazel test //tests/unit/ui:slider_test //tests/integration/ui:slider_render_test
```

## Graphics

The initial [Graphics API](../../include/sulfur/graphics.h) owns one Vulkan instance and presentation-capable Device per graphics context. Multiple render targets share that device. Targets borrow a native `VkSurfaceKHR`; the creator retains ownership of the surface and destroys targets before the surface. Graphics uses Sulfur Memory for host-visible draw data, records Vulkan graphics commands, and presents through swapchains. Shapes and TrueType glyph outlines are prepared on the CPU; the Vulkan fragment shader performs coverage, antialiasing, blending, and rasterization. `sulfur_graphics_get_native` exposes borrowed Vulkan handles for direct interoperation, and `sulfur_graphics_get_device` exposes the borrowed Sulfur Device after the first target is created. Both remain valid until the graphics context is destroyed.

For each frame, call `sulfur_graphics_begin`, optionally `sulfur_graphics_clear`, issue draw operations, and call `sulfur_graphics_end`. The existing `sulfur_graphics_present` also ends a frame. A zero-sized frame ends without presentation; an unavailable swapchain image is skipped so a minimized window does not block the caller indefinitely. One frame at a time may be active on a target, and the target waits for its previous submission before reusing draw buffers and commands. Swapchain recreation retains presentation resources until their use is complete. Graphics and direct Vulkan users must synchronize shared queue access on the host.

Create reusable geometry with `sulfur_graphics_geometry_create` after a target has selected the Graphics device. Positions have two or three float components; planar positions use z = 0. Optional per-vertex colors contain four RGBA floats per vertex, and optional per-vertex texture coordinates contain two floats per vertex. Optional `uint32_t` indices select vertices, and topology chooses triangles, triangle strips, lines, line strips, or points. `sulfur_graphics_draw` multiplies vertex colors by a uniform RGBA color and records a planar draw in the active frame. Planar drawing continues to use draw order for overlap and does not depth-test z. `sulfur_graphics_draw_spatial` and `sulfur_graphics_draw_spatial_textured` use the same geometry and appearance with model, view, and projection matrices; their depth state selects depth testing and writing, front-face orientation, and front or back face culling. Depth is cleared to 1 at the start of each frame and before each visible pane segment, uses the less comparison, and is shared by spatial draws within each segment. `sulfur_transform_perspective_f32` and `sulfur_transform_orthographic_f32` produce right-handed projections for a camera looking along negative z with Vulkan depth in [0, 1] and screen y increasing downward. The caller can build a view matrix with the existing transform and inverse functions. `sulfur_graphics_texture_create` and `sulfur_graphics_texture_update` manage RGBA GPU textures with nearest-neighbor and linear sampling, partial atlas regions, and consistent sRGB/alpha blending through `sulfur_graphics_draw_textured`. Draws retain their order relative to shape calls and share one frame submission. Geometry and textures must remain alive through `sulfur_graphics_end`; retained direct panes also keep their geometry alive until invalidated or destroyed. Destroy resources before their Graphics context.

Each draw records the current planar mapping or its explicit spatial model, view, and projection matrices, so an application can change views between draws in one pane and reuse the same geometry. Draw calls and shape or text calls keep their submission order. Planar geometry, shapes, and text do not test or write depth; when recorded after spatial content, they appear as ordered overlays. A later spatial draw can cover an earlier overlay where its depth test passes, while the overlay does not change the stored depth. Depth-tested spatial draws can read depth without writing it by setting `write = false`; enabling depth writing requires `test = true`. A camera-facing sprite uses `sulfur_graphics_draw_spatial_textured` with a model rotation that cancels the view rotation and typically disables depth writing for its transparent pixels. Direct, buffered, and virtual panes accept the same mixture of draw calls.

### Surface materials

Initialize a reusable `sulfur_graphics_material` with `sulfur_graphics_material_init` and pass it to `sulfur_graphics_draw_spatial_material`. Both models default to white diffuse color, black emission, opacity 1, opaque coverage, an alpha cutoff of 0.5, and single-sided lighting. Traditional materials also default to black specular color, ambient intensity 0.2, and shininess 0.2. Material RGB factors default to sRGB. Linear encoding supports HDR emission. Diffuse and specular factors, opacity, cutoff, ambient intensity, and shininess range from 0 to 1. Geometry with any assigned map needs UVs. Each map uses an existing Sulfur texture and selects nearest or linear filtering independently.

In linear light, Graphics multiplies diffuse color, interpolated vertex color, and the diffuse sample. It multiplies emission by the emissive map and specular color by the specular map. Each absent map contributes one. The shininess map scales normalized shininess using the red channel converted back to its encoded value after sampling. Traditional Vulkan shading adds ambient, diffuse, and Blinn-Phong specular reflection to emission. It requires vertex normals and invertible affine model and view matrices. Its exponent is `max(1, exponent * shininess_sample)`, where `exponent` is the explicit positive `specular_exponent` or `128 * shininess`. For X3D values, copy normalized shininess and set `opacity = 1 - transparency`. Unlit shading adds emission to the base color and accepts geometry without normals.

The legacy material draw accepts an optional directional light. Its world-space direction follows the light rays. Light color is sRGB, and each legacy light intensity ranges from 0 to 1. With a null or disabled light, only emission contributes. The view supplies the eye position for perspective projection and the world-space viewing direction for orthographic projection. With `double_sided` enabled, illuminated back faces use flipped normals. The draw's depth state controls face culling. `sulfur_graphics_draw_spatial_material_lights` accepts up to 64 ambient, directional, point, and spot lights and skips disabled entries. Materials may supply an explicit ambient RGB coefficient.

Point lights and spotlights use world-space positions, inverse-square attenuation, and a range cutoff. A zero range is unlimited and a zero minimum distance selects one world unit. A spotlight's direction points from the source into the scene and is normalized on submission. Its cone angles are half-angles in radians and must satisfy `0 <= inner_cone <= outer_cone <= pi/2`. The angular factor is one inside the inner cone, falls off smoothly in cosine space between the cones, and is zero outside the outer cone. Equal angles give a hard edge. A surface point coincident with the light position receives no direct contribution. Use `sulfur_graphics_light_validate` to check a descriptor's applicable fields before drawing.

Material opacity, interpolated vertex alpha, diffuse texture alpha, and the optional opacity-map channel multiply. Diffuse and opacity maps can use independent UV scale, offset, orientation, and repeat or clamp sampling. Opaque draws write fully opaque color. Masked draws discard fragments below the cutoff, leaving their depth untouched, and write fully opaque color for the survivors. Blended draws use premultiplied alpha and keep submission order. Typically enable depth testing and writing for opaque and masked draws. Draw blended surfaces back to front with depth testing enabled and depth writing disabled.

Each draw snapshots the material and light values and borrows the referenced textures. Keep textures alive through the end of any frame that records them. Direct pane reuse replays the snapshot, and buffered reuse keeps the rendered image. Call `sulfur_pane_invalidate` and record the pane again when changing its lights, material, or texture bindings. Updating or destroying a texture automatically invalidates panes that used it. After destruction, update material descriptors before recording another draw.

Initialize `sulfur_graphics_lit_material` with `SULFUR_GRAPHICS_SHADING_PBR` and draw it with `sulfur_graphics_draw_spatial_lit`. Defaults are a white opaque dielectric, metallic 0, roughness 1, dielectric reflectance 0.04, and occlusion, normal strength, and emissive intensity of 1. `surface.diffuse` is the base color. PBR uses GGX with Smith visibility and Schlick Fresnel for direct lights. Ambient lights contribute diffuse indirect light scaled by occlusion. Emission adds to the shaded surface color. Set `lighting.environment_map` to add image-based diffuse and specular lighting.

The metallic, roughness, and occlusion factors multiply their sampled channels. To use a packed occlusion–roughness–metallic texture, bind the same image to all three maps, select red, green, and blue respectively, and set each factor to 1 for texture-only control. Base color and emission use sRGB decoding before multiplication, and emission also multiplies by emissive intensity. Data maps use linear sampling through a view of the same Vulkan image. Each PBR map supports its own transform, orientation, wrap mode, and filter. Normal maps use RGB tangent-space normals and scale their lateral components by normal strength. The shader reconstructs the tangent frame from world-space derivatives and the normal map's transformed UVs, with the surface normal as the fallback when the UVs are degenerate. Use `double_sided` with `SULFUR_GRAPHICS_CULL_NONE` to illuminate both faces.

PBR draws into standard targets support exposure and optional Reinhard or ACES-style tone mapping. For scenes with overlapping transparent surfaces, draw the scene into an offscreen `sulfur_graphics_offscreen_target_create_hdr` target and apply exposure and tone mapping once to its composed texture with `sulfur_graphics_draw_tone_mapped`. HDR draws store raw linear radiance in an RGBA32F attachment. Readback with `sulfur_graphics_target_read_rgba32f` returns linear premultiplied RGBA values. HDR targets require RGBA32F attachment blending and filtering support from the device. Shared indexed meshes can use `SULFUR_MESH_SHADING_PBR` and the `pbr` fields of `sulfur_mesh_material`. Initialize absent map indices to `UINT32_MAX` and specify the desired scalar factors and UV scale.

Run `bazel run --config=release //examples/graphics:geometry -- --demo materials-pbr` (or use the gallery's **Materials** category button) to open the Wayland gallery. Use `--list` to list all nine demonstrations, **WASD** to orbit, **R/F** for roughness, **M/N** for metallic, **L** for fill lights, **-/=** for exposure, **T** for tone mapping, and **Space** to pause. Pass `--demo materials-traditional` (or `--traditional`) for the traditional and spotlight gallery. Its bottom row includes hard and soft cones, overlapping colored beams, and specular highlights. Add `--headless --frames 3` to render three frames offscreen. Run `bazel run -c opt //benchmarks:obj_benchmark` to measure traditional frame times with different spot counts and PBR frame times with one, four, and sixteen lights for both textured and untextured materials.

### Custom Graphics shaders

Create a shader with `sulfur_graphics_shader_create` after creating the first
Graphics target. Supply application-authored Vulkan SPIR-V, with `main` as the
default entry point. Use Bazel's `glslc` and `spirv-val` at build time. Graphics
checks the module header, instruction boundaries and entry point. The application
supplies trusted modules validated for the device and the interface below. Keep
source compilation, general reflection, and X3D shader-node translation outside
this interface.

Use `sulfur_graphics_draw_shader` for planar geometry and
`sulfur_graphics_draw_spatial_shader` for geometry with model, view, projection
and depth state. Set `sulfur_graphics_mesh_set_section_shader` on an uploaded mesh
to use the same shader material for that section. The override supplies its own
surface shading. Section culling, depth and transparency ordering use the mesh's
authored settings. Built-in lighting and shadow passes still use their own shader
interfaces. A null override removes the local binding, and material variants can
inherit the base mesh's binding.

Use `sulfur_graphics_scene_renderer_set_occurrence_shader` to override the visible
surface shader for one occurrence and zero-based mesh section. The renderer
stores the binding locally using the occurrence's current mesh ID. The binding
applies when that occurrence uses the assigned mesh and section, including both
sides of a split section. Pass `NULL` to clear the binding, even if the occurrence
has switched meshes. Assignments and removals take effect on the next draw and
require no additional prepare call. Occurrences still share geometry, and the
Scene renderer uses the authored material for shadow casting.

Use `sulfur_graphics_draw_post_process` to write into a destination viewport.
Pass the completed texture of another offscreen target or an ordinary sampled
texture. Chain effects by alternating between targets. The destination must be
distinct from the current inputs, and borrowed offscreen textures must be
reacquired after resize. Geometry blends premultiplied output over the target.
Post-processing replaces pixels in the current rectangular clip.

Custom geometry vertex inputs use locations 0 through 3 for `vec3` position,
`vec4` vertex color, `vec2` UV and `vec3` normal. Location 3 is supplied when the
geometry includes normals. The default geometry vertex shader passes tinted color
and UV to fragment locations 0 and 1. The default post-process vertex shader
generates a full-viewport triangle with `gl_VertexIndex`. Fragment shaders write
color at location 0. Declare one combined `sampler2D` at binding 0 of each set
from zero through `texture_count - 1`, up to four textures.

Use `sulfur_graphics_buffer_create` with a Graphics context that has a target to
allocate a Memory buffer on the rendering device. Combine the usage flags for
every consumer. `sulfur_graphics_geometry_create_from_buffers` takes retained
vertex and optional index or indirect buffer ranges. Use the existing packed
`SULFUR_GRAPHICS_VERTEX_*` layout and unsigned 32-bit indices. Indirect records
contain unsigned 32-bit vertex or index count, instance count, and first vertex
or index, then a signed 32-bit vertex offset for indexed draws, and a zero first
instance. Supply bounds that enclose shader-produced vertices across updates.

Use `sulfur_graphics_shader_create_with_buffers` to bind retained uniform or
storage ranges for vertex and fragment reads. Declare those bindings in the
descriptor set immediately after the shader's texture sets. Use
`sulfur_graphics_mesh_create_from_buffers` or `sulfur_graphics_mesh_set_geometry_buffers`
to bind compatible vertex and index ranges. Use `sulfur_graphics_scene_renderer_set_mesh_buffers`
with the scene mesh resource ID to apply the ranges to its occurrences. Mesh
sections keep their original index ranges. Set the binding before preparing
deformers that use it. Automatic deformation uses the resident shader path for
shared vertices.

Create application compute shaders with `sulfur_graphics_compute_shader_create`.
Declare storage and uniform buffers in descriptor set 0 and sampled or storage
images in set 1. `sulfur_graphics_storage_texture_create` allocates a linear
RGBA8 or RGBA32F texture that a shader can write and Graphics can sample. The
first write defines its contents. A completed offscreen target can supply a
sampled input. Graphics schedules `sulfur_graphics_shader_dispatch_compute`,
retains its resources, and resolves pending shader work before drawing dependent
frames. Use `sulfur_graphics_shader_wait` when the application needs completion
before doing other work. Buffer-only workloads can use the existing automatic
placement and copy-back path on a different device. Shared image dispatches use
the Graphics device and whole textures. See
`bazel run //examples/graphics:showcase -- --demo shader_resources`.

Both stages share this 128-byte push-constant layout.

```glsl
layout(push_constant) uniform SulfurDraw {
    mat4 transform;
    vec4 tint;
    vec4 viewport;
    vec4 parameters;
    uvec4 metadata;
} draw;
```

`transform` maps geometry into clip space. `viewport` contains the origin and
dimensions in framebuffer pixels. For full-viewport texture coordinates, use
`(gl_FragCoord.xy - draw.viewport.xy) / draw.viewport.zw`. `parameters` contains
four application values. `metadata.x` identifies the target encoding (0 for
encoded UNORM, 1 for sRGB attachment, 2 for linear HDR), `metadata.y` is a bit
mask of premultiplied input textures, and `metadata.z` is the texture count.
Produce premultiplied output using the target's encoding.

Shader creation consumes SPIR-V immediately. Draws copy tint, parameters and
bindings. Meshes and Scene renderers retain attached shader programs and borrow
their textures. Keep borrowed textures alive while bound. Invalidate retained
panes when their draw parameters or shader bindings change. Destroy a shader
after clearing its bindings and dropping recorded draw references. Shader layout
and Vulkan pipeline compatibility follow the [Khronos Vulkan specification](https://docs.vulkan.org/spec/latest/chapters/pipelines.html).

### Spatial shadows

Create an optional depth atlas with `sulfur_graphics_shadow_atlas_create`. Pass a byte limit to cap the Vulkan depth image allocation, or zero for the device limit. `sulfur_graphics_shadow_atlas_memory` reports its current allocation. Resize the target when more space is needed and reacquire its borrowed texture after a successful resize.

Set each light's `first_shadow_view` and `shadow_view_count` to its slice of the view array. A count of zero disables casting for that light. For directional lights, supply world bounds for a single orthographic map or a camera for one to six texel-snapped cascades. The camera can supply split distances and padding for each cascade. Individual view regions can override the light's default resolution. Generated point-light views use the order +X, −X, +Y, −Y, +Z, −Z. Spotlights use their outer cone to derive the view. Supply `shadow_far` or `shadow_distance` when a positional light has unlimited range. `shadow_depth_bias` is in normalized depth units. `shadow_normal_bias` is in world units. Set `shadow_intensity` to 1 for full attenuation and use hard comparisons or PCF with a radius up to eight texels.

Assign nonoverlapping atlas regions directly or call `sulfur_graphics_shadow_pack`. Submit the current view array and caster instances to `sulfur_graphics_shadow_render` before recording receivers. Casters borrow geometry and optional surface materials for the call. Masked casters use the same cutoff, opacity, vertex alpha, and texture sampling as the visible material. Blended materials are omitted from the depth pass. `sulfur_graphics_mesh_shadow_casters` exposes the triangle sections of a shared indexed mesh for submission with the instance's model transform. Set a caster's `skip` flag to disable casting independently of receiving.

Retrieve the atlas texture with `sulfur_graphics_target_get_texture` and supply it and the rendered views to `sulfur_graphics_draw_spatial_lit` through `sulfur_graphics_lighting`. Traditional, Lambert, and PBR materials honor `receive_shadows`. Mesh draws accept the same lighting descriptor through `sulfur_graphics_mesh_draw.lighting` and can opt out with `ignore_shadows`. Shadows attenuate the corresponding direct light. Ambient and emissive contributions retain their values.

Every-frame views always regenerate. When-invalidated views detect changes to relevant caster transforms, mask textures, atlas regions, and view projections. Manual views reuse depth after their initial render until their region or projection changes or the application calls `sulfur_graphics_shadow_invalidate`. Pass `NULL` to invalidate all views. Atlas updates invalidate retained panes using that texture. Unchanged maps can be reused across frames and compatible targets on the same Graphics context.

Run `bazel run --config=release //examples/graphics:geometry -- --demo shadows` for the Wayland shadows demonstration or add `--headless --frames 3` for offscreen rendering. Press **1/2/3** to toggle the sun, point light, or spotlight, **R/F/C** for resolution, filtering, and cascades, **-/=** and **W** for bias, **U/I** for update policy and invalidation, and **A** (or the **Atlas** checkbox) to show the depth atlas. Run `bazel run -c opt //benchmarks:shadow_benchmark` to measure atlas generation, material sampling, cache reuse, and Vulkan depth memory.

### Vulkan interoperability

This section records the current native integration interface. Application-side
Vulkan synchronization is migration work under the [architectural contract](#architectural-contract).

After the first target selects a device, `sulfur_graphics_get_native` returns the context's Vulkan instance, physical device, logical device, queue, and queue family. These handles are borrowed; the Graphics context owns them. Create custom Vulkan pipelines, descriptors, and resources with this `VkDevice`, and use its queue family for resources accessed by Sulfur. Keep application-owned objects alive through their last GPU use, destroy them before the Graphics context, and never destroy Sulfur-owned handles. External queue submissions must be synchronized on the host against all Sulfur consumers of that queue, including Scheduler. If application commands on another queue or submission produce data for a Sulfur frame, the application must arrange Vulkan semaphores or fences, access barriers, and queue-family ownership transfers as required before that frame uses the data.

`sulfur_graphics_geometry_get_native` returns borrowed vertex and optional index `VkBuffer` handles. Use the returned `vertex_stride` when creating Vulkan vertex bindings. It is 36 bytes for geometry with no normals and 48 bytes when normals are present. Position, color, and UV retain offsets 0, 12, and 28. The optional `vec3` surface normal begins at offset 36, and `has_normals` reports whether it is present. The public `SULFUR_GRAPHICS_VERTEX_*` constants describe these layouts. Planar positions have z = 0. Absent colors are white and absent texture coordinates are zero. Recompile native consumers against the current headers when using the expanded material structures. Indices use `VK_INDEX_TYPE_UINT32`. Keep these read-only buffers and their geometry alive through their final GPU use.

Supply per-vertex object-space normals through `sulfur_graphics_geometry_desc.normals`. Graphics validates and normalizes them on upload. Math can calculate a winding-based polygon normal with `sulfur_face_normal_f32` or generate flat and smooth normals for triangle geometry with `sulfur_surface_normals_generate`. Smooth normals use face-area weights across consistently wound shared edges within the crease angle in radians. Position IDs identify shared geometric positions across texture or color seams. Face IDs identify triangles from the same polygon. The returned source-vertex mapping lets the caller copy attributes when a sharp edge requires a vertex split. Nonmanifold or inconsistently wound shared edges split the smoothing groups. Degenerate triangles and invalid indices return errors.

`sulfur_graphics_draw_spatial_normals` maps world-space normals to RGB. The Vulkan vertex shader applies the model matrix's inverse transpose to the directions, and the fragment shader normalizes them after interpolation. The operation requires a finite, invertible affine model matrix. View and projection affect the positions on screen. Run `bazel run --config=release //examples/graphics:geometry -- --demo normals` for animated flat and smooth spheres, crease angles, nonuniform scaling, and normal vectors drawn as lines.

During an active frame, `sulfur_graphics_draw_native(target, callback, user)` inserts a custom Vulkan draw at that point in the same ordered pane stream as Sulfur geometry, shapes, and text. It works in direct, buffered, virtual, and offscreen targets. Sulfur invokes the callback while recording the target's primary command buffer inside subpass 0 of an active render pass. The callback receives a borrowed command buffer, the current render pass, color and depth attachment formats, framebuffer extent, pane viewport, and clipped scissor. The recording structure and command buffer may be used only during that callback; the command buffer is owned, submitted, and recycled by Sulfur. The callback must not begin or end a render pass, end or submit the command buffer, or change attachment image layouts or ownership. Custom graphics pipelines must be compatible with the supplied render pass and subpass 0: one color and one depth attachment at the supplied formats, single-sample rasterization, color in `VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL`, and depth in `VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL`. Recreate a pipeline if render-pass compatibility changes after target resize or swapchain recreation. The callback is responsible for binding its pipeline, descriptor sets, buffers, push constants, and any dynamic state it uses; the supplied viewport and scissor already enforce pane clipping and should be applied by custom pipelines that use dynamic viewport and scissor.

Sulfur records native commands inline, then restores its viewport and pane scissor. Its later draws rebind their own pipelines, descriptors, buffers, and push constants. Custom draws can enable depth testing and writing against the pane's depth attachment; ordered planar overlays drawn afterward do not test depth and remain visible. Within this render pass, Vulkan attachment operations retain normal draw ordering and synchronization. For storage buffers, storage images, or other resources shared with custom commands, the application must record suitable Vulkan memory barriers and maintain valid image layouts and access masks. The callback cannot report a status to Sulfur; store failures in application state and inspect them after frame end. Retained direct panes may replay a callback, so its `user` data, borrowed geometry, and application Vulkan objects must remain valid until that pane is invalidated or destroyed. Buffered pane reuse preserves its completed image and does not rerun the callback.

`sulfur_graphics_target_wait` waits for the target's most recent frame submission and rejects an active frame. Call it after frame end before modifying or destroying application resources used by the callback, or before rebuilding a pipeline tied to the prior render pass. Destroying a target also waits for its GPU work. This fence covers that target's submission; synchronize any independent Vulkan work separately. The interop path uses the existing Graphics device and target, so no second Vulkan device, copied Sulfur buffer, or scene graph is required.

Offscreen rendering uses the same pane and target drawing interface without requiring a native window or presentation surface. Create an offscreen target directly with `sulfur_graphics_offscreen_target_create` or a virtual pane with `sulfur_pane_create_virtual(graphics, width, height, &pane)`. Virtual panes do not require desktop positions, window stacking order, or native window resources (`sulfur_pane_get_window` returns `NULL`, and window-only setters such as `sulfur_pane_set_bounds`, `sulfur_pane_set_stacking_order`, and `sulfur_pane_set_visible` return `SULFUR_STATUS_UNSUPPORTED`; use `sulfur_pane_set_size` or `sulfur_graphics_target_resize` to change dimensions). Render into a virtual pane with `sulfur_pane_frame_begin` and `sulfur_pane_frame_end`, then obtain its borrowed GPU texture via `sulfur_pane_get_texture` (or `sulfur_graphics_target_get_texture`) and draw it directly into ordinary panes or other virtual panes with `sulfur_graphics_draw_textured` without CPU readback. Vulkan render-pass subpass dependencies synchronize image transitions automatically. Invalid feedback loops—such as drawing a virtual pane's texture into itself, sampling a virtual pane while its frame is active, or beginning a virtual pane frame while its texture is referenced by another active frame—are detected and rejected (`SULFUR_STATUS_INVALID_ARGUMENT` or `SULFUR_STATUS_RESOURCE_BUSY`).

Set `sulfur_pane_config.buffered = true` to retain an ordinary pane in its own GPU image. `sulfur_pane_frame_begin` and `sulfur_pane_frame_end` draw updated content with the same logical coordinates, clipping, and drawing calls as a direct pane; buffered content is composited into the active window frame. Call `sulfur_pane_frame_reuse` in a later window frame to submit the retained content without drawing it again. Direct panes can also reuse their last commands. Moving or restacking a pane does not invalidate its content. Changing its dimensions or display scale, updating or rerendering a texture it sampled, or calling `sulfur_pane_invalidate` requires the next content to be drawn again; reuse returns `SULFUR_STATUS_RESOURCE_BUSY` in that case. Each window frame is composed from its submitted panes and a fresh swapchain image. `sulfur_pane_get_render_stats` reports render and reuse counts.

Use `sulfur_graphics_set_retention_preference` to choose a Graphics context default from 0.0 (direct) to 1.0 (independently buffered visible panes). `sulfur_pane_set_retention_override` and `sulfur_pane_clear_retention_override` optionally override that choice for one ordinary pane. Intermediate preferences consider recent reuse, the amount of drawing recorded, available device-local memory, and visibility. The policy caps retained pane images at the smaller of 64 MiB or one sixteenth of the largest device-local memory heap; an image that exceeds the cap stays direct. An explicit `sulfur_pane_config.buffered = true` remains buffered, and virtual panes remain offscreen regardless of the preference. A mode change invalidates cached content and makes `sulfur_pane_frame_reuse` return `SULFUR_STATUS_RESOURCE_BUSY` until the application redraws with its existing geometry. `sulfur_window_get_render_stats` reports the current visible mode counts and cumulative rendering statistics. Direct command replay counts as a cache hit and a pane redraw because its geometry is rasterized again; buffered image reuse counts as a hit without redrawing pane content.

For window content, `sulfur_window_frame_begin` returns a borrowed Graphics target and `sulfur_window_frame_end` presents it and performs the necessary Wayland commit. The window owns that target; callers must not destroy it or retain it after destroying the window. `sulfur_window_context_get_graphics` returns the window context's borrowed Graphics context for direct Vulkan interoperation. All windows created from one window context use the same Graphics context and compatible Vulkan device.

General text rendering reuses the same TrueType font infrastructure as window decorations. Load an application-selected TrueType font from memory with `sulfur_graphics_font_create` (and release it with `sulfur_graphics_font_destroy` before destroying the Graphics context) or obtain the context's borrowed default font with `sulfur_graphics_get_default_font`. Query scaled vertical metrics with `sulfur_graphics_font_get_metrics`, measure UTF-8 single-line advance width with `sulfur_graphics_font_measure`, check glyph availability with `sulfur_graphics_font_has_glyph`, and draw positioned, aligned, colored, and transformed text with `sulfur_graphics_draw_font_text` (`SULFUR_GRAPHICS_TEXT_LEFT`, `CENTER`, or `RIGHT`; `max_width == 0` disables ellipsis truncation). Flattened glyph outlines are cached per font for reuse across draws, and glyphs are rasterized directly on the GPU in Vulkan using 4×4 supersampled non-zero winding coverage with full transform, opacity, and pane clipping support (no CPU glyph bitmap rasterization). Supported font format and Unicode limitations: standard TrueType `.ttf` (`0x00010000` sfnt) files containing `glyf`/`loca` quadratic outlines (simple and composite glyphs up to depth 4) and a Unicode BMP `cmap` format 4 subtable (U+0000–U+FFFF); OpenType CFF outlines, WOFF/WOFF2, color/bitmap glyph tables, kerning, complex text shaping/ligatures, bidirectional layout, multi-line wrapping, and non-BMP supplementary codepoints (U+10000+, which fall back to `?` along with invalid UTF-8 byte sequences) are not currently supported.

Use `//:sulfur_text` and `<sulfur/text.h>` to measure text, extract outlines, and build planar spatial geometry without a Graphics context. Create a font from TrueType bytes or resolve ordered generic or installed families through a font cache. Resolved fonts are borrowed from the cache. The cache reuses each face's outlines and glyph geometry. `sulfur_spatial_text_build` accepts explicit lines, horizontal or vertical layout, advance and line directions, alignment, spacing, requested line lengths, and a maximum extent. It returns an owned result with line bounds, overall bounds, origin, and a mesh. Use the mesh with existing Scene transforms, materials, depth testing, and textures. Release the result with `sulfur_spatial_text_destroy`.

Windowing depends on Graphics for decoration and content presentation. Graphics depends on Device and Memory, while Device, Memory, Compute, Scheduler, and Math remain usable without Windowing. Wayland surface creation stays in Windowing. Pane coordinates remain relative to content; visible direct and buffered panes are composed into one window frame.

## Shared Scene appearance

`sulfur_appearance` and `sulfur_mesh_types` are device-independent. Scene stores light descriptions, material bindings, and a global environment association. Use `sulfur_graphics_mesh` to prepare them for an existing Graphics context. Native, OBJ/MTL, and FBX meshes use the same section preparation. Direct Graphics applications can still prepare material, light, and environment resources independently of Scene.

### Lights and distance

- Light colors and material factors use sRGB by default. Set `SULFUR_COLOR_LINEAR` for authored linear factors. Linear emission and environment radiance can exceed 1. Texture color follows its image encoding. Metallic, roughness, occlusion, normal, bump, and other numerical channels use data views where applicable. Opacity alpha always uses the untransformed alpha channel. A texture can serve several numerical roles or color roles with independent sampling through the existing texture views.
- A directional or spot direction points along emission. A Scene occurrence transforms its direction and FP64 local position. Graphics subtracts the camera origin before narrowing. Uniform scale adjusts the world radius and attenuation distance together. For nonuniform scale or shear, the inverse linear transform gives the shader the light-local distance and spotlight angle. The direction used for surface illumination remains in world space. A noninvertible punctual light transform is reported as unsupported. Area dimensions follow the emitter transform. A rectangular emitter must remain rectangular, a disk must remain circular, and a spherical emitter requires uniform orthogonal scale.
- Punctual attenuation uses a hard range cutoff when range is positive. Native lights can keep zero range unbounded or set `range_limited` to make it empty. The common modes are constant, inverse distance, inverse square, inverse cubic, clamped polynomial `1 / max(1, c + l*d + q*d²)`, and inverse square with the smooth range multiplier `max(0, 1 - (d/range)^4)`. Scene punctual lights express explicit minimum distance in authored local units. Legacy inverse square defaults to a minimum of one attenuation unit. Physical inverse square uses a small numerical safety floor in attenuation units.
- Spot angles are half-angles in radians, with full strength inside the inner cone and zero outside the outer cone. The transition is smoothstep in cosine by default. Linear angle and squared cosine ramp are available. A pair of equal cone angles defines an abrupt edge.
- Legacy intensity is artistic. Its attenuation unit defaults to the scene's unit. Importers and native applications that want unit-invariant legacy attenuation specify `attenuation_unit_meters`. Scene also resolves supported radiant intensity or candela for punctual lights, irradiance or lux for directional lights, and radiance for area lights. The shader uses these as scene-linear scalar strengths and does not infer a spectral or exposure calibration. Watts and lumens require an emission distribution or source calibration and return `SULFUR_STATUS_UNSUPPORTED`.
- Directional, point and spot profiles can opt into independent ambient intensity. Traditional and Lambert materials multiply it by their ambient term and the light's applicable distance, cone and shadow factors. This allows an enabled light to supply ambient contribution at zero direct intensity. The default relative ambient mode preserves native Graphics behavior. PBR retains its existing relative ambient and environment paths. [X3D lighting](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/lighting.html)
- Scope can be global, a light occurrence's parent subtree, or one named occurrence ID. A root-level parent-scoped light is global. Resolve lights after evaluating Scene transforms. The bridge supports caller-owned cached light arrays keyed by lighting revision, camera origin, and recipient. A capacity query omits the output array. When the output array is too small, the batch API returns `SULFUR_STATUS_INVALID_RANGE` and the complete required count.
- Scene owns requested shadow settings. Graphics owns view indices, atlas allocation, and scheduling. Use `sulfur_scene_instance_set_cast_shadow` to edit casting for one occurrence without changing its material, illumination, or reception. The Scene renderer uses visible opaque and masked triangle sections as casters. Blended sections and animated caster corrections remain outside this path. Directional maps can fit the visible Scene bounds when they are tighter than the camera frustum. Point maps use six world-space faces. Spot maps follow the light-local cone and have the near-plane and field-of-view limits of one perspective shadow map. An area or ambient request can be reported as unsupported while still contributing unshadowed light.

FBX light intensity retains the artistic interpretation supplied by ufbx. Its none, linear, quadratic, and cubic decay modes become constant, inverse linear, inverse square, and inverse cubic respectively. FBX spot angles convert to radians and use the legacy smooth cosine transition. FBX near and far ramps are diagnosed when reduced to a hard far cutoff. Area shape metadata is retained and a diagnostic reports when the source does not supply reliable emitter dimensions. X3D punctual lights use polynomial coefficients and linear-angle falloff. The common `physical_material_unit` field can associate candela with polynomial punctual lights or lux with directional lights when shading physical materials. Both shading paths use the authored scalar. Photometric exposure and spectral calibration remain application choices. [ufbx reference](https://ufbx.github.io/reference) · [X3D lighting](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/lighting.html)

### Materials and updates

- `sulfur_mesh_material_default` creates an inspectable reusable unlit, Lambert, traditional, or PBR descriptor. Traditional materials can distinguish a normalized shininess from a source exponent and can scale an independently authored ambient color. PBR maps select channels individually, including packed occlusion, roughness, and metallic textures. Map UVs use `offset + center + rotate(scale × (uv - center))` with rotation in radians. The optional V flip follows the affine transform. A binding selects a numeric or named UV set. The shared sampler describes independent wrapping, minification, magnification, and mip filtering. Default per-axis wrapping inherits the legacy settings. FBX supports independent wrap axes and diagnoses UV shear. Displacement maps retain source metadata.
- `sulfur_image_create` copies top-to-bottom straight-alpha RGBA8 or linear RGBA32F rows into an owned image. The input stride may include padding. The resulting image exposes tightly packed rows and can be used with `sulfur_graphics_texture_create_from_image`. An sRGB Vulkan texture can also expose numerical channels from the same storage through its unorm view. For a PNG whose gamma or chromaticities change its decoded color samples, `retain_png_samples` preserves the original numerical values alongside the color pixels. `sulfur_image_get_data_pixels` borrows the numerical RGBA8 rows. For a base-level texture, Graphics can store distinct samples in a second layer. A mipmapped numeric binding uses a UNORM mip chain to preserve numeric filtering.
- Explicit coverage takes precedence over image transparency. Masked and blended coverage apply the selected opacity-map value to effective alpha. The default multiplies material, vertex and diffuse texture alpha. A diffuse map can replace the underlying alpha contribution when required by the source material. Masked pixels below the cutoff are discarded in color and shadow passes. Opaque coverage writes solid alpha. Blended mesh sections disable depth writes and sort back to front within the mesh.
- Scene's optional material table gives multiple meshes and definitions a shared material identity. Map local material indices to it through `sulfur_scene_mesh.shared_materials` or use the shared table itself as the mesh's material array as FBX does. Texture-bearing shared bindings use a compatible shared image table. Mesh-local section and occurrence associations are preserved. Shared edits are private to one Scene instance, and a per-occurrence section description can replace a shared value. Passing NULL to a property setter restores inheritance, and Scene reset returns to authored state.
- A Scene node can supply an `appearance_texture_transform` to compose with the UV transforms of its surface maps, including those used for normal mapping and masked shadows. The node borrows this immutable descriptor for the lifetime of the Scene. Graphics prepares a material variant that shares the existing geometry and texture allocations and responds to shared material edits.
- Scene copies descriptor values and owns names supplied to `sulfur_scene_add_light`. Other referenced resources, strings, map paths, and mesh binding arrays are borrowed. Retain them for the lifetime of the descriptor. Effective description pointers are invalidated by the corresponding edit or reset. Graphics variants borrow the uploaded mesh, its images and compatible reflection resources. Refresh a prepared occurrence variant when its Scene material revision changes, and destroy variants before their base. Reprepare a variant when its occurrence switches geometry. `sulfur_animation_apply_appearance` uses existing scalar track sampling to update shared or occurrence light and material properties, including diffuse UV offset and scale.
- Scene environments reference uniform, procedural, panorama, cubemap, spherical, or application-prepared resources. Prepare a Vulkan resource once and then bind the current Scene settings with `sulfur_graphics_scene_environment_lighting`. Applications can supply an existing compatible resource for a prepared association. Use `sulfur_graphics_scene_environment_replace` or reprepare the resource when its source or preprocessing quality changes. The caller supplies a compatible prepared Vulkan resource for a preprocessed association. Orientation, exposure, intensity, and background settings update without preprocessing. Diffuse and specular intensities can both be zero while the background is visible. Environmental source and tint values are linear.

Run `bazel run //examples/graphics:geometry -- --demo lighting-scene` (or `--scene`) for common light types, attenuation and spot comparisons, four material models, shared and independent edits, and a matching native and OBJ/MTL pair. The gallery opens a window by default and displays its controls. `--headless --frames 8` cycles the light types through offscreen Vulkan. Run `bazel run --config=release //benchmarks:lighting_bench -- --scene` for timing and allocation checks on shared materials, scoped lights, and environment edits.

## Format-independent scene documents

Link `//:sulfur_format_scene_document` in Bazel or `sulfur-format-scene` in the SDK and include `<sulfur/format/scene_document.h>`. This loads glTF, GLB, OBJ and FBX independently. For X3D, include `//:sulfur_format_x3d_static_scene` in Bazel, install `sulfur-format-x3d` for shared SDK discovery, or link its package in a static SDK build.

1. Call `sulfur_scene_load(location, &document)` with a local path, URL, or registered provider location. Use `sulfur_scene_document_load_memory` for bytes and supply the source location when they have external references. Both identify X3D XML, glTF JSON, GLB, OBJ and FBX. X3D Inline uses the same identification and model loading. Register an application provider once with `sulfur_asset_provider_register`. Use `sulfur_scene_document_load_location` to receive diagnostics or pass optional adapter settings.
2. A failure fills `sulfur_scene_document_diagnostic` with the format, a format-independent kind, the status, the location and the reason. Recovered composition problems are counted in `sulfur_scene_document_info` and read with `sulfur_scene_document_get_diagnostic`. The info also reports the title, viewpoints, the initial viewpoint and animations.
3. `sulfur_scene_document_instance_create` creates and evaluates an instance with its initial bindings. It uses the first authored camera when the model provides no initial binding. For a scene with no camera, the generated viewpoint frames the visible bounds through `sulfur_scene_camera_frame` at the requested aspect ratio.
4. `sulfur_scene_document_runtime_create` executes the document's behavior on a borrowed instance. Steps run X3D routes, sensors, interpolators, scripts and sound through the X3D runtime and Sulfur Event, or advance the active Animation clips for model scenes. Pointer, key and cancellation entry points publish input and report whether the document used it. Scripts run only when the document was loaded with `retain_scripts` and the runtime is given a worker path. To authorize individual document and external script origins, pass `sulfur_scene_document_script_permissions` to `sulfur_scene_document_runtime_create_with_script_permissions`. The callback receives the document origin and a null resource for document authorization, then the effective resource origin for external script authorization. Keep the callback's user data alive for the runtime. Deferred loads use `take_load`, `load_run` on any thread, and `complete_load`.

Use `sulfur_scene_document_runtime_set_animation` to add or update a clip by index without restarting the others.
`sulfur_scene_document_runtime_get_animation` returns its independent clock, speed, pause, loop and weight.
Clips blend by relative weight among the layers that animate each property. Disjoint tracks play
together at full strength. `sulfur_scene_document_runtime_stop_animation` stops one clip.
`sulfur_scene_document_runtime_play_animation` selects a single clip, and passing
`SULFUR_SCENE_DOCUMENT_NONE` stops all clips.

`sulfur_scene_instance_find_occurrence` returns the first matching live occurrence by name in the
given subtree, including its root. Pass `UINT32_MAX` for the whole instance. A miss leaves the output
at `UINT32_MAX`. `sulfur_scene_instance_set_hidden` hides an occurrence and its descendants after the
next Scene update. Clearing the override reveals the current authored or animated visibility.

When Scene attaches a subscene, it converts the child axes to the destination axes when both are
known. Passing zero scale to `sulfur_scene_instance_replace_subscene` uses the ratio of the scenes'
units. Inline supplies the ratio for its containing document. Reflections stay in the subscene
transform so instances keep the original meshes. Math exposes the underlying signed-axis conversion
through `sulfur_coordinate_axes_transform_f64`, where `1`, `2`, and `3` represent X, Y, and Z and
the sign gives the direction. `sulfur_transform_decompose_trs_f64` extracts a translation, rotation
and signed scale from an affine TRS matrix in double precision.

Destroy runtimes before their instances and instances before the document. `sulfur_scene_document_get_x3d`, `sulfur_scene_document_get_model` and `sulfur_scene_document_runtime_get_x3d` expose the format-specific objects to specialized consumers. The format-specific APIs remain available and unchanged.

## Loading and drawing visuals

Include `<sulfur/format.h>` and `<sulfur/graphics.h>`. Call `sulfur_visual_load` with
a local path, URL, or registered provider location. Use `sulfur_visual_load_memory`
for bytes and pass the source location when the SVG contains external references.
`sulfur_graphics_draw_visual` draws into the supplied rectangle within an active
frame. SVG uses the vector renderer at draw time. Raster images use the image
decoder and Graphics texture upload. Destroy the loaded object with
`sulfur_visual_destroy`. Bazel exposes `//:sulfur_format_visual` for CPU-only loading
and `//:sulfur_graphics_visual` for drawing.

`sulfur_graphics_push_state` saves the active target's mapping and clips.
`sulfur_graphics_pop_state` restores them and keeps the recorded draws.
`sulfur_graphics_discard_state` restores the state and drops the draws and their
resource references. Close each state scope before ending its pane or frame
or clearing the entire target.

## Rendering Math primitives

Pass a `sulfur_primitive_mesh` from Math directly to `sulfur_graphics_mesh_create_from_primitive`.
Graphics uploads its attributes, indices and sections through the shared Mesh path.
After upload, the application can destroy the CPU primitive and draw the uploaded mesh with
`sulfur_graphics_draw_mesh`. To assign per-section materials before upload, use
`sulfur_mesh_asset_from_primitive` and `sulfur_graphics_mesh_create`.

## Format-independent scene renderer

Link `//:sulfur_graphics_scene` to render an evaluated `sulfur_scene_instance`. The layer relies on Scene for authoritative definitions, visibility, transforms, and resource bindings. Applications own time, call Animation for playback and property application, and evaluate the Scene before renderer preparation. Graphics preparation never advances the simulation. The same evaluated instance can render to multiple active targets and can have a separate renderer for each Graphics context.

1. Create a renderer with `sulfur_graphics_scene_renderer_create`. Keep the context, Scene instance and the asset's referenced CPU resources alive.
2. Call `sulfur_graphics_scene_renderer_prepare` after Scene evaluation with the CPU, Vulkan or automatic deformation policy. It uploads visible referenced meshes on first use, shares uploaded geometry among occurrences, reuses compatible image identities even when image tables differ, and refreshes only changed section descriptors. Deformers are occurrence-specific. The renderer compares skin palettes and morph weights before dispatching deformation.
3. Obtain `sulfur_graphics_scene_camera` from an effective Scene camera occurrence with `sulfur_graphics_scene_camera_prepare`, or supply explicit view and projection matrices and an FP64 origin. Scene cameras support perspective and orthographic projection. Camera orientation is resolved from the occurrence's forward and up directions. The renderer uses the same origin for geometry and lights.
4. Inside the application's existing frame, call `sulfur_graphics_scene_renderer_draw`. The renderer can prepare and draw an environment background when enabled. Then it draws opaque and masked sections before sorting blended sections across the scene by their view-space centers. Intersecting transparent surfaces and deformed sections whose centers change substantially may need application-specific handling. The renderer preserves target clip and transform state and leaves color clearing, overlays, frame submission, and presentation to the application.
5. Inspect counts and allocation diagnostics with `sulfur_graphics_scene_renderer_get_stats`. End any frames and release retained pane commands before calling `sulfur_graphics_scene_renderer_destroy`. `SULFUR_STATUS_RESOURCE_BUSY` indicates recorded frame references. The renderer owns meshes, texture retention, variants, deformers, generated environments, and the shadow atlas. An application-provided prepared environment is borrowed.

A nonzero `shadow_atlas_size` enables directional, point and spot shadow scheduling, packing, rendering and invalidation. A directional light uses one view fit to the draw camera or to tighter Scene bounds. Point shadows use six views. The renderer uses the existing static mesh caster path, including masked materials. Area light shadows and animated caster correction remain unsupported. Scoped lights are filtered for each recipient, and excess applicable lights return an error at the existing 64-light Graphics limit. Viewer fill and fallback lights are opt-in.

The FBX viewer, procedural forest, shared buildings, shared animation, mixed-coordinate scenes and planetary frames use this layer. The FBX viewer keeps orbit, zoom, clip and morph controls, its skeleton overlay and an explicitly requested fallback light. `shared_animation` demonstrates procedural meshes, traditional and PBR materials, a Scene camera, independent morph animation, and existing shadows in a native window. No format decoder or Window/UI dependency is required by the renderer. Direct Graphics and individual mesh draw APIs remain available.

### Release benchmark results

The existing lighting, FBX, OBJ, mesh and shadow benchmarks ran with two-thread lavapipe. `lighting_bench --scene` used 192 materials, 384 mesh/light pairs and 96 independent overrides. Initial Scene and material preparation took 0.469 ms. Per update, material edits took 0.105 ms, resolving 24 scoped light lists took 0.131 ms, cached queries took 0.126 μs, and environment setting edits took 0.077 μs. The median 24-draw frame took 2.372 ms. Scene state owned 707,408 bytes, the mesh and texture occupied 472 device bytes, and initial buffer uploads totalled 232 bytes in two buffer allocations. The property update loop left device upload bytes and active allocations unchanged. The environment occupied 72,192 bytes, with conversion, diffuse and specular stages measured at 4.643, 0.960 and 1.338 ms respectively.

`fbx_benchmark --shared-occurrences` compared the previous per-occurrence mesh draws with the common renderer. With 100,000 occurrences and 4,096 submitted, both paths uploaded 432 geometry bytes and 123,920 texture bytes, used 124,592 device bytes, and colored the same 16,384 pixels. Common preparation after Scene creation took 2.166 ms and reported 973,948 bytes of renderer-owned host scratch and state. On that run, CPU draw recording took 2.553 ms through the renderer and 2.731 ms through direct draws. Mean completed frame times were 128.990 and 143.307 ms respectively. The animated FBX gallery used two meshes and one deformer. Completed 128 × 128 frames averaged 0.560 ms with CPU deformation and 0.710 ms with Vulkan deformation. Synchronization averaged 0.002 ms and 0.066 ms respectively. Both modes resolved the unchanged lights once. These are software Vulkan measurements from one run.

The full Bazel suite passed 48 test targets, with four additional focused suites passing under AddressSanitizer and UndefinedBehaviorSanitizer. Offscreen integration tests verify material and lighting equations, shadowed pixels, native/imported equivalence, resource sharing, transparent draw order, and animated FBX output. Private Wayland runs verified eight native examples with Vulkan validation, and the appearance gallery received keyboard controls, resized, restored and closed cleanly.

## X3D XML documents and gallery

Link `//:sulfur_format_x3d` and include `<sulfur/format/x3d.h>`. Use
`sulfur_x3d_document_load_file` for XML files or `sulfur_x3d_document_load_memory`
for explicitly sized bytes and an optional source path or URL. The parser accepts
X3D 3.0–3.3 and 4.0 XML. It uses Expat with bounded source, parser and retained
memory, depth, node count, attributes per element, attribute length and values per typed field.
A zero X3D configuration limit
selects the default. X3D DOCTYPE declarations are accepted without fetching
DTDs. Internal DTD subsets and external entities are disabled.
[Web3D X3D XML encoding](https://www.web3d.org/standards/number/19776-1)

Use `sulfur_x3d_get_info`, `sulfur_x3d_get_metadata`, `sulfur_x3d_get_node` and
`sulfur_x3d_get_field` to inspect the document. Node IDs, child and sibling links,
and `sulfur_x3d_find_def` identify nodes within that document.
`SULFUR_X3D_NO_NODE` marks an absent link. A USE node stores its DEF node's ID.
Each node identifies a contiguous range of authored fields.
The document owns its strings, fields and other views until
`sulfur_x3d_document_destroy`. A load failure reports a diagnostic category, line,
column, element and field when available. Unrecognized nodes and raw fields stay
available for inspection, with counts in the document summary.

The typed field reader supports SFBool, SFInt32, SFFloat, SFDouble, SFString,
SFVec2f, SFVec3f, SFVec3d, SFVec4f, SFRotation, SFColor, SFColorRGBA, SFImage, MFInt32,
MFFloat, MFDouble, MFString, MFVec2f, MFVec3f, MFVec3d, MFColor, MFColorRGBA, SFTime and MFTime.
For numeric arrays, `count` is the number of tuples and `tuple_size` is the
number of components per tuple. Floating-point data uses a double array, with
single-precision types rounded to float. Use `sulfur_x3d_field_parse` and
`sulfur_x3d_field_destroy` for standalone values. Typed URL lists keep their authored
order. `sulfur_x3d_resolve_resource` passes the selected URL to an explicitly
configured `sulfur_asset_resolve_fn`. The application chooses how to interpret
relative URLs using the retained source location and releases returned resources
through their release callbacks.

### X3D Scene conversion

Link `//:sulfur_format_x3d_static_scene` and include
`<sulfur/format/x3d_static_scene.h>` to call `sulfur_x3d_document_convert`
on an existing parsed document. The returned model owns its generated geometry,
Scene asset, materials and camera descriptions independently of the XML document.
The converter bounds retained primitive geometry to 128 MiB and applies the
native Scene depth and occurrence limits. Borrow the asset with
`sulfur_x3d_get_scene`. Destroy the renderer and Scene instance before calling
`sulfur_x3d_destroy`. Use
`sulfur_x3d_get_scene_info` for the document title, background and conversion
diagnostics. The scene owns up to 512 distinct diagnostic locations and counts
repeated occurrences at each location. Entries include the source document,
effective resource URL when available, node, DEF, field, line, column and reason.
`dropped_diagnostic_count` reports occurrences outside the collection budget.
The existing unsupported and unresolved Inline counters remain available.
An unresolved resource can produce several diagnostic entries for its ordered
alternatives while counting once against the corresponding node or field.
`sulfur_x3d_get_viewpoint` maps a viewpoint index to its Scene occurrence.
`sulfur_x3d_select_viewpoint` selects a camera immediately. Use
`sulfur_x3d_select_viewpoint_at` with a viewport aspect ratio and monotonic
timestamp to apply authored transition preferences. Advance the transition with
`sulfur_scene_instance_advance_camera`, then call `sulfur_x3d_update_view` and
prepare the common Scene renderer for the updated pose.

- **WorldInfo** contributes the title. **Scene, Shape and Appearance** associate
  each supported Shape with a mesh and material while retaining its source node ID.
- **Group** preserves child order, inherited coordinates and visibility. **Group**
  and **Transform** retain the optional `bboxCenter` and `bboxSize` hints.
- **Transform** supports `translation`, `rotation`, `scale`, `center` and
  `scaleOrientation` in X3D composition order. Axis-angle rotations use the shared
  quaternion functions. Negative scale reflects geometry. A zero scale preserves
  the singular transform and hides its descendant geometry.
- **DEF/USE** shares native Scene definitions for Group, Transform, Shape and authored lights.
  Each occurrence inherits its shared definition and resolves its own parent
  transform. Box, Sphere, Cone and Cylinder share their geometry across Shapes
  with different appearances. Appearance and Material uses retain their source
  identities. Shared Material changes apply throughout the edited Scene instance.
- **Box, Sphere, Cone and Cylinder** use the native Math generators. Box supports
  `size`, Sphere supports `radius`, Cone supports `bottomRadius`, `height`,
  `side` and `bottom`, and Cylinder supports `radius`, `height`, `side`,
  `bottom` and `top`. All four support `solid`.
- **Material** supports `diffuseColor`, `ambientIntensity`, `specularColor`,
  `emissiveColor`, `shininess` and `transparency`. Colors are linear and shininess
  uses Sulfur's normalized traditional material parameter. Ambient response uses
  diffuse color scaled by material ambient intensity and the light's ambient
  contribution. An absent material uses the X3D unlit white appearance.
- **PhysicalMaterial** in X3D 4.0 supports linear `baseColor`, metallic,
  roughness, emission and transparency. The dielectric reflectance is 0.04.
  The converter retains `normalScale` and `occlusionStrength` for their
  respective texture maps. An untextured surface keeps its geometric normals
  and full indirect lighting response.
- **UnlitMaterial** in X3D 4.0 supports linear `emissiveColor` and transparency.
  It defaults to white and remains visible with the headlight disabled.
- **DirectionalLight, PointLight and SpotLight** convert to shared Scene light
  descriptions, with independent per-occurrence placement and scope. The
  directional default is parent-scoped. Point and spot lights default to global
  with radius 100 and constant polynomial coefficients `1 0 0`. A zero radius
  produces no direct or ambient contribution. Ambient intensity is independent
  of direct intensity for traditional materials. `NavigationInfo.headlight`
  remains enabled by default and follows the selected viewpoint alongside
  authored lights.
- **SpotLight** defaults to a beam half-angle of π/4 in X3D 3.0–3.3 and
  3π/16 in X3D 4.0, with a cutoff half-angle of π/2. A beam wider than the
  cutoff uses a hard edge. X3D 3.x restricts light intensity to [0, 1].
  X3D 4.0 accepts nonnegative intensity and associates the authored value
  with candela or lux for physical materials. Length units remain attached
  to the Scene. Attenuation coefficients use the document's local length unit.
  Authored angle fields convert to radians once.
- **Authored shadows** in X3D 4.0 support `shadows`, `shadowIntensity` and
  `Shape.castShadow` through the common Vulkan atlas. A visible Shape can
  block a scoped light's rays to in-scope receivers even if the caster
  lies outside that lighting scope. The gallery enables a 2048-pixel atlas
  when an active authored light requests visible shadows. The common
  atlas and light-count limits apply.
  [X3D 3.3 lighting](https://www.web3d.org/documents/specifications/19775-1/V3.3/Part01/components/lighting.html) ·
  [X3D 4.0 lighting](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/lighting.html)
- **Appearance** in X3D 4.0 supports `AUTO`, `OPAQUE`, `MASK` and `BLEND`,
  with a default `alphaCutoff` of 0.5. AUTO uses the effective material,
  geometry and texture alpha. `ColorRGBA` supplies the geometry alpha in place of material
  opacity. The coverage policy belongs to the Appearance and applies to both sides.
  **LineProperties** applies solid line widths within the Vulkan device's available
  range. Patterned lines fall back to solid lines with a diagnostic.
- **TwoSidedMaterial** supports the legacy front and back traditional properties.
  Set `separateBackColor` to use the independent back properties. In X3D 4.0,
  `Appearance.backMaterial` accepts a material of the same one-sided type as
  the front material, with matching texture references and mappings.
  Independent face materials use the same vertex and index buffers.
  Geometry with `solid='true'` culls back faces.
- **Viewpoint and OrthoViewpoint** support perspective minimum field of view,
  asymmetric orthographic bounds, clipping distances, `centerOfRotation`,
  `viewAll`, `jump` and retained offsets. **ViewpointGroup** controls selection
  eligibility in the group’s local bounds. The default camera is at (0, 0, 10)
  with a minimum field of view of π/4.
- **NavigationInfo** selects the preferred navigation modes, speed, avatar
  dimensions, visibility limit, headlight and transition. X3D 4.0 cameras can
  provide their own NavigationInfo. **Billboard**, **LOD** and **Collision**
  use the camera pose and Scene occurrences for facing, detail selection and
  static collision, including hidden proxy geometry.
- **Background and TextureBackground** support angular sky and ground
  gradients, alpha, ordered PNG and JPEG URL fallbacks, independent cube
  faces and shared ImageTexture and PixelTexture resources.
- **Fog and LocalFog** use Scene occurrence scope and fog-local distance with
  inherited scaling. **FogCoordinate** supplies normalized depths for
  explicit indexed, sequential and elevation-grid geometry. Extra depths are
  ignored and the last supplied depth fills any remaining vertices.
- **TimeSensor** produces typed native outputs on a shared scene clock.
  DEF/USE shares a sensor state, and composed Inline documents use the
  same timestamp as the root. Supported interpolator ROUTEs run through the
  typed Event connection queue.

| Explicit geometry | Static scene support |
| --- | --- |
| IndexedFaceSet | Convex and concave planar faces, independent normal, color and UV indices, per-face and per-corner attributes, crease-angle normals, bounding-box UVs, winding and solidity |
| TriangleSet, IndexedTriangleSet | Sequential and indexed triangles, vertex attributes, authored or generated normals, winding and solidity |
| TriangleStripSet, IndexedTriangleStripSet, TriangleFanSet, IndexedTriangleFanSet | Independent strips and fans, vertex attributes, authored or generated normals, winding and solidity |
| QuadSet, IndexedQuadSet | Planar quads, vertex or face colors and normals, UVs, winding and solidity |
| IndexedLineSet, LineSet, PointSet | Independent polylines and points, vertex colors, indexed per-polyline colors, emissive material colors and unlit white defaults |
| Arc2D, Circle2D, Polyline2D, Polypoint2D | Spatial lines and points in the local XY plane with standard emissive material semantics |
| ArcClose2D, Disk2D, Rectangle2D, TriangleSet2D | Spatial XY surfaces with +Z front faces, texture coordinates, lighting, and optional culling |
| Extrusion | Authored cross-sections and spines, per-ring scale and orientation, independent caps, concave triangulation, crease-angle normals, UVs, winding and solidity |
| NurbsCurve, NurbsCurve2D | Rational 3D curves rendered as spatial lines and 2D curves used as contour or sweep properties |
| NurbsPatchSurface, NurbsTextureCoordinate | Tensor-product surfaces with derivative normals, independent U/V tessellation, periodic seams, and independently parameterized textures |
| NurbsTrimmedSurface, Contour2D, ContourPolyline2D | Connected curved or polygonal contours with winding-based trimming and nested holes |
| NurbsSweptSurface, NurbsSwungSurface, NurbsSet | Open and closed sweeps, noncircular swung trajectories, and coordinated subdivisions on compatible patch boundaries |
| Coordinate, CoordinateDouble, Normal, Color, ColorRGBA, TextureCoordinate | Typed data and DEF/USE source identity. Color replaces material diffuse RGB. ColorRGBA also replaces material opacity. |

CoordinateDouble uses an FP64 origin in the Shape's parent coordinate system
and FP32 mesh offsets. Conversion rejects local offsets outside FP32 range or
distinct referenced positions that collapse to the same FP32 point. Meshes
use the shared builder's limits along with a 128 MiB retained geometry budget
per converted document and a 65,536-corner limit per polygon. The shared
triangulator requires planar simple polygons with distinct, noncollinear
corners. IndexedFaceSet accepts a repeated closing index when the closing
corner agrees with the opening corner's attribute indices.

Use `sulfur_x3d_get_binding` to map a parsed node ID or USE alias to its canonical
source node, Scene definition, mesh, Appearance source node, shared Material
index, geometry property source IDs and authored bounds hint where applicable.
`sulfur_x3d_get_explicit_mesh` accepts a geometry node ID or its USE alias and
returns a borrowed mesh valid until `sulfur_x3d_destroy`. Use
`sulfur_mesh_get_mappings` to read the retained source position, attribute and
face IDs. A DEF/USE geometry shares one mesh across its Shapes. Two geometry
nodes can use the same Coordinate node with different topology. Unavailable IDs are
`UINT32_MAX`. Runtime Scene material edits use
`sulfur_scene_instance_set_shared_material` and are local to that instance.
The `material` and `back_material` IDs refer to the Scene's shared material
table. `sulfur_scene_instance_set_occurrence_back_material` overrides one
occurrence's back material. Passing NULL restores its inherited association.
Native meshes can assign a section's back material with `has_back_material`
and `back_material`, or assign it through a Scene mesh's `back_material_slots`
and each Shape's local material bindings.

| Texture feature | Static scene support |
| --- | --- |
| ImageTexture | PNG and JPEG from data URIs or ordered relative and absolute URLs through the shared Asset resolver, `description`, `load`, and independent `repeatS` and `repeatT` |
| PixelTexture | Empty SFImage and intensity, intensity-alpha, RGB and RGBA pixels, bottom-origin coordinates and nearest filtering |
| TextureProperties | Per-axis repeat and clamp boundary modes for unbordered textures |
| TextureTransform | One per Appearance, with `center`, `rotation`, `scale`, `translation` and X3D 4.0 `mapping`. Supports DEF/USE, zero and negative scale, and document angle units. |
| Appearance.texture | Shared fallback for traditional diffuse, PBR base color and unlit emission. X3D 3.x uses component-dependent replacement or modulation. X3D 4.0 modulates and gives the corresponding dedicated material texture precedence. |
| Dedicated material textures | Diffuse, ambient, specular, shininess, emissive, base color, normal, metallic-roughness and occlusion. Roughness uses green, metallic uses blue, occlusion uses red, and shininess uses alpha. |
| Resource sharing | Shared decoded and uploaded images across DEF/USE and compatible meshes, including separate sampling settings and color or numerical views |

**Text and FontStyle** produce planar meshes in local XY with front normals
toward +Z. Text uses ordinary Scene depth testing, lighting, materials,
transparency, textures, and shadows. It defaults to double-sided. Its texture
coordinates use the first string's origin and one unit per nominal font height.
FontStyle supports family preference lists, the standard serif, sans-serif and
monospace families, installed named TrueType families, and plain, bold, italic
and bold-italic faces. The layout supports horizontal lines, vertical columns,
both advance directions, justification, baseline spacing, per-line `length`
and the block-wide `maxExtent`. Empty strings reserve their line position.
`sulfur_x3d_get_text` exposes the retained layout bounds and origin, and
`sulfur_x3d_get_font_language` exposes the authored language tag. DEF/USE
preserves Text geometry and FontStyle identity.
[X3D Text component](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/text.html)

`sulfur_x3d_get_material_texture(model, material_node, field)` returns the
canonical texture node ID and mapping name for a material node or USE alias.
`sulfur_x3d_get_binding` exposes a loaded texture's shared image index.
Unavailable IDs are `UINT32_MAX`. The converted model owns its images and retains
this metadata after the parsed document is destroyed. Release its Scene instances
and renderers before destroying the model. Relative URLs use the effective
location of the document that supplied the field value, including prototype
defaults and instance overrides. Failed alternatives remain visible as recovered
diagnostics when a later URL succeeds. An unavailable ImageTexture leaves the
surface untextured and counts as unsupported. X3D and glTF share PNG and JPEG
decoding and reuse equivalent immutable images within each import. Each texture
keeps its own sampling settings. X3D bounds acquisitions by the composition
transfer budget and limits each image to 4096 pixels per dimension and 32 MiB
decoded. By default, a composed scene retains up to 256 images and 128 MiB of
image resources. PNG decoding retains
numerical samples when gamma or chromaticities change the color representation.
[X3D Texturing](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/texturing.html) ·
[X3D 3.3 lighting](https://www.web3d.org/documents/specifications/19775-1/V3.3/Part01/components/lighting.html#LightingModel)

`ImageTexture.set_url` accepts `MFString` updates through ROUTE, IS, prototype
interfaces, and scripts. Applications take image jobs through
`sulfur_x3d_runtime_take_inline`, call `sulfur_x3d_inline_job_load` on a worker,
and complete them on the runtime thread. The current texture remains visible
while the worker tries URLs in authored order. Failure preserves the current
texture, an empty list clears it, and superseded jobs cannot publish. DEF/USE
shares replacements within an instance. Independent prototype and Scene
instances retain their own state. The Scene renderer updates texture and
material resources while retaining the mesh geometry.

TextureTransform applies `T × C × R × S × inverse(C)` to the authored UVs.
The texture sampler then flips V into image row order and applies per-axis
addressing. In X3D 4.0 the material map's name selects the coordinates and
transform independently. Empty and unmatched names select the first available
entry. An empty list uses the geometry's default coordinates or the identity
transform. The scene reports unmatched nonempty names as mapping fallbacks.
`sulfur_x3d_get_binding` exposes each Appearance's canonical TextureTransform
node ID. DEF/USE shares the descriptor, while different Appearances can
transform the same material and image independently.
[X3D texture mapping selection](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/shape.html#TextureMappingSpecifiedInMaterialNodes) ·
[X3D TextureTransform](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/texturing.html#TextureTransform)

Static `Inline` tries URL candidates in authored order and accepts the first
supported XML scene that can be parsed and converted. `load="false"` prevents
retrieval. Child documents keep their own DEF/USE namespace, unit declarations,
effective source URL, and version-specific defaults. Each Inline occurrence
inherits its parent transform. DEF/USE shares the Inline definition, and
independently authored Inline nodes have distinct child definitions. Compatible
occurrences share meshes, and images with the same effective URL share a decoded
resource. Scene node IDs record the source document index and node ID.
`sulfur_x3d_get_document_source` returns its effective location.
`sulfur_x3d_get_document_binding` reports its Scene resource indices and
the definition from its first authored instance.
Bounds hints are retained. Scene evaluates geometry bounds for rendering and
framing. Imported viewpoints are selectable in scene order. The initial view
comes from the main document or the standard default viewpoint. The main scene
supplies the initial background and navigation settings and the optional headlight.

In X3D 4.0, `Inline.global="false"` contains imported lights in that Inline
occurrence, including lights from nested scenes. With `global="true"`, the
authored light's scope and any enclosing Inline boundary still determine which
geometry receives it. X3D 3.x uses the authored light scope rules for that version.
Static conversion also prepares the Inline fields used by the Scene runtime.
Additional document encodings and visible bounding boxes remain
outside the supported conversion subset.
[X3D Networking and Inline](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/networking.html#Inline) ·
[X3D viewpoint selection](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/navigation.html)

Location-based X3D loads resolve relative references from the document that
supplied the URL, including Inline references supplied through a prototype.
Redirects change the effective base. Canonical identities are used for cycle
checks and dependency reuse. A custom `resolve_relative` callback remains
available for explicit resolution policy. It receives the containing source,
authored reference and byte limit and returns bytes with their canonical
requested and effective locations when available.
Inline and external prototype loads report missing, malformed and unsupported
candidates. A later successful XML candidate marks earlier failures as recovered.
Supported content elsewhere continues rendering.

The default composition budgets allow 16 Inline levels, 64 parsed documents,
256 external resolution attempts, 64 MiB of retrieved bytes, 100,000 parsed
nodes, 100,000 Scene definitions, 1,048,576 expanded occurrences, 128 MiB each
of retained parser data, retained images and generated geometry, and 30 seconds of
cooperative load time. Individual parser and decoder limits also apply. Override the aggregate
limits in `sulfur_x3d_config.composition` and provide a cancellation callback when
loading from a worker.

Static `ElevationGrid` uses the common Math grid and mesh builder. Samples
are row-major, with the first vertex at the local XZ origin, columns along +X,
and rows along +Z. Each cell is split from its first corner to the opposite
corner, including nonplanar cells. A dimension below two produces an empty
grid. Supplied normals and Color or ColorRGBA can be associated with vertices
or with whole cells. Both triangles in a cell retain its source identity.
Generated normals use the authored crease angle and winding. UVs span the
grid from (0, 0) to (1, 1) unless a TextureCoordinate supplies them.
DEF/USE, Inline, and different appearances reuse the existing Scene resources.
Height animation and GeoElevationGrid remain outside static conversion.
[X3D Geometry3D, ElevationGrid](https://www.web3d.org/documents/specifications/19775-1/V4.0/Part01/components/geometry3D.html#ElevationGrid)

Static `Extrusion` uses the native Math extrusion generator. The default profile
and spine produce a 2 × 1 × 2 solid with bounds from (−1, 0, −1) to (1, 1, 1).
`scale` and `orientation` accept one value for the entire spine or one per
point. Excess values are ignored and incomplete arrays are diagnosed. Angular
units apply to orientation and `creaseAngle`. `ccw` sets winding and `solid`
controls back-face culling. `convex` is a hint. Caps use the same general
triangulator for convex and concave profiles. Large spine coordinates use
FP64 Scene placement with local FP32 vertices. Extrusion uses the composition
geometry budget and shares mesh resources through DEF/USE and Inline. Runtime
geometry updates remain unsupported.
[X3D Geometry3D, Extrusion](https://www.web3d.org/documents/specifications/19775-1/V4.0/Part01/components/geometry3D.html#Extrusion)

The static NURBS adapter reads controls in U-fast order and converts weighted
X3D projective control coordinates to the Euclidean inputs used by Math.
Missing or invalid weight vectors use unit weights. Missing or invalid knots
use uniform knots, clamped for open geometry and periodic when a closed axis
has matching limiting controls and admissible seam weights. A supplied valid
knot vector defines the active domain. Positive tessellation hints request
that number of subdivisions, zero requests twice the control count, and a
negative hint multiplies the control count by its absolute value. There is a
limit of 2,048 subdivisions per X3D axis. `NurbsTextureCoordinate` maps the
normalized host domain into its independent knot domains. Ordinary
`TextureCoordinate` can supply four corners in U-fast order. Diagnostics
identify unsupported texture associations, scripted updates, and animation.
Materials, textures, lighting, shadows, DEF/USE, and Inline use the common
Scene path. [X3D NURBS component](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/nurbs.html)

Advanced TextureProperties, multiple UV streams, MultiTexture,
MultiTextureTransform, generated texture coordinates and texture animation
remain unsupported. X3D environmental illumination nodes, EXPLORE navigation,
unsupported interactive sensors, and unsupported Script bindings retain partial-support diagnostics.
The earlier experimental `sulfur_x3d_load_file` and
`sulfur_x3d_load_memory` entry points remain available separately in the same
target. [X3D Grouping component](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/grouping.html) ·
[X3D Shape component](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/shape.html) ·
[X3D Geometry3D component](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/geometry3D.html) ·
[X3D Rendering component](https://www.web3d.org/documents/specifications/19775-1/V4.0/Part01/components/rendering.html) ·
[X3D Lighting component](https://www.web3d.org/documents/specifications/19775-1/V4.0/Part01/components/lighting.html) ·
[X3D Navigation component](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/navigation.html)

### Scene cameras, navigation and atmosphere

Scene owns the viewpoint, navigation, background and fog stacks per instance.
`sulfur_scene_instance_bind` pushes or removes a binding, and
`sulfur_scene_instance_binding` returns the active occurrence and bind time.
The X3D converter sets initial viewpoint, navigation, background and fog
bindings from the main document. Binding a viewpoint activates its dedicated
NavigationInfo and unbinding it restores the preceding applicable navigation.
Imported bindables remain available for explicit selection.

`sulfur_scene_instance_camera_pose` resolves the authored camera and the
instance’s offset in FP64. `sulfur_scene_camera_frame` fits world-space bounds
and sets the rotation center. `sulfur_graphics_scene_camera_prepare` fits
asymmetric orthographic bounds to the viewport by expanding the shorter
dimension. `sulfur_graphics_scene_camera_ray` maps viewport coordinates to a
world-space ray for the common Scene picking API.

Pass input-independent motion to `sulfur_scene_camera_navigate` and write its
result back with `sulfur_scene_instance_set_camera_pose`. EXAMINE orbits, pans
and zooms. FLY moves freely subject to collision. WALK follows walkable static
triangle surfaces with the configured avatar eye height and step height.
Collision tests are sampled rays through the avatar envelope and use actual
triangles after a bounds check. Thin gaps between samples, dynamic geometry,
and complex stair or slope interactions have limited support. LOOKAT uses
`sulfur_scene_camera_focus` to pick and frame an occurrence. NONE disables
ordinary motion. ANY lets the application choose an available mode.
`sulfur_scene_instance_evaluate_camera` updates Billboards and LOD occurrences
before rendering. An LOD without ranges uses its first level.

`sulfur_environment_backdrop` accepts angular stops and independently sized
RGBA faces. Vulkan prepares a radiance cube and blends its alpha over the
target. Background-only resources skip diffuse, specular and BRDF
preprocessing and leave material lighting unchanged. The active background
rotates with its occurrence and ignores translation. Scene resolves scoped
`sulfur_fog` per recipient, and the material shader applies linear or
exponential fog to shaded RGB. Background output and material alpha remain
independent. [X3D environmental effects](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/environmentalEffects.html)

The `--camera-x3d` mode of `//benchmarks:mesh_benchmark` reports camera,
navigation, collision, renderer preparation, background memory and fog
frame timings. It checks that steady camera motion reuses the uploaded meshes.

### TimeSensor playback

Link `//:sulfur_animation` and include `<sulfur/animation.h>`. This interface
runs headlessly. Call `sulfur_time_sensors_prepare` to get the number of unique
sensor definitions on a Scene instance. Step that instance with monotonic
FP64 absolute seconds using `sulfur_time_sensors_step`. For X3D the epoch is
1970-01-01 UTC. The gallery pairs wall-clock time at startup with monotonic
elapsed time. A caller can provide deterministic timestamps.

`sulfur_time_sensor_find` maps an occurrence, including a USE occurrence, to
a sensor index. `sulfur_time_sensor_get` returns the current inputs, description,
phase, elapsed time and source identity. After the first step, `sulfur_time_sensor_set` applies one
input at the last simulation timestamp and reports whether it was accepted.
Step and set take an optional synchronous callback for the typed outputs
`SULFUR_TIME_FRACTION`, `SULFUR_TIME_ABSOLUTE`, `SULFUR_TIME_CYCLE`,
`SULFUR_TIME_ELAPSED`, `SULFUR_TIME_IS_ACTIVE` and
`SULFUR_TIME_IS_PAUSED`. Outputs are timestamp-ordered within a step. Callbacks
can inspect state and should leave stepping, resetting and destruction to
their caller.

Exact cycle boundaries emit fraction 1. Pauses freeze elapsed time and phase.
Disabling or stopping an active sensor publishes its final sample before
deactivation. The sampler caps catch-up at eight cycle boundaries per sensor
per uninterrupted segment, retaining the newest boundary. The instance
supports up to 1,024 distinct sensors. `sulfur_time_sensors_deadline` returns
an absolute timestamp for a single application timer, or infinity when
idle. Reset or destruction releases playback state. [X3D Time component](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/time.html)

### X3D Sound and AudioClip

X3D conversion turns each `Sound` into a Scene node and its `AudioClip` source
into a time-dependent child, so Sound plays through Audio while Scene and Audio
stay independent of each other. `//:sulfur_format_x3d_static_scene` links
`//:sulfur_scene_audio`, and `libsulfur-format-x3d` requires
`libsulfur-scene-audio` and `libsulfur-audio`.

Conversion fetches the AudioClip `url` candidates in order and decodes the
first one any `sulfur_format_audio_codecs` codec recognizes, such as WAV or a
Standard MIDI File. The clip is stored as one mono 16-bit channel at its own
sample rate, because a Sound is a point source. Low-frequency channels are left
out of the mix unless the source has nothing else. A clip longer than 30
seconds whose length the codec reports is kept encoded and streamed instead:
each playing Sound occurrence decodes it as it plays, mixes it down to mono
the same way and keeps two seconds queued ahead, so a long soundtrack costs
its file size rather than its decoded size. Sources are limited to 16 MiB,
and decoded clips and kept encoded clips to 64 MiB per document. A failed
candidate is a
recovered diagnostic when a later one decodes, and an unsupported diagnostic
when none does. `load` FALSE skips the fetch.

Sound `location`, `direction`, `intensity`, `spatialize` and the four
ellipsoid ranges become a `sulfur_scene_audio_emitter`. `enabled` FALSE plays
the Sound silently, and AudioClip `gain` scales `intensity`. Intensity outside
0 to 1, minimum ranges above their maximum and a pitch that is not positive are
corrected and reported. When a runtime scope has more speaker voices than it
can render, it selects active voices by descending priority. At equal
priorities greater than 0.5, the newest start time wins. Other ties use
intensity at the primary listener, including distance attenuation.
A `MovieTexture` used as a sound source uses the same timed playback path.
It can play media that the Audio codecs can decode, including the AAC
soundtrack of an MP4. Video texture rendering is tracked separately.

AudioClip `startTime`, `stopTime`, `pauseTime`, `resumeTime`, `loop` and
`enabled` follow the TimeSensor rules above with a cycle interval of the clip
duration divided by `pitch`. A looping clip whose start time has passed starts
when the runtime first steps, as the Snowman example's music does.

`sulfur_x3d_runtime_enable_audio` connects a runtime to a
`sulfur_audio_renderer`. `sulfur_x3d_audio_config` names the renderer, its
sample rate, the X3D time that is renderer frame 0, and the most Sound
occurrences to play, 64 when zero. Each step then starts, pauses, resumes and
stops one sound per Sound occurrence as its AudioClip changes state, moves each
emitter with its occurrence and places the listener at the bound viewpoint.
Occurrences beyond the limit stay silent and produce one runtime diagnostic.
Priority selection applies within each runtime scope. A voice evicted because
of capacity starts again if it is selected later. Render on the thread that
steps the runtime, or serialize the two operations.

ROUTEs, Scripts and `sulfur_x3d_runtime_send` reach AudioClip `startTime`,
`stopTime`, `pauseTime`, `resumeTime`, `loop`, `enabled`, `pitch` and `gain`,
and Sound `location`, `direction`, `intensity`, `enabled` and the four ranges.
A new pitch takes effect at the audio frame of the event: the playing sound
changes speed and the clip's cycle keeps its position. Values the rules above reject are ignored.
AudioClip sends `duration_changed` with the decoded length, or -1 when nothing
decoded, on the first step, and `isActive`, `isPaused` and `elapsedTime` as it
plays. A Sound under an animated Transform, such as one driven by an
interpolator, moves with it on every step.

### X3D 4 audio graphs

`AudioDestination` connects its sources to the renderer supplied in
`sulfur_x3d_audio_config`. Match an authored `mediaDeviceID` with
`destination_device_id`. The renderer supplies the output layout and handles
speaker channel mapping. Its channel count and the destination's active state
are available to ROUTEs. Sulfur reports a device mismatch, an incompatible
channel count, or a request for discrete channel routing.

`BufferAudioSource` plays inline planar samples or buffers decoded through the
shared Audio codecs. It preserves source channels and supports detune,
forward and reverse playback, and authored loop points in seconds. Zero
playback rate emits silence and holds the playhead. A live `buffer` or `url`
change decodes a replacement before swapping it into the running instance.
Replacement starts the new source from the beginning, or the end at a
negative playback rate. Source and destination gain factors are nonnegative.
Buffer duration, frame count, and channel count are available to ROUTEs.
`OscillatorSource` uses the native Audio graph with the built-in or custom
harmonics supplied by `PeriodicWave`. `MicrophoneSource` receives a started
capture stream from the host's optional `capture` callback and outputs silence
during underflow. The host owns the stream, renderer, and destination ID, and
keeps them valid until the runtime is destroyed. Supply a separate capture
stream for each source that needs an independent read cursor.

`SpatialSound` uses shared distance and cone attenuation for both native and
imported audio. `ListenerPointSource` uses its Scene position and orientation
or tracks the active viewpoint. Register an additional authored listener with
`sulfur_x3d_runtime_add_audio_listener` after enabling audio and before the
first step. Each additional listener uses a dedicated host renderer at the
same sample rate. Call `sulfur_x3d_runtime_render_audio` with equal-length
buffers in renderer registration order, starting with the primary renderer.
The primary renders from the first unassigned active listener or the active
viewpoint. An inactive additional listener renders silence. Renderers share
source reads and apply their own listener pose and gain. `dopplerEnabled` on
a listener or a spatial emitter uses the native motion effect. HRTF playback
uses the host's binaural renderer. Authored interaural distance is still
reported as unsupported.

#### Sound component coverage

The following describes the XML loader and runtime against X3D 4.0 Sound
§16.5 and Shape §12.4.1. It is a coverage audit, with remaining gaps called out
below.

| Nodes | Runtime coverage |
| --- | --- |
| `AudioClip`, `MovieTexture`, `Sound` | Codec-backed audio, timed control, panning, attenuation, and priority selection under voice limits. Long clips stream from encoded media. Live URL replacement uses the document resolver. |
| `AudioDestination`, `BufferAudioSource` | Speaker output and in-memory or codec-backed samples, including signed rates, detune, loop regions and live buffer or URL replacement. Optional URL refresh and discrete speaker destinations remain open. |
| `SpatialSound`, `ListenerPointSource` | Shared distance and cone models, a host-provided HRTF renderer, separate authored listener outputs, and Doppler. Explicit interaural distance remains open. |
| `OscillatorSource`, `PeriodicWave`, `MicrophoneSource` | Built-in and authored waveforms, live `periodicWave` reassignment, source timing, oscillator frequency and detune, and host capture. Live capture-device replacement remains open. |
| `ChannelMerger`, `ChannelSplitter`, `ChannelSelector` | Native channel ports, zero-based selection, and ordered splitter outputs connected to downstream nodes with `DEF` and `USE`. The merger uses one mono input per channel. The splitter uses discrete output ports. |
| `Gain`, `Delay`, `BiquadFilter` | Signed linear gain, bounded fractional delays in seconds, and eight biquad types with native frequency, detune, Q and filter gain. `BiquadFilter.gain` is in decibels. `maxDelayTime` sets graph capacity at construction. |
| `Convolver`, `DynamicsCompressor`, `WaveShaper` | Inline mono impulse responses and host-supplied mono, stereo, or true-stereo impulses through `sulfur_x3d_runtime_set_convolver_impulse`. Native compressor parameters and reduction events. Curve interpolation with NONE, 2X and 4X oversampling. Impulse and curve replacement through ROUTEs and authored tail-time control remain open. |
| `Analyser` | Native pass-through and time-domain or decibel spectrum reads through `sulfur_x3d_runtime_analyser_data`. FFT size is a power of two from 32 through 32768. |
| `StreamAudioSource`, `StreamAudioDestination` | Host-supplied streams resolved by `streamIdentifier`. The host calls `sulfur_x3d_runtime_render_streams` to fill the writable part of each destination, up to the requested number of frames. The host owns stream lifetimes and creates or authorizes the underlying media connection. Changing `streamIdentifier` rebinds the source or destination through the host resolver on the next audio update. Implicit WebRTC negotiation remains open. |
| `AcousticProperties` | Appearance coefficients drive direct occlusion, a broadband early reflection from the strongest first-order ray bin, and an Eyring late reverb based on measured scene surfaces and volume. The early reflection is rendered at the center. Directional reflections, directional refraction, and room-specific reverberation remain open. |

The runtime uses Scene time-dependent nodes for playback and processor
start, stop, pause and resume events. Disabled or paused processors pass
audio through. ROUTEs can change processor parameters, select channels and
edit acoustic coefficients. Native parameter events use the X3D audio-frame
clock. Processor graphs take live `children` edits and support feedback paths
through `Delay`. Rebuilding an affected scope resets graph processing history.
Full per-instance channel count events remain open. The gaps above prevent a claim of complete Sound
component conformance.

### X3D Interpolators

The shared CPU Animation library samples scalar and Cartesian position keys,
quaternion SLERP and SQUAD, HSV colors, coordinate arrays, spherical normals,
Hermite splines, and ease curves. Create a sampler with
`sulfur_animation_interpolator_create`, query the number of output floats with
`sulfur_animation_interpolator_output_size`, and pass reusable output storage
to `sulfur_animation_interpolator_sample`. Creation copies the flattened input
tuples, with rotations in quaternion XYZW order. Destroy the sampler when
finished. Large coordinate and normal arrays use the native Scheduler.

The X3D converter exposes all twelve standard interpolators, EaseInEaseOut,
and the three NURBS interpolators. Look up a node using
`sulfur_x3d_find_interpolator` with its document and source node IDs. DEF and
USE resolve to the same index, including within an Inline document. Query the
authored type and field names with `sulfur_x3d_get_interpolator`. Pass an
SFFloat in the first component of `sulfur_x3d_interpolator_sample`, or both
components for a NurbsSurfaceInterpolator. The result contains complete typed
tuples, the input fraction, and the supplied timestamp. The surface can also
emit `normal_changed` alongside `position_changed`. Result arrays borrow
instance storage through the next sample, successful replacement, reset, or
destruction. Before the first input, the getter returns the first keyed value
or a field-type default. Empty key arrays produce no events.

Supply complete replacement fields with `sulfur_x3d_interpolator_replace`.
Values use the authored node's tuple format and rotations use axis-angle in
the document's angle unit. `sulfur_x3d_interpolator_replace_nurbs` copies a
common Math NURBS description. For a curve, leave the V axis empty. Control
points in native NURBS replacements are Euclidean. Successful edits affect
one Scene instance and failed edits preserve the previous data and result.
Scene reset restores the authored interpolator data.

Sampling clamps keyed data at the endpoints and selects the rightmost value
at duplicate interior keys. EaseInEaseOut returns the eased progress within
the selected key interval. NURBS inputs are directly expressed in knot
coordinates and clamp at the active knot boundaries. NURBS orientation
rotates +Z onto the curve tangent. A singular surface can still produce a
position, with no normal event. HSV traverses the positive hue direction for
complementary colors and borrows the chromatic hue when an endpoint is gray.
For an exact antipodal normal pair, the sampler chooses an arc using the
least-aligned Cartesian axis. Spline tangents follow the published nonuniform
key weights, which can yield different one-sided speeds at a key. The shared
sampler caps input at 65,536 keys, 4,194,304 tuples in the key data, and
1,048,576 tuples per output. The composed X3D model supports 1,024 interpolators
and budgets 64 MiB for authored interpolation data, with separate 64 MiB
budgets for retained instance edits and output buffers.
[X3D Interpolation](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/interpolators.html) ·
[X3D NURBS](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/nurbs.html)

Run the large coordinate-array workload with
`bazel run -c opt //benchmarks:mesh_benchmark -- --interpolation`.

### X3D ROUTE playback

`sulfur_x3d_get_route` reports typed, resolved declarations with document,
scope, and source location. Invalid declarations, such as missing DEFs,
wrong access directions or mismatched field types, do not stop valid
connections. Applicable inputOutput fields accept canonical names and
directional aliases. Duplicate pairs share one connection. Separate Inline
instances keep separate event state even when they share downloaded bytes;
a USE of the same Inline shares its definition.

Create one `sulfur_x3d_runtime` per Scene instance on the application event
thread. Call `sulfur_x3d_runtime_step` with FP64 simulation seconds and the
viewport aspect before rendering. It steps TimeSensors, dispatches cascades
through Sulfur Event, and evaluates Scene changes. A deterministic application
can also send a typed value to a compiled input with
`sulfur_x3d_runtime_send` at the current simulation time. Optional route
tracing retains the latest timestamp, first four components, result, and
delivery count for each declaration. Destroy the runtime before resetting or
destroying its borrowed Scene instance or model.

| Runtime nodes | Routed fields |
| --- | --- |
| TimeSensor | Time inputs, enable and loop controls, and all six outputs |
| Interpolators | set_fraction, key and keyValue for key-based interpolators, and typed outputs |
| Transform | translation, rotation, scale, center, scaleOrientation |
| Material and PhysicalMaterial | diffuse, base and emissive color, transparency, shininess, metallic, roughness as applicable |
| Directional, point and spot lights | color, intensity, on, direction and location as applicable |
| TextureTransform | center, translation, rotation, scale |
| Viewpoints and bindable atmosphere | set_bind, isBound and bindTime, plus Viewpoint position, orientation and perspective fieldOfView |
| NavigationInfo, Background, TextureBackground and Fog | navigation speed, avatar size, transition duration, headlight, visibility limit, background transparency and compatible sky and ground gradient edits, fog type, color and range, and LocalFog enabled |
| Group, Transform, Collision, Billboard, Switch and LOD | addChildren, removeChildren, set_children and children_changed |
| Switch | whichChoice |
| Inline | load, url, and X3D 4.0 autoRefresh and autoRefreshTimeLimit |
| Local prototypes | Typed interface inputs and outputs, IS/connect, internal ROUTEs and runtime behavior of the connected nodes |
| External prototypes | Selected library declaration, inherited defaults, compatible interface subset, and local prototype runtime behavior |
| HAnim skeletal structure | Humanoids, joint transforms, rigid segment geometry, sites and viewpoints, and typed joint animation |
| HAnim skin and displacements | Binding transforms and arrays, weighted skinning, signed joint and segment displacements, and typed displacer edits |
| HAnimMotion | Ordered channels, typed playback controls, frame timing events, multiple authored motions, and a live inspector |
| TouchSensor | enabled, description, isOver, isActive, touchTime and hit position, normal and texture coordinates |
| PlaneSensor, CylinderSensor and SphereSensor | enabled, description, autoOffset, offset, motion constraints, isOver, isActive, trackPoint and translation or rotation |
| KeySensor and StringSensor | enabled, description, action and character events, modifiers, text entry and completion, deletionAllowed and isActive |
| ProximitySensor, VisibilitySensor and TransformSensor | enabled, description, center, size, isActive, enterTime, exitTime and applicable local pose outputs, plus TransformSensor.targetObject |
| Collision | enabled, isActive and collideTime from navigation contact |
| BooleanFilter, TimeTrigger, BooleanTrigger, IntegerTrigger and IntegerSequencer | boolean filtering, timestamp and integer triggers, discrete fraction sampling and manual stepping |
| Indexed mesh attributes | Coordinate.point and Normal.vector using the authored cardinality and vertex mapping |
| Generated geometry | ElevationGrid.set_height, Extrusion cross-section, spine, scale and orientation inputs, and Coordinate.point updates on NURBS patches |

Attribute updates retain topology, refresh bounds and generated normal
domains, and write only the affected renderer's vertex stream. Texture
transforms and material edits reuse existing textures. Topology-changing
array edits, Extrusion and ElevationGrid input events, runtime interpolator
key edits through ROUTE and Script are outside
this runtime subset. TransformSensor accepts an SFNode reference to a placed grouping
or shape through targetObject. Grouping fields accept MFNode values in the target's
document scope. Use `sulfur_x3d_runtime_send_nodes` with source node IDs and scope IDs.
Adding an existing child and removing an absent child have no effect. Replacing a
collection preserves the order supplied, including the slots used by Switch and LOD.
Scene validation rejects cycles and excessive depth or expansion before publishing.
Children shared through DEF/USE update together, and removing a relationship leaves
the referenced definition available for future use. A rejected input is recorded
when tracing is enabled. The composed model allows 4,096
ROUTE declarations and 65,536 affected definition references. Each runtime
owns an 8,192-entry event queue, a 64 MiB connected payload budget, and up
to 8,192 deliveries per cascade. [X3D Concepts](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/concepts.html#ExecutionModel)

Run the bounded CPU cascade benchmark with
`bazel run -c opt //benchmarks:mesh_benchmark -- --event-cascade`.

### Runtime Inline loading

Scene document hosts can take deferred loads with `sulfur_scene_document_runtime_take_load` and submit them with `sulfur_scene_document_load_submit` or `sulfur_scene_document_load_submit_notify`. Poll the load or query `sulfur_scene_document_runtime_get_state` for evaluation and load deadlines and script and audio capabilities. Publish completed loads with `sulfur_scene_document_runtime_complete_load` on the Runtime owner thread, then destroy the load handle. Completion callbacks run on the Scheduler worker thread. A blocking native join waits for both the job and its completion callback.

Use `sulfur_x3d_runtime_send` for the scalar Inline fields and
`sulfur_x3d_runtime_send_strings` for URL lists. An application checks
`sulfur_x3d_runtime_inline_deadline`, takes a job on the Scene owner thread with
`sulfur_x3d_runtime_take_inline`, and gives it to a worker to call
`sulfur_x3d_inline_job_load` with the document configuration.
After the worker returns, pass the result back to the Scene owner thread through
`sulfur_x3d_runtime_complete_inline` and release the caller's job reference with
`sulfur_x3d_inline_job_destroy`. The application can cancel a job with
`sulfur_x3d_inline_job_cancel`. Changing load or URL or destroying the runtime
also cancels superseded jobs.

Loading uses the containing document's effective source URL. URL changes
remove the previous content and try the new list in order. Automatic refresh
tries the current URL first and leaves the current content visible until a
successful replacement. Setting load to false removes the imported hierarchy.
The imported content uses independent namespace IDs and its typed ROUTEs run
on the same Scene instance. Nested Inline nodes can also schedule jobs. Scene
limits, active ancestry checks and cumulative composition budgets bound the
work. Imported CPU resource storage is retained until the Scene instance is
destroyed. GPU mesh resources retire after their final use.

### X3D IMPORT and EXPORT

`EXPORT localDEF` exposes one local DEF by name. `IMPORT inlineDEF` resolves
that name against the named Inline instance. Both accept an optional `AS`
alias. The importer accepts the legacy `exportedDEF` spelling as well as
`importedDEF`. An import preserves the original node identity and can
participate in typed ROUTEs in either direction. Imported names cannot be
instantiated with USE or re-exported.

Use `sulfur_x3d_runtime_get_name` and `sulfur_x3d_runtime_route` to inspect
resolution after the runtime is created. A route can remain pending while
an Inline is unloaded or loading. When a replacement loads, Sulfur resolves
its exports and validates the requested fields before connecting the route.
Unloading disconnects the affected routes. The XML inspector shows these
states in gallery entries 132 and 133.

### X3D local prototypes

`ProtoDeclare` retains a typed interface and a body template. Each
`ProtoInstance` applies its `fieldValue` overrides before Scene conversion.
The first body node determines valid placement, including material and
geometry positions. Later body nodes retain their behavior and ROUTEs while
their geometry stays hidden. DEF/USE within each instance uses a private
namespace. USE of the instance shares its state and identical immutable
primitives can share a mesh across instances.

`IS/connect` applies scalar and node-valued initialization and connects
runtime input and output fields through typed Event endpoints. Runtime support
follows the connected node's field support. For example, Text.string can be
initialized through a prototype field and has no runtime event implementation.
The gallery loads entries 134–136 from the Web3D prototype archive. The Art
Deco Prototypes Excerpt supplies material definitions to other scenes.

### X3D external prototypes

`ExternProtoDeclare` gives a local name to a prototype from another X3D
document. Sulfur tries the MFString URLs in order. A fragment selects a
prototype by name, and a URL without a fragment selects the document's first
local prototype. An external declaration can expose a subset of the
implementation's fields with matching types and access. The instance inherits
the implementation defaults and applies its own `fieldValue` overrides.

The loader expands the selected implementation through the local prototype
pipeline. Its resources resolve from the defining document's effective URL,
including after redirects. Unrelated root content in the library stays
outside the scene. Referenced libraries are reused within a single load.
Nested Inline and prototype dependencies share composition limits for
requests, bytes, documents, depth and expansion. The gallery resolves them
on its existing cancellable worker and publishes the scene after conversion.
Unresolved declarations retain diagnostics while other scene content renders.

Gallery entries 137–140 demonstrate Art Deco materials, Heads Up Display,
Material Modulator and View Frustum. Anchor children render and hyperlink
navigation remains unsupported. Script-dependent animation and geometry
retain their diagnostics, including the generated portion of View Frustum.

### X3D HAnim skeletal structure

`HAnimHumanoid` places the skeleton and its own viewpoint sites in the scene.
The `joints`, `segments`, and `sites` collections refer to authored objects
with existing placements. Each `HAnimJoint` uses a Scene joint definition
and shares the `Transform` pivot, rotation, translation, and oriented scale
semantics. Segment geometry and attachment-site viewpoints follow the joint
hierarchy. Applications can inspect names, articulation levels, joint limits,
segment coordinates, mass, and inertia through the parsed document. The
converter preserves explicit bounding hints. Joint limits and segment mass
properties are available for application use.

Typed ROUTEs and direct runtime events update joint transforms and grouping
children. TimeSensor and interpolator animation uses the standard X3D Event
pipeline. The gallery loads the three Diamond Man templates, the illustrated
LOA 3 reference, and the animated medical skeleton from Web3D. The gallery
skips invalid interpolator tracks with diagnostics so that the model and
valid tracks remain available.
[X3D HAnim component](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/hanim.html) ·
[Web3D HAnim archive](https://www.web3d.org/x3d/content/examples/HumanoidAnimation/)

### X3D HAnim support levels

| Component level | Sulfur coverage |
| --- | --- |
| 1 | Humanoid skeletons, transformed joints, rigid segments and sites, and HAnimDisplacer |
| 2 | Level 1 features plus indexed skin meshes, binding coordinates and normals, and weighted joint deformation |
| 3 | Level 2 features plus frame-based HAnimMotion and per-humanoid motion activation |

Skinning retains source coordinate and normal IDs across triangulation and
texture seams. It blends normalized joint influences without a per-vertex
weight count cap. Segment displacements apply in segment space. Joint
displacements transform from the current joint space and apply after skinning.
The CPU and Vulkan paths use the same skin and morph data, including runtime
edits to displacer `weight`, `coordIndex`, and `displacements`. The Scene
renderer uses deformed geometry for shadow casters. Picking and the Animation
bounds queries use CPU deformation.

HAnimMotion uses frame-major values and joint names from the authored
humanoid. Motion rotations are in degrees and compose in channel order.
`motionsEnabled` and `channelsEnabled` default to true for omitted entries.
The shared simulation clock advances discrete frames and timestamps cycle,
elapsed-time, and frame notifications. Authored ROUTEs can animate the same
scene alongside motion playback. Where both write the same joint property,
the later write at that timestamp takes effect. Press **I** to see playback
state in the gallery. Annex D exercises HAnimMotion, and the three BVH and
Pirouette gallery entries exercise the interpolator-based skeletal path.

Coverage is partial at all three levels. The gallery diagnoses unsupported
Script and bounding-box visualization. Skin binding and motion associations
are authored at import. Runtime activation, sampling controls, and displacer
payload edits are supported. X3D 4.1 example documents can use the supported
4.0 nodes, and draft-only nodes remain unsupported.
[ISO/IEC 19774-2:2019 motion objects](https://www.web3d.org/documents/specifications/19774-2/V2.0/MotionDataAnimation/MotionNodes.html)

### Scene picking and interactive sensors

Compute a camera ray with `sulfur_scene_camera_pointer_ray` using the
effective camera pose and rendering viewport. Supply pointer coordinates
and viewport offsets in the same units, such as logical window coordinates
through Sulfur Input. Use `sulfur_scene_instance_pick` on the evaluated
Scene. A capacity of one returns the nearest triangle. Larger buffers
return hits in increasing distance order, including occurrence, definition,
mesh, section, triangle, world position and normal, barycentric weights,
and interpolated UVs when present. The ray begins at the near plane and
the query distance is in world units. Scene uses evaluated visibility,
transforms and mesh revisions. Callers with skin or morph deformation can
supply CPU-deformed positions and normals through the pick callback. `sulfur_scene_instance_intersect` returns the same hits for a
world-space ray without culling back faces, with each normal as wound, for
physical queries such as acoustics.
Large nearest-hit queries over static geometry use the native Scheduler.
Use `--scene-pick` on the existing mesh benchmark to measure this path.

The Scene drag and region functions are reusable without Formats, Windowing
or Graphics. Drag state is caller-owned and stores the activation frame.
Region clipping reports the entry and exit fractions of a segment in a
region's local space. Region visibility tests the transformed volume against
the effective camera frustum.

Create one X3D runtime per Scene instance. After the host grants its
viewport focus or capture, forward pointer events with
`sulfur_x3d_runtime_pointer` and normalized Sulfur Input events with
`sulfur_x3d_runtime_key_input`. Pass the mapped X3D action key separately.
Cancel input on focus loss, device removal, scene replacement or close.
Pointing sensors use the nearest eligible triangle and the lowest enabled
group level. Sensors tied at that level activate together, and a captured
drag can continue past the viewport. KeySensor and StringSensor share one
keyboard owner per runtime. StringSensor consumes committed text and
retains up to 4,096 UTF-8 bytes. Sensor state and recent typed outputs are
available independently of ROUTE tracing.
[X3D pointing sensors](https://www.web3d.org/documents/specifications/19775-1/V4.0/Part01/components/pointingDeviceSensor.html) ·
[X3D keyboard sensors](https://www.web3d.org/documents/specifications/19775-1/V4.0/Part01/components/keyDeviceSensor.html)

An Anchor is a pointing sensor for its own children. Pressing and releasing
the pointer over its geometry activates it, and a sensor nested deeper in the
Anchor's children takes the press first. The runtime does not navigate on its
own: `sulfur_x3d_runtime_take_anchor` returns the latest activation once, with
the Anchor's node, `description`, `url` candidates in order, `parameter`
strings, the source document URL for resolving relative candidates, and the
timestamp. The strings stay valid until the model is destroyed. The host
decides how to follow the link, such as replacing the scene or opening a
browser. [X3D Anchor](https://www.web3d.org/documents/specifications/19775-1/V4.0/Part01/components/networking.html#Anchor)

Step the runtime after camera or Scene changes to evaluate environmental
sensors. ProximitySensor and TransformSensor interpolate boundary times
between sampled local poses. VisibilitySensor uses frustum intersection,
including regions without geometry. Forward the occurrence returned by
`sulfur_scene_camera_navigate_hit` to `sulfur_x3d_runtime_collision` to report
contact. The picking API selects triangle geometry. Line and point
primitives require separate selection semantics.
[X3D environmental sensors](https://www.web3d.org/documents/specifications/19775-1/V4.0/Part01/components/environmentalSensor.html)

### Native X3D gallery

```sh
bazel run //examples/graphics:x3d
bazel run //examples/graphics:x3d -- --scene 3 --frames 3
```

Use Previous and Next, or Tab and Space, to browse the Web3D catalog. Refresh
retrieves the current selection again. The gallery keeps the previous scene
visible while a new selection loads or reports an error. Drag inside the
viewport with the left mouse button to orbit or look. Middle drag pans and
the wheel zooms in EXAMINE. Use **W/A/S/D** in WALK or FLY and **Q/E** for
vertical movement in FLY. **N** cycles permitted navigation modes, **V** cycles
eligible viewpoints, **B** cycles backgrounds, **Home** restores the authored
view and **Shift+Home** fits all visible geometry. **I** opens the XML inspector
and **F11** toggles fullscreen. The controls row, information row and footer
have padding, and the viewport fills the area between them. `--scene N`
selects the initial one-based catalog entry.

The gallery includes `ElevationGridNonPlanarQuadrilaterals.x3d`,
`ElevationGridSimpleWaveAnimation.x3d`, and the Sulfur-authored
`SulfurElevationGrid.x3d`. The original nonplanar example omits grid
dimensions, so its ElevationGrid nodes are empty and its other authored
tessellations render. The wave renders its initial static surface and reports
unsupported animation and scripting. The authored fixture shows textured,
nonplanar and shared grids, vertex and cell colors, and reversed winding.
[Sulfur-authored ElevationGrid fixture](../../examples/graphics/elevation_grid/SulfurElevationGrid.x3d)

Gallery entries 61–68 show the official pentagon, room walls, two pentagon
comparisons, book logo, heart and ship, followed by `SulfurExtrusion.x3d`.
The comparison scenes render their authored Extrusion and prototype geometry
and report Script-dependent geometry. The ship resolves its Inline axes from
the Web3D archive, and the textured comparison retrieves its original textures. The
authored scene demonstrates open, bent, tapered and twisted surfaces, a closed
spine, independent caps, concavity, seams and geometry sharing. Start at the
first Extrusion with `bazel run //examples/graphics:x3d -- --scene 61`.
The book logo's front view shows a blank cover in Sulfur. Its authored texture
transform and `repeatS='false'` clamp the visible cover to the image edge.
[Sulfur-authored Extrusion fixture](../../examples/graphics/extrusion/SulfurExtrusion.x3d)

Gallery entries 69–77 contain the Chapter 10 Geometry2D demonstrations.
They include circular outlines, pie and chord closures, annuli, polylines,
points, rectangles, individual triangles, and the combined example. Materials
and textures use the common Scene renderer in perspective and orthographic
views. [Web3D Geometry2D examples](https://www.web3d.org/x3d/content/examples/X3dForWebAuthors/Chapter10Geometry2D/)

Entries 78–91 contain the NURBS archive demonstrations and the Sulfur-authored
`SulfurNurbs.x3d`. The archive examples show curves, textured and solid patches,
the Möbius strip, and a variety of curved and polygonal trim boundaries. The
authored example adds swept and swung surfaces and coordinated neighboring
patches. Native CoordinateInterpolator ROUTEs can update untrimmed patch
controls and preserve their authored knots and texture parameterization.
[Web3D Basic NURBS examples](https://www.web3d.org/x3d/content/examples/Basic/NURBS/)

Entries 92–108 contain the camera, navigation, LOD, background and fog
scenes. Entry 108 exercises asymmetric projection, camera movement, two
backgrounds and three kinds of fog. Some legacy Kelp Forest dependencies
report existing geometry or unsupported-node diagnostics. Entries 109–112
show three official TimeSensor examples and the Sulfur-authored playback
fixture. Press **I** to view active, paused and disabled state, elapsed time
and current fraction. Entries 113–117 include official scalar, position and
orientation, 2D position, normal and coordinate, and 2D coordinate interpolation
examples. The scalar, position/orientation, and normal examples run their
authored TimeSensor chains. TouchSensor-triggered examples start on the authored pointer action.
Examples that need unsupported Script or shader features continue to report
diagnostics. The XML inspector shows each diagnostic location and
repetition count. Application logs group diagnostics by cause and include
resource URLs for unresolved alternatives. The inspector also shows ROUTE endpoints, field types,
declaration status, and the latest sampled delivery with its timestamp and
count. The gallery enables tracing while XML inspection is active.
[Sulfur-authored camera and TimeSensor fixtures](../../examples/graphics/cameras/)

### X3D Script and restricted Scene access

The X3D XML parser retains typed Script interface declarations and CDATA. Set
`sulfur_x3d_config.enable_scripts` during composition to resolve ECMAScript
from authored CDATA or ordered URL alternatives. External source resolution uses
the existing resolver, defining-document base URL, composition limits and load
cancellation. A syntax error can advance to another retained alternative before
initialization. When the host enables Script execution on a Scene instance with
`sulfur_x3d_runtime_enable_scripts`, execution requires a dedicated QuickJS
worker and a successful Linux isolation handshake. The gallery enables this
path and fetches official examples and their scripts when the user selects or
refreshes them. Launch the gallery with `--no-scripts` to disable execution for
the selected world and its dependencies. The gallery reports affected Script
nodes as restricted by policy. [X3D Scripting component](https://www.web3d.org/specifications/X3Dv4/ISO-IEC19775-1v4-IS/Part01/components/scripting.html)

Use `sulfur_x3d_runtime_enable_scripts_with_permission` to authorize resolved document and external script origins. A callback with a null resource origin checks the defining document, including an Inline document. For an external candidate the callback also receives the effective resource origin after redirects. The runtime repeats these checks for cached documents and fallback candidates before compilation. To deny a document or a candidate, return `false`. Keep callback userdata valid for the runtime lifetime. Approved scripts run under the configured sandbox policy.

The gallery plays X3D Sound through PipeWire. It opens a stereo 48 kHz stream
on the default output, renders the Scene's Sound nodes every 5 ms on the event
loop thread with about 200 ms queued, and places the listener at the bound
viewpoint. Without a PipeWire session it prints one line and shows the scene
silently. Launch it with `--no-audio` to skip audio output. Clicking an Anchor
resolves its first HTTPS URL against the document and opens it with
`xdg-open`; the status line shows the description and the URL.

| Feature | Current support |
| --- | --- |
| Script lifecycle | Asynchronous `initialize`, `prepareEvents`, timestamped input callbacks, `eventsProcessed` and `shutdown`. The runtime initializes the active document's Scripts before delivering its queued ROUTEs, prepares the timestamp before ROUTE delivery, and calls `eventsProcessed` at most once per Script in each cascade. The gallery waits for initialization before showing the scene. |
| Script interface | Typed defaults and events for scalar, vector, rotation, color, matrix, image and authorized node values. Bounded multi-fields fill gaps with typed defaults and coalesce nested mutations with other writes in the same callback. `mustEvaluate` scripts and other supported scripts are evaluated eagerly. |
| ROUTE and prototype integration | Native-to-Script, Script-to-native and Script-to-Script events use the typed Event queue. Prototype IS/connect and IMPORT/EXPORT reuse the same endpoints. Pending sandbox replies retain their original cascade and timestamp. |
| Node references | Authored SFNode and MFNode references to supported Scene definitions and interpolators in the Script's own scope. Compatible node-valued events preserve identity when the recipient already has access. Scripts can read supported transform and interpolator fields. `directOutput` permits writes to supported typed inputs through the broker. Explicit policies can further restrict the Scene identities available to each worker. |
| Hierarchy and ROUTEs | The application may additionally enable creating and removing script-owned Group and Transform definitions and adding and deleting typed ROUTEs between authorized nodes. The gallery leaves these extra capabilities disabled. |
| Resources and URL replacement | A host, ROUTE or Script can replace a Script's `url`. The existing asynchronous Inline job API resolves alternatives against the defining document, cancels superseded jobs, and passes successful sources to the replacement worker. The host resolver controls external retrieval. Other resources require a host-authorized identity. |
| Console and diagnostics | `Browser.print`, `Browser.println` and legacy `print` feed the bounded host console. The gallery inspector shows runtime Script counts, the latest console line, and deduplicated diagnostics with callback, timestamp, source and stack when available. `Browser.getCurrentTime` returns the current callback's simulation timestamp. |
| Geometry | Typed ROUTEs can replace coordinates and topology for routed IndexedFaceSet, IndexedLineSet, IndexedTriangleFanSet and IndexedTriangleStripSet. The shared Scene mesh replacement also publishes generated Text from `Text.string` and retains authored font layout. |

#### ECMAScript binding inventory

These entries describe the current XML execution path for X3D 3.x and 4.0.
The ECMAScript, SAI and legacy VRML inventories are partially implemented.
[X3D ECMAScript types](https://www.web3d.org/documents/specifications/19777-1/V3.3/Part1/types.html),
[X3D ECMAScript functions](https://www.web3d.org/documents/specifications/19777-1/V3.3/Part1/functions.html),
[VRML relationship](https://www.web3d.org/documents/specifications/19777-1/V3.3/Part1/VRMLrelationship.html)

| Binding | Implemented | Remaining |
| --- | --- | --- |
| SFBool, SFInt32, SFFloat, SFDouble, SFTime, SFString and their multi-fields | Primitive values, typed constructors for multi-fields, defaults, indexing, length and bounded expansion. | Full field metadata, callback registration and Classic VRML serialization behavior. |
| SFVec2f/d, SFVec3f/d, SFVec4f/d and their multi-fields | Named and indexed components, add, subtract, multiply, divide, negate, length, normalize, dot and three-dimensional cross. | Complete revision-specific property and field callback behavior. |
| SFColor, SFColorRGBA, MFColor, MFColorRGBA | Component and indexed access, HSV methods, constructor and typed events. | Complete field metadata and callback behavior. |
| SFRotation and MFRotation | Axis-angle and direction-pair constructors, axis getters and setters, inversion, rotation composition, vector rotation and spherical interpolation. | Full revision-specific serialization and field callbacks. |
| SFMatrix3f/d, SFMatrix4f/d and their multi-fields | Double-preserving transport for the double types, identity defaults, indexed elements, transpose, inverse and left/right matrix and vector multiplication. Matrix3, Matrix4 and VrmlMatrix expose row and column indexing. Matrix4 and VrmlMatrix reuse Sulfur's spatial transform composition. | Transform decomposition and Matrix3 transform composition. |
| SFImage and MFImage | XML parsing, signed and unsigned packed pixels, mutable dimensions and pixels, and Script-to-Script or prototype event transport. | Runtime application of image events to PixelTexture and renderer resources. Authored PixelTexture uses the existing Sulfur decoder and uploader. |
| SFNode and MFNode | Scope-checked handles, NULL, shared identity, `getNodeName`, base `getNodeType`, declared `getFieldDefinitions`, `equals`, `dispose` and basic type-only XML and Classic serialization fallbacks. | Full abstract type discovery, full round-trip serialization, general field access and routing to a recipient without a pre-authorized handle. |
| Browser information and console | `name`, `version`, Script-local description, `getName`, `getVersion`, `getWorldURL`, time and console output. Legacy speed and frame rate getters return zero. | Live navigation speed and frame rate, supported profiles and components, and rendering properties. |
| Browser and execution context services | `currentScene.worldURL`, XML `encoding`, `specificationVersion`, `getMetaData` and lookup of already-authorized DEFs through `getNamedNode`. Restricted native node creation/removal and dynamic ROUTEs use host opt-in capabilities. | General scene creation and replacement, URL-loading Browser services, Classic VRML source creation, prototype and root-node mutation, scoped IMPORT and EXPORT editing, SAI auxiliary objects and Browser/field listeners. The standalone gallery has no HTML DOM. |
| Lifecycle and isolation | Document scripts run through the isolated QuickJS worker. The host brokers approved resources and scene changes. X3D 4.0 `Script.load` can unload and restart Script execution, including deferred URL loading. | Full Scripting Level 1 conformance and periodic `autoRefresh` behavior. |

Deterministic coverage includes `test_field_types`, `test_script_typed_geometry`,
`test_script_scene_access`, `test_script_cascade_and_replacement` and
`test_script_inline_lifecycle` in `//tests/unit/format:x3d_test`. The Vulkan
regressions `test_x3d_polypoint_pixels` and `test_x3d_script_geometry_pixels`
read the framebuffer before and after runtime changes.

Inline unload and scene replacement retire initialized Scripts asynchronously
and revoke script-owned capabilities. Unloading an Inline disconnects its
ROUTEs, so shutdown activity in that Inline is limited to the remaining
authorized callbacks such as console output. Script URL replacement can
deliver shutdown output through the surviving Script node's ROUTEs. Obsolete
worker outputs and loader completions are discarded. The runtime checks timeouts during stepping and the
worker enforces lifetime limits in the kernel. Applications use
`sulfur_x3d_runtime_scripts_pending` to schedule steps while a Script completes.
Pass the current Event Loop through the runtime configuration to service broker
traffic between simulation steps. Applications that accept dynamic Script URLs
service them with `sulfur_x3d_runtime_take_inline`, `sulfur_x3d_inline_job_load`
off the owner thread, and `sulfur_x3d_runtime_complete_inline` on the owner
thread. `sulfur_x3d_inline_job_is_script` identifies a Script job.
Applications that require `shutdown` should request it with
`sulfur_x3d_runtime_shutdown_scripts` and continue stepping before destroying
the Scene runtime.

### X3D ECMAScript gallery verification

These counts compare the Script-enabled gallery before and after the lifecycle
work. They count composition warnings per document, including repeated
diagnostics. Runtime Script failures are listed separately. The checks retrieved
each selected original document and its dependencies on demand and inspected
Vulkan framebuffer captures in an isolated native Wayland session.

| Official example | Before | After | Observed result |
| --- | ---: | ---: | --- |
| VisibilitySensorKelpForestMain | 77 | 77 | The exhibit rendered and the authored Script printed that the region was visible. |
| InlineKelpForest | 77 | 77 | The nested exhibit rendered with 164 meshes from 27 documents. Animated regions changed between captures. |
| BackgroundKelpForestMain, TextureBackgroundKelpForestMain, FogKelpForestMain | 77 each | 77 each | The panorama, textured backdrop and fog rendered with the animated exhibit. |
| IndexedLineSetExample, LineSetExample, PointSetExample | 0 each | 0 each | The original shark and line or point models rendered. |
| ElevationGridSimpleWaveAnimation | 0 | 0 | The elevation mesh changed between captures as the Script's height output propagated. |
| ExtrusionPentagon | 3 | 3 | The native sweep was composed. The authored Script reaches its cross-section calculation and fails on an absent MFVec3f element, leaving the generated overlay incomplete. |
| ExtrusionPentagonCrossSectionItss, ExtrusionPentagonCrossSectionItssTexture | 8 each | 8 each | The same Script error remains. The composition diagnostics identify deferred geometry and unsupported index updates. |
| NurbsPatchSurfaceExampleLarge | 0 | 0 | The patch deformed visibly, and both authored tracing Scripts printed routed coordinate arrays. |
| BindingOperations | 0 | 0 | Clicking the authored control changed the rendered viewpoints. Console output recorded the timed sequence and binding changes. |
| BackgroundSelector | 0 | 0 | The initial gradient rendered. The authored callback compares its function name to numeric cases, so the intended background sequence remains inactive. |
| BackgroundTimeOfDay | 0 | 0 | Initialization printed the authored palettes. The callback produced invalid color values when it treated SFColor objects as numeric scalars. |
| StringSensorExample | 1 | 1 | The text entry scene rendered. Its native `Text.string` destination remains unavailable to ROUTEs. |
| Doors | 1 | 1 | Both doors rendered. Pressing the left door did not produce a visible change in the captured viewport. The composition warning identifies an authored polygon that could not be triangulated. |
| LODlevelChangedExample | 1 | 1 | The initial level rendered. The document declares X3D 3.0 and references the unavailable `LOD.level_changed` event, so its preloading Script receives no level changes. |
| BackgroundColorArrayAnimation | 0 | 0 | The authored Script changed the sky color between captures. |
| ScriptNodeEventOutControlEcmaScript | 1 | 1 | The authored Script initialized and printed position and color values, and printed at shutdown. The text update ROUTE remains unsupported. |
| LoadSensorExample | 4 | 4 | The initial Inline rendered. The native LoadSensor and its three dependent ROUTEs remain unsupported. |

The 19 requested examples reported 407 composition warnings and four representative
Script failures in both runs. The three extrusion failures progressed from a
missing vector method to invalid nested indexing. The fourth failure was the
invalid color output from BackgroundTimeOfDay.

| Diagnostic class | Remaining coverage |
| --- | --- |
| Missing ECMAScript bindings | Full SAI objects, node-valued and image-valued events, and the rest of the field methods. |
| Missing native X3D functionality | Runtime updates of text and indexed geometry, prototype-driven texture URL changes, LoadSensor and LOD level events. |
| Security policy restrictions | The gallery permits typed events, scoped console output and math. Hierarchy and ROUTE editing require application grants. The worker has no direct filesystem, network, device or process access. |
| Invalid authored content | The extrusion Script reads a vector beyond the array length before writing its components. BackgroundTimeOfDay performs scalar arithmetic on color objects. BackgroundSelector compares a function object to a number. Other examples report invalid polygons, duplicate DEF names and invalid field references. |
| Unavailable external resources | Kelp Forest references a missing fish texture. The Nancy prototype also has a Classic VRML fallback outside the XML loader's encoding support. |
| Unsupported script languages | The X3D Script runtime executes ECMAScript. Java, Python, WebAssembly and Scheme alternatives remain outside this execution path. |

[X3D ECMAScript binding](https://www.web3d.org/documents/specifications/19777-1/V3.3/Part1/concepts.html), [Web3D Event Utilities and Scripting examples](https://www.web3d.org/x3d/content/examples/X3dForWebAuthors/Chapter09EventUtilitiesScripting/)

### X3D gallery rendering and runtime conformance

The eight remote documents and their dependencies were retrieved on demand and
rendered in a private Wayland session with Vulkan validation. The counts are
conversion warnings from the same gallery. Live runtime errors have their own
inspector entries.

| Official example | Before | After | Observed behavior and remaining diagnostics |
| --- | ---: | ---: | --- |
| PixelTextureSnowman | 2 | 2 | Authored packed textures visible. Sound needs an audio backend and Anchor URL activation needs host navigation. |
| ExtrusionPentagon | 3 | 0 | The original Script builds cross-sections alongside the native extrusion. |
| ExtrusionPentagonCrossSectionItss | 8 | 0 | The original Script delivers coordinates and strip indices, producing the comparison mesh. |
| ExtrusionPentagonCrossSectionItssTexture | 8 | 0 | The original Script produces the comparison mesh with its authored texture. |
| Polypoint2dExample | 0 | 0 | The same 13 visible blue points cover 208 pixels on the validation device, up from 13 pixels. Devices with `largePoints` use four-pixel points. |
| BillboardExample | 3 | 1 | The gallery viewport changes when cycling authored viewpoints. KelpTank face 12 is skipped by the polygon validity check. |
| CollisionExample | 3 | 1 | The gallery responds to FLY and WALK input. The unit suite verifies the hidden proxy stops the camera and stays out of ordinary picking. The shared KelpTank face 12 warning remains. |
| BackgroundKelpForestMain | 77 | 71 | The original Nancy waypoint Script initializes its position and orientation interpolators. An Inside Tank capture verified playback across multiple frames. Remaining diagnostics involve invalid geometry, resource retrieval, Classic VRML fallback and texture URL updates. |

The Kelp Forest diagnostics include 33 invalid faces across the KelpTank and
Fish documents, two invalid cap occurrences in NancyDiving, ten HTTP 404
texture requests, two Classic VRML fallback reports and 32 prototype
connections to `ImageTexture.url` that lack live texture replacement.
One conversion warning can report multiple attempted resource URLs, so these
diagnostic occurrences use a different count from the conversion total.
The gallery never persists downloaded official assets.

The follow-up run opened 18 additional script-dependent gallery entries.
`BackgroundTimeOfDay` sent six ground colors to a Background with four
ground angles, which requires five colors. The inspector identifies the
affected field and reports the cardinality error. This run sampled existing
gallery entries, so the full archive's ECMAScript coverage remains unverified.

### glTF and X3D reference gallery checks

`gltf --headless --exercise --model NAME --format VARIANT` renders the selected
scene, samples each animation clip at three positions, applies each material
variant, visits the available camera selections, and reads back its Vulkan
framebuffer. Use the one-based `--scene N` to run other scenes in the same
file. `x3d --scene N --exercise` opens a native window, advances the scene
clock, probes pointer and keyboard sensors, visits eligible viewpoints, and
reads back the viewport. The X3D exercise logs resolved Anchor activations
without starting an external browser. Both galleries report checksums. Input
probes sample the viewport and can miss controls that require a specific
gesture or position.

The catalog pass identified the following remaining implementation work.

| Capability | Owner | Observed references |
| --- | --- | --- |
| Visual visibility for nodes and descendants, including attached lights, and step animation of that property through `KHR_animation_pointer` | Scene and Animation, with glTF translation | CubeVisibility, LightVisibility, NodeVisibilityTest |
| Legacy specular-glossiness material evaluation and translation | Graphics Appearance and glTF | SpecGlossVsMetalRough |
| Diffuse transmission, including animation of its texture bindings, retroreflection, and material scatter | Graphics Appearance and Animation, with glTF translation | AnimationPointerUVs, DiffuseTransmissionPlant, DiffuseTransmissionTeacup, DiffuseTransmissionTest, MandarinOrange, TrafficCone, ScatterAnemone, ScatterPlant, ScatterTest, ScatteringSkull |
| Authored image-based illumination using `EXT_lights_image_based` | Scene Environment and Graphics, with glTF translation | EnvironmentTest's IBL variant |
| Exposing XMP metadata from imported documents | Format metadata | XmpMetadataRoundedCube, ScatteringSkull, TransmissionTest |
| Keeping texture-heavy scenes inside the existing image retention budget, and reducing temporary coefficient storage for large baseline JPEGs | Image, Asset and Graphics | ABeautifulGame, FlightHelmet's BasisU variant, Sponza, MosquitoInAmber |
| Reporting pending and completed resource loads to `LoadSensor` and propagating its output events | Asset and Scene Document runtime, with X3D translation | Inline Load Sensor Example |
| Applying humanoid-level displacers and site-local coordinates and displacers through existing deformation | Scene and Animation, with X3D HAnim translation | HAnim Displacer Examples |
| Exposing HAnim fields such as `skinCoord` through authorized script node handles | X3D Scene Access Interface and Scene | Box Man 1 and 2, whose original scripts also document legacy calls |
| Composing the Kelp Forest dependencies within the existing per-load request limit | Asset and X3D Inline composition | Kelp Forest Inline, Authored Viewpoints, Kelp Forest Background, Kelp Forest Texture Background, Kelp Forest Fog, Visibility Sensor Kelp Forest, Collision Kelp Forest, Kelp Forest Main |

HTTP 404 responses, recovered fallback attempts, invalid authored geometry
and script values, and legacy VRML dependencies are reported by the galleries.
The audit fetched references on demand and used independent fixtures for the
automated regressions.

### X3D gallery conformance batch 1

The counts below record the Batch 1 gallery results before sandboxed Script support. The follow-up
counts come from native gallery runs of the original documents. The gallery
still resolves dependencies from each document's effective URL. A load retains
successful responses and definitive HTTP 404/410 results in memory only while
composing that selection. Refresh starts a new load. No gallery resources
are written to disk.

| Example | Original | Follow-up | Diagnostic cause and visual result |
| --- | ---: | ---: | --- |
| HeaderProfileComponentUnitMetaExample | 1 | 0 | The converter now accepts WorldInfo USE and metadata. The title card rendered. |
| IndexedLineSetExample | 5 | 4 | Shared WorldInfo conversion removed the metadata warning. The shark and indexed line rendered. The included Script and three dependent ROUTEs are deferred. |
| LineSetExample | 5 | 4 | Shared WorldInfo conversion removed the metadata warning. The shark and sequential line rendered. The included Script and three dependent ROUTEs are deferred. |
| PointSetExample | 5 | 4 | Shared WorldInfo conversion removed the metadata warning. The shark and point trail rendered. The included Script and three dependent ROUTEs are deferred. |
| PixelTextureSnowman | 5 | 2 | The colored snowman rendered. Sound and Anchor hyperlink activation remain unsupported, with one diagnostic per feature. |
| InlineKelpForest | transfer failure | 96 | XML string decoding recovered Inline composition. The interior exhibit rendered with 164 meshes from 27 documents. |
| BackgroundKelpForestMain | 214 | 96 | The forest exhibit and panoramic background rendered. Repeated IS connections to interpolator key arrays now use the native sampler. Resource, geometry, Script and runtime texture URL warnings remain. |
| TextureBackgroundKelpForestMain | parse failure | 96 | The parser accepts XML-escaped quotes in prototype interface documentation. The exhibit and textured background rendered. |
| FogKelpForestMain | parse failure | 96 | The same XML string correction recovered parsing. Fog visibly attenuated the exhibit. |
| KelpTank, via CollisionExample | 3 | 3 | The tank and its nested assets rendered. Three authored faces could not be triangulated. Camera collision uses the common Scene proxy and collision path. |
| ElevationGridSimpleWaveAnimation | 3 | 3 | The grid rendered. Native height changes work through typed events. The official Script and two dependent ROUTEs are deferred. |
| ExtrusionPentagon | 9 | 5 | The two visible sweeps rendered. Four IS connections reach native extrusion inputs. A Script, three dependent ROUTEs and one Script-generated geometry warning remain. |
| ExtrusionPentagonCrossSectionItss | 19 | 15 | Both visible comparison sweeps rendered. Four native extrusion connections work. Three Scripts, nine dependent ROUTEs and three Script-generated geometry warnings remain. |
| ExtrusionPentagonCrossSectionItssTexture | 19 | 15 | Both visible textured sweeps rendered. The remaining diagnostics have the same causes as the untextured comparison. |
| ExtrusionExampleShip | 1 | 0 | The hull rendered, and clicking the turquoise smoke visibly changed its shape through the native extrusion spine ROUTE. |
| NurbsPatch | 3 | 0 | The patch and its styled guide lines rendered. The diagnostics came from LineProperties. |
| NurbsPatchSolid | 3 | 0 | The authored solid patch and guide lines rendered. The diagnostics came from LineProperties. |
| NurbsPatchImageTexture | 3 | 0 | The textured patch and guide lines rendered. The diagnostics came from LineProperties. |
| NurbsPatchSurfaceExample | 3 | 0 | The reported warnings did not recur. Native coordinate deformation rendered after the geometry replacement fix. |
| NurbsPatchSurfaceExampleLarge | 4 | 4 | Native coordinate deformation rendered. Two trace Scripts and their two ROUTEs are deferred. |
| BillboardExample | 4 | 3 | The exhibit and camera-facing title rendered. WorldInfo is supported, and the three tank face diagnostics remain. |
| BindingOperations | 13 | 11 | The viewpoint labels rendered and IntegerSequencer is native. The binding Script and its ten dependent ROUTEs are deferred. |
| LODExample | 1 | 0 | The authored initial detail level rendered after shared WorldInfo conversion. |
| BackgroundSelector | 8 | 6 | The initial gradient rendered and the IntegerSequencer connects. The selector Script and five dependent ROUTEs are deferred. |
| BackgroundTimeOfDay | 8 | 4 | The initial time-of-day gradient rendered. The Script and three dependent ROUTEs are deferred. Compatible native gradient edits use the Scene backdrop independently of environmental lighting. |
| SulfurCameraAtmosphere | 4 | 0 | The authored navigation, objects, background and fog rendered without diagnostics. |
| TimeSensorChaining | 11 | 0 | A pointer click changed the label and visibly opened the door. The seven affected ROUTEs connect through native BooleanTrigger and IntegerTrigger nodes. The deterministic regression also checks the next sensor's cycle timestamp. |

Kelp Forest's remaining resource failures include two published URLs for the
same missing JPEG, which resolve to an HTTP 404 at
[blueRockfishPatch.jpg](https://www.web3d.org/x3d/content/examples/X3dForWebAuthors/KelpForestExhibit/blueRockfishPatch.jpg).
The Nancy XML dependency contains an extrusion cap the geometry builder cannot
triangulate. Its Classic VRML fallback is outside XML support. Shared request
results recovered room in the gallery budget for that fallback.
[NancyDiving.x3d](https://www.web3d.org/x3d/content/examples/HumanoidAnimation/Legacy/NancyDiving.x3d)

The WaypointInterpolator prototype fails on the period in
`WaypointPI.instance` at line 57 of the X3D 3.3 XML. Its Classic VRML fallback
fails XML parsing at line 1. Unresolved instance ROUTEs follow
from that prototype failure. Other diagnostics come from skipped tank polygons,
Script and Script-dependent ROUTEs, and runtime ImageTexture URL mutation.
[WaypointInterpolatorPrototype.x3d](https://www.web3d.org/x3d/content/examples/Savage/Tools/Animation/WaypointInterpolatorPrototype.x3d)
[X3D 3.3 XML naming rules](https://www.web3d.org/documents/specifications/19776-1/V3.3/Part01/concepts.html)

Entries 118–125 include the eight official Chapter 8 interactive examples.
Entries 126–128 cover ProximitySensor, VisibilitySensor and Collision from
Chapter 12. A primary-button press on sensor geometry starts capture.
Other viewport drags use camera navigation. Click the viewport to give an
authored keyboard sensor focus. In a focused StringSensor scene, use
**Ctrl+I**, **Ctrl+V**, **Ctrl+B** and **Ctrl+N** for the gallery shortcuts
that otherwise use those letters. **F11** is reserved for fullscreen.
The XML inspector shows each sensor's current state and recent outputs.
Unsupported Script bindings retain diagnostics.
The gallery can skip individual untriangulable polygons and reports them
as diagnostics, as in the official Doors scene.
[Web3D user interactivity examples](https://www.web3d.org/x3d/content/examples/X3dForWebAuthors/Chapter08UserInteractivity/) ·
[Web3D environmental sensor examples](https://www.web3d.org/x3d/content/examples/X3dForWebAuthors/Chapter12EnvironmentSensorSound/index.html)

Entries 129–131 are the official Switch, LoadSensor and LOD examples.
Press **G** in entry 129 to reorder the Switch children. Open entry 130
and press **L** to unload or reload its Inline content.
**Shift+L** selects the next Inline when a scene contains several. The XML
inspector shows which Inline is selected and its load status. The LoadSensor
example retains its LoadSensor diagnostic. The LOD example uses Script for
its authored loading behavior and displays the associated diagnostic.

Selecting a Web3D entry starts a fresh HTTPS request for its original URL.
Refresh repeats the request and fetches its dependencies again. Gallery
requests instruct HTTP caches to revalidate and avoid storing the response.
The gallery retrieves the selected XML and supported external resources in
memory on a cancellable worker. ImageTexture, Inline and ExternProtoDeclare
references use the effective URL of the document that contains them. Redirected
nested documents establish their own base URLs, and URL fallback candidates are
tried in order. The HTTPS client verifies certificates, checks each redirect
against the Web3D allowlist, and enforces request, byte, and time limits. The
gallery distinguishes retrieval, parsing, and conversion failures from
partial rendering. AudioClip URLs are fetched and decoded like textures.
Unsupported visual resources, including MovieTexture video, are reported when
encountered and their resources are not fetched.
[Web3D example archives](https://www.web3d.org/x3d/content/examples/X3dResources.html#Examples)

Builds and ordinary tests run without the Web3D service. Parser and Vulkan
tests use synthetic documents, and the HTTP tests exercise the loader using
a loopback server. To verify the official catalog on a Wayland desktop, run
the explicit network integration test. Set `SULFUR_TEST_WAYLAND_DISPLAY` to
use a dedicated compositor in place of the current Wayland display.

```sh
bazel test //tests/integration/graphics:x3d_network_test --strategy=TestRunner=local \
  --test_env=WAYLAND_DISPLAY --test_env=XDG_RUNTIME_DIR --test_output=all
bazel test //tests/integration/format:x3d_hygiene_test --test_output=all
```

Format galleries, including future glTF and GLB galleries, must retrieve
external examples only when selected. Resolve dependencies relative to their
containing document's effective URL. Keep downloaded gallery scenes, textures
and external dependencies out of the repository, Bazel runfiles, build output
and persistent local caches. Do not preload the entire catalog at startup or
during a build. Use independently authored fixtures for deterministic tests.

### Indexed geometry benchmark

Run `bazel run -c opt //benchmarks:mesh_benchmark -- --elevation-x3d` for a
256 × 160 grid with independent spacing and two shared occurrences. The
existing benchmark reports conversion time, the separate normal pass,
retained and peak builder bytes, and Vulkan upload time and count. In one
optimized Lavapipe run, conversion took 115 ms, the independent normal pass
took 57 ms, the mesh retained 8.45 MiB, and builder scratch peaked at 63.7 MiB.
Graphics preparation took 4.6 ms and uploaded the shared grid once.

Run `bazel run -c opt //benchmarks:mesh_benchmark -- --extrusion-x3d` for a
128-point profile swept along a 192-point spine. It reports frame construction,
vertex generation, triangulation and normal generation times, the allocation
bound and retained bytes. It also measures XML conversion and prepares two
Scene occurrences with one Vulkan upload.
In one optimized Lavapipe run, frames took 0.008 ms, vertices 1.21 ms,
triangulation 1.38 ms and normals 39.20 ms. A separate allocator trace recorded
22.63 MiB peak native heap use, including transient sort storage. The generated
mesh retained 1.70 MiB and Graphics preparation took 2.64 ms for one upload.

Run `bazel run -c opt //benchmarks:mesh_benchmark -- --nurbs-x3d` to measure
32,768 curve samples and surface samples, derivative evaluation, regular and
trimmed surface tessellation, matching patch boundaries, and graphics upload.
In one optimized Lavapipe run, curve evaluation returned 7.67 million samples
per second and surface evaluation returned 3.00 million. The regular surface
generated 24,576 triangles in 5.84 ms. The trimmed surface generated 19,168
triangles in 8.70 ms. The two coordinated patches took 9.91 ms. An allocator
trace recorded 2.20 MB peak live heap for the regular mesh and 3.94 MB for
the trimmed mesh. They retained 696 kB and 548 kB of geometry, respectively.
Graphics preparation took 1.32 ms and uploaded one mesh for two occurrences.

Run `bazel run -c opt //benchmarks:mesh_benchmark -- --indexed-x3d` to measure an
X3D grid of 65,025 quads shared by two occurrences. In one optimized Linux
run with Lavapipe, XML parsing took 80.61 ms and Scene conversion took 178.97 ms.
The mesh retained 65,536 vertices, 390,150 indices and 12,534,236 bytes.
Peak builder scratch was 103,360,784 bytes.

The separate triangle build took a median 63.62 ms with positions and
70.48 ms with positions, UVs and colors. Both runs disabled deduplication and
normal generation. The independent deduplication and smooth normal passes
took 33.03 ms and 90.08 ms. The existing benchmark without the flag
triangulated 4,096 concave polygons in 1.23 ms on the same host.

The common renderer prepared the two occurrences in 7.05 ms with one upload.
The upload used 3,145,728 vertex bytes and 1,560,600 index bytes.

### HTTP and HTTPS client

Link `//:sulfur_network` and include `<sulfur/network.h>`. On Linux, Bazel fetches
the pinned libcurl public headers and links the system `libcurl.so.4` runtime
(libcurl 7.85 or later, built with HTTPS support). TLS verification uses the
runtime's system CA configuration. Initialize options with
`sulfur_http_config_default` and submit a GET with `sulfur_http_get`.
Timeout, body-size and redirect limits apply to each request. The transfer deadline
covers the redirect chain and each connection has its own connection deadline.
The optional host allowlist is checked at each hop. With both HTTPS and the
allowlist enabled, requests use port 443.

The client runs the transfer on a worker and does not require a Sulfur event loop.
`sulfur_http_poll` returns `SULFUR_STATUS_RESOURCE_BUSY` during transfer. On
success it delivers a response once, with separate transport result and HTTP status.
A completed HTTP response can carry an HTTP error status and body.
`sulfur_http_cancel` requests cancellation without waiting. Call
`sulfur_http_request_destroy` after polling, or to cancel and join an outstanding
worker. A completed response owns its sized body, media type and effective URL
until `sulfur_http_response_destroy`. Keep polling and destruction on the caller's
owning thread. The worker copies request options and URL data before submission returns.
[libcurl API documentation](https://curl.se/libcurl/)

Use `sulfur_http_submit` for GET, HEAD, POST, PUT, PATCH, DELETE, and
OPTIONS. Set the method, request headers, and binary body in
`sulfur_http_request_desc`. Submission copies the request headers and any
buffered body. After completion, `sulfur_http_response_headers` borrows the
final response header fields from the request, including repeated fields.
Keep the request alive while using those fields.

Set `upload` to produce a known-length body incrementally or `download`
to consume chunks as they arrive. Both callbacks run on the request's
worker. Keep their user data valid until the worker finishes and return
promptly so deadlines and cancellation can take effect. The upload
callback returns the number of bytes produced. The download callback
returns false to cancel. With a download callback, the completion reports
the byte count and the response body pointer is null. The response byte
limit also applies to streamed downloads.

Redirects that require replaying an already-read upload stream fail.
Buffered bodies can be replayed. A 303 switches requests other than HEAD
to GET, and a 301 or 302 switches POST to GET. Requests with custom
headers, bodies, or methods other than GET and HEAD follow same-origin
redirects only. Streamed downloads deliver the final response body.

Create a `sulfur_http_client` to reuse connections across requests.
`max_concurrent` bounds the active transfers and each idle transfer slot
holds one cached connection. Submission at capacity returns
`SULFUR_STATUS_RESOURCE_BUSY`. Submit requests and destroy the client from
its owner thread. Destroying a client with active transfers returns
`SULFUR_STATUS_RESOURCE_BUSY`.

For optional completion notification, use
`sulfur_http_request_attach_event_loop` from the Event Loop's owner thread.
The callback runs once on that thread and can poll or destroy the request.
Detach or destroy attached requests on that thread before destroying the
loop. The same request can be polled directly.

### Optional WebTransport

Link `//:sulfur_network_webtransport` on Linux x86-64 and include
`<sulfur/webtransport.h>`. The native client and server establish verified
WebTransport sessions with HTTP/3 Extended CONNECT over QUIC. Create a
server with a certificate chain, its private key, a route, and a browser
Origin or explicit permission for native clients. The client uses system
certificate authorities by default and accepts a PEM CA bundle for private
deployments. Both paths verify the server chain and hostname.

Use `sulfur_webtransport_endpoint_poll` or attach the endpoint to a borrowed
Sulfur Event Loop with `sulfur_webtransport_endpoint_attach`. Both modes use
the same state and run on the endpoint's owner thread. An attached endpoint
uses UDP readiness, one-shot QUIC timers, and wake notifications. Subscribe to
`sulfur_webtransport_event_type` for session, stream, datagram, and error
notifications. Event payloads carry numeric IDs and status. A zero session ID
or `UINT64_MAX` stream ID indicates that the event has no such handle.
On an availability event, drain the relevant accept or receive queue until
it returns `SULFUR_STATUS_RESOURCE_BUSY`. Notifications can coalesce. When
attaching an endpoint already driven by polling, check the queues for data
that arrived before attachment.

Bind addresses are numeric and default to IPv4 loopback. A port of zero
selects an ephemeral port. Client setup resolves the hostname synchronously.
The server accepts sessions with `sulfur_webtransport_accept`. Configure
`sulfur_webtransport_options.authorize` to make an application authorization
decision after route and Origin checks. The request's authority, path with
optional query, and Origin are borrowed byte spans valid during the call.
Keep the callback context alive until endpoint destruction and avoid
reentering the endpoint from the callback. An allowed Origin enforces a
browser policy. Application authorization must verify any required identity.

Either peer can open bidirectional and unidirectional reliable byte streams.
Use `sulfur_webtransport_stream_accept` to claim incoming streams. A
unidirectional stream permits writes at its origin and reads at its peer.
The transport preserves byte ordering on each stream independently.
Writes copy the accepted prefix and return its length. Retry remaining bytes
after capacity becomes available. Reads copy into caller storage and return
`SULFUR_STATUS_RESOURCE_BUSY` while waiting. A successful read with zero bytes
indicates a received FIN. `sulfur_webtransport_stream_finish` queues a FIN
after accepted bytes. Reset ends the local send half, and cancel ends the
local receive half. `sulfur_webtransport_stream_get_info` distinguishes peer
reset, local cancellation, session closure, transport failure, and normal
completion for each half and reports the application error codes.

Datagrams preserve binary payloads including empty packets. Query
`sulfur_webtransport_datagram_max_payload` before submitting a datagram.
The limit reflects negotiated QUIC support and the current path. The outgoing
queue rejects a full or oversized datagram as a unit. A receive buffer that
is too short gets `SULFUR_STATUS_INVALID_RANGE` and the required size, with
the datagram left queued. Use `sulfur_webtransport_datagram_discard` to skip
it or receive again with sufficient storage. Timed receives report local
monotonic arrival in nanoseconds. Datagram drop statistics count local queue
rejections and expirations, separately from loss on the network. Use an
expiring send for real-time payloads. QUIC schedules datagrams under its
congestion controller with unreliable and unordered delivery.

`sulfur_webtransport_endpoint_create_with_options` configures admission,
queue limits and deadlines. `max_sessions` in the base configuration is
required. An option set to zero takes its default. The defaults are 32
streams per session, 32 KiB per stream direction, 4 MiB of adapter allocations
per session, 32 MiB per endpoint, and 32 datagrams per queue in each direction.
The receive buffer minimum is 1 KiB per stream. Retained handles count toward
the limits. QUIC uses connection and stream receive credit to apply backpressure.
The session and endpoint byte limits cover adapter allocations. The backend
also bounds connections and receive credit during establishment.

The default establishment, idle, and graceful shutdown deadlines are 10 s,
30 s, and 3 s. `sulfur_webtransport_session_shutdown` stops opening streams
and queuing datagrams while allowing existing streams to finish. Keep driving
the endpoint through the close handshake or the deadline. A close reason can
contain up to 508 bytes. The reason from `sulfur_webtransport_session_close_info`
belongs to the session. Terminal outcomes remain available until destruction.
Destroy streams before their sessions and sessions before their endpoint for
individual cleanup. An endpoint also releases any remaining child handles.
Detach before destroying a borrowed Event Loop. Endpoint destruction on the
owner thread detaches its socket source and cancels its timer automatically.

Bazel automatically retrieves checksum-pinned Picoquic
`v2026.12.03.2a8c43f` (including H3zero), Picotls
`e446233b4100ebcdec60901c05bfb7f4cd369c5d`, and OpenSSL 3.5.9 LTS. The
OpenSSL build uses its upstream Perl configuration and Make under a Bazel
action. It needs a C toolchain, Perl, and GNU Make. Its shared libraries
and generated headers stay in Bazel's output tree. The adapter uses the
OpenSSL provider for QUIC TLS 1.3. [Picoquic WebTransport documentation](https://github.com/private-octopus/picoquic/blob/master/doc/pico_webtransport.md)
· [OpenSSL 3.5.9](https://github.com/openssl/openssl/releases/tag/openssl-3.5.9)

Run `scripts/distribute --subsystem network-webtransport` to stage
`libsulfur-network-webtransport` with Core. Add `--monolithic` to include
the full SDK and the separate WebTransport companion in each layout.
Applications link `sulfur-network-webtransport` or
`sulfur-monolithic-network-webtransport` through pkg-config. Standard
distributions and the core and monolithic libraries exclude the adapter.
The existing HTTP client continues to use the system libcurl runtime,
whose own TLS dependencies are determined by the system.

Supply the maintained OpenSSL 3.5 LTS runtime through the deployment
environment. The adapter's direct ELF dependency is `libcrypto.so.3`
(OpenSSL 3 ABI), including when linking the Sulfur static adapter.
The dynamic loader reports a missing or incompatible runtime. Sulfur
redistributes the Picoquic and Picotls objects with their original license
notices. The SDK includes the OpenSSL license for reference and keeps
OpenSSL code and binaries external.

`bazel test //:webtransport_test //:webtransport_audio_test` exercises native
client and server over loopback, including certificate and Origin policy,
authorization, flow control, both execution modes, timeouts, and multiplexed
Opus audio. The tests use the `openssl` CLI to create local certificates.
Run the headless example with `bazel run //examples:webtransport -- /path/to/ca.pem /path/to/server.pem /path/to/server.key`.
Use a server certificate valid for `localhost` and append `--events` for
Event Loop operation. To verify the installed component, run
`python3 -B tools/distribution/test_distribution.py --webtransport-only --output PATH`.
Run the same script with `--webtransport-build-isolation` to check a fresh
Bazel output base for unexpected fetches and linker inputs.

Picoquic relies on QUIC connection and stream flow control, with one
WebTransport session per QUIC connection. Pooling multiple sessions on one
connection needs the WebTransport session-level flow-control extension,
which Picoquic currently omits. Verify the HTTP/3 draft versions and browser
interoperability against the pinned backend build.
[Picoquic conformance policy](https://github.com/private-octopus/picoquic/blob/master/doc/webtransport_conformance.md)
· [IETF WebTransport over HTTP/3 draft](https://datatracker.ietf.org/doc/draft-ietf-webtrans-http3/)

## Area and environmental lighting

Set `sulfur_graphics_light.type` to `SULFUR_GRAPHICS_LIGHT_AREA`. A rectangle takes a full width and height. Disks and spheres take a radius. The direction points out of the emitting face and the up vector sets its roll. Spheres emit radially. Enable `area_double_sided` to emit from both planar faces or from the inside of a sphere. An outside observer sees the near cap of a sphere. Range is measured from each contributing point on the emitter. Zero range is unlimited.

Area intensity scales emitted surface radiance after sRGB color decoding. At fixed intensity an emitter with twice the area emits twice the total power. A Lambertian face of area A and radiance L emits πAL into its hemisphere. The sphere’s outward emitting area is 4πr². Lambert and traditional materials use Sulfur’s existing diffuse and Blinn–Phong response. PBR uses the same Cook–Torrance response as its other direct lights. Set `area_samples` to 4, 16, 64, or 256. Zero selects 16. The shader uses equal-area patches at a distance and integrates in solid angle for near-field receivers and spherical emitters. Area lights can share a draw with shadowed direct lights. Passing an area emitter to the shadow API returns `SULFUR_STATUS_UNSUPPORTED`.

Run `bazel run //examples/graphics:geometry -- --demo lighting-area` (or `--area`) to compare emitters and resize or visualize them. The area benchmark uses sampled integration for all shapes. At 192×192 on two-thread lavapipe, one rectangular PBR light took 4.0 ms at 16 samples and 47.4 ms at 256. Four lights took 13.8 ms and 187.1 ms respectively. An LTC implementation would need fitted GGX lookup tables and a clipped polygon integral for rectangular emitters. Sulfur currently uses the sampled path for every shape and quality setting. [Original LTC paper and implementation](https://eheitzresearch.wordpress.com/415-2/)

Create a `sulfur_graphics_environment` with a linear uniform color, a procedural sky and sun, an equirectangular panorama, or six equally sized square faces. Panoramas accept an existing Sulfur texture on the same graphics context or a decoded `sulfur_image`. Raw panoramas and cubes accept tightly packed RGBA8 sRGB or RGBA32F linear data. Alpha does not affect radiance. Cubemap faces are contiguous in Vulkan order **+X, −X, +Y, −Y, +Z, −Z**, with the first row at the top. Panoramas use +Y at the top, +X at the middle of the equator, and +Z at three quarters of the image width. Radiance RGBE files decode through `sulfur_image_load_file` as linear RGBA32F. Use `sulfur_image_get_pixels_rgba32f` to borrow those pixels. Radiance exposure metadata does not alter decoded pixel values.

The environment backend uses filterable RGBA32F storage images. Vulkan compute generates a seamless radiance cube with mipmaps, a cosine-weighted irradiance cube, GGX specular levels and a split-sum BRDF lookup shared per graphics context. Preprocessing records one submission and waits for it to complete. Allocation statistics report the environment image bytes and the shared lookup bytes separately. `max_gpu_bytes` limits persistent images owned by an environment. `max_sample_evaluations` defaults to 100 million diffuse and specular samples per preprocessing operation. The default resolution is 128 per radiance face and 16 per irradiance face, with 128 samples per texel. Changing intensity, tint or orientation changes sampling parameters. Use `sulfur_graphics_environment_replace` to regenerate maps from changed source data. Replacement invalidates retained panes that use the environment. Call `sulfur_pane_invalidate` when changing caller-owned settings or area light properties used by a retained pane.

Pass the resource through `sulfur_graphics_lighting.environment_map`. Each draw can choose a different environment and settings. The settings orientation transforms world directions into environment directions. PBR uses irradiance with metallic-dependent diffuse suppression and the BRDF lookup with GGX reflections. PBR ambient occlusion scales both indirect terms. Traditional materials use diffuse reflectance and their specular color, with shininess converted to approximate GGX roughness. Lambert uses the diffuse term. Explicit ambient lights are included when environmental diffuse intensity is zero or `include_ambient` is enabled. Direct shadows affect their corresponding lights. Emissive and unlit surfaces keep their existing behavior.

Call `sulfur_graphics_draw_environment` before scene geometry to draw an optional background. Perspective backgrounds follow view rotation and ignore camera translation. Orthographic and isometric backgrounds use parallel rays along the view’s forward axis. The background neither tests nor writes depth. If exposure or tone mapping is needed for transparent scenes, composite to an HDR target first and tone map the result.

Run `bazel run //examples/graphics:geometry -- --demo lighting-environment` (or `--environment`) for uniform, procedural, panoramic and cubemap lighting with a shadowed spotlight. Pass `--panorama FILE` to load an image. Both lighting demonstrations accept `--headless --frames 3`. Run `bazel run //benchmarks:lighting_bench` to measure GPU preprocessing stages, image allocations, and frame times. On two-thread lavapipe, the 128/16 face configuration with 128 samples used 4,224,000 image bytes and a shared 262,144-byte BRDF lookup. Warm preprocessing took about 43 ms, and the sampled draw took 1.15 ms versus 0.68 ms without environmental lighting in the same benchmark.

## Shared mesh construction

Link `//:sulfur_mesh` and include `<sulfur/mesh.h>`. Installed C applications can link `sulfur-scene` through pkg-config. The original `<sulfur/format/mesh.h>` forwards to the shared header. Use `sulfur_mesh_build` for a batch or `sulfur_mesh_builder_create`, `sulfur_mesh_builder_append`, and `sulfur_mesh_builder_finish` for mixed geometry. Attribute streams take an explicit byte count, optional stride and offset, and optional indices. Rates select source vertex, corner, face, run, or a constant. A batch accepts triangles, strips, fans, polygon lists, lines, line strips and loops, or points. For nonpolygon batches, `run_sizes` can split the input into contiguous runs with independent strip winding, fan centers, and loop closure. Corner mappings keep batch-wide corner offsets. `map_faces_to_runs` maps each expanded element to its input run. Each batch supplies its own section identity, names, and material index. Use `UINT32_MAX` for the default material or a missing optional independently indexed attribute.

Use `sulfur_mesh_copy` to copy already indexed geometry. The owned object retains CPU arrays and copies section and material metadata strings. Decoded image objects are borrowed and must outlive uses of the CPU mesh that depend on them. `sulfur_mesh_view` returns the existing `sulfur_mesh_asset` view. `sulfur_mesh_get_edit` exposes writable array contents. Mutating operations can invalidate pointers to those arrays. Destroy the owner with `sulfur_mesh_destroy`. No graphics context is required. The Format builder and the Math primitive generators share the same native vertex buffer allocation routines.

The builder defaults to deterministic exact-attribute deduplication. Source-identity mode preserves each batch's distinct indices. Enable `retain_attribute_origins` to keep the independent indices with other policies. Source-identity processing on an already owned mesh needs those origins. Explicit welding merges compatible vertices within the requested Euclidean tolerance and retains the first matching position. Source position, control-point, skin, morph, and boundary identities can be supplied before construction. Skin and morph identities reference caller-owned deformation data. The output maps triangle corners back to the batch, source corner and source face. When generating normals, equal explicit position identities preserve connectivity across attribute seams. Smoothing groups and crease angles apply together. Group zero separates adjacent faces. OBJ retains strict polygon validation and its source smoothing-group rules. FBX uses shared nonplanar triangulation with ufbx control-point, material, and deformation data.

### Polygon policies and API inventory

`SULFUR_POLYGON_PLANAR` requires a simple boundary within the relative planarity tolerance. Mesh treats zero `polygon_planarity` as its default of `1e-5`. The explicit Math options accept zero for exact planarity. `SULFUR_POLYGON_NONPLANAR` allows bounded alternative projections and uses triangle quality and normal agreement when choosing a quad split. Output indices refer to the original corners. The resulting triangles retain the authored positions and winding. Straight boundaries can retain collinear corners and their attributes. The legacy 2D API still returns counterclockwise output and accepts one redundant closing corner per contour.

Mesh recovery is opt-in. `recover_polygon_closure` permits removing an exactly coincident closing corner with matching attribute identities. `skip_invalid_polygon_faces` allows omission of unusable faces, with source face IDs in the callback. Attribute streams remain indexed in the original source order. An all-omitted single batch returns success with a null mesh. Invalid indices, nonfinite input, cancellation, and resource-limit failures fail the build. A callback reports each analyzed face and runs synchronously during append. Earlier callbacks describe the attempted build if a subsequent failure rolls it back.

X3D exposes `allow_nonplanar_polygons` for compatibility triangulation and `skip_invalid_polygon_faces` for omission. Its IndexedFaceSet adapter accepts a redundant closing reference with matching source and attribute identities through Mesh. `recover_malformed_assets` controls other format-specific repairs. The gallery enables compatibility and omission. Animated compatible IndexedFaceSet geometry validates its mapped triangles against the new coordinates. It updates positions and generated normal domains in place when connectivity is valid, and rebuilds through Mesh when the existing split becomes invalid.

| API or implementation | Visibility and owning SDK library |
| --- | --- |
| `sulfur_polygon_options`, `sulfur_polygon_result`, `sulfur_polygon_triangulate_3d_ex_f32`, `sulfur_polygon_triangulate_3d_ex_f64`, `sulfur_polygon_failure_string` | Public Math, `libsulfur-math` |
| Shared ring predicates, ear clipping, projection and diagonal selection in `polygon.c` and `polygon_3d.c` | Internal Math, `libsulfur-math` |
| `sulfur_mesh_build_options` polygon fields and `sulfur_mesh_polygon_report`, `sulfur_mesh_validate_polygon_positions`, `sulfur_mesh_deformed_polygon_normals` | Public Mesh, `libsulfur-scene` |
| Single-pass face emission and original attribute lookup | Private Mesh, `libsulfur-scene` |
| `sulfur_scene_instance_mesh_geometry_revision` distinguishes geometry replacement from attribute edits | Public Scene, `libsulfur-scene` |
| `sulfur_x3d_config.allow_nonplanar_polygons` and removal of the format's polygon filter and rebuild pass | Public configuration and private adapter, `libsulfur-format-x3d` |
| `sulfur_obj_config.allow_nonplanar_polygons` selects OBJ compatibility. Strict remains the default. | Public configuration, `libsulfur-format-model` |

The legacy Math and Mesh function signatures remain usable from source. The Mesh build-options layout grew, and X3D and OBJ configuration include new fields. Compile SDK consumers against SONAME major 3. The contour-fill API retains its separate fill semantics.

Use `sulfur_mesh_asset_validate` with optional attribute lengths and mapping sizes for structural validation. Quality checks report degenerate triangles, duplicate and unreferenced vertices, inconsistent winding, nonmanifold edges and open boundaries. Bounds, normals, vertex compaction, winding and affine transforms are separate operations. Remapping calls that return arrays transfer those arrays to the caller, who frees them with `free`. Reflected affine transforms reverse triangle winding and tangent handedness. Construction limits bound counts, temporary and retained memory, and computational work.

Run `bazel run //examples/graphics:geometry -- --demo mesh-construction` to view the constructed, imported, non-indexed, and procedural meshes. Add `--headless --frames 3` to render offscreen. Run `bazel run //benchmarks:mesh_benchmark` for the CPU construction benchmark.

In one measured run, the exact policy consolidated 2,097,150 independently described entries to 1,048,575 vertices in 1.14 seconds, retaining about 75.5 MB. The 256×256 OBJ grid retained the same 66,049 vertices and 393,216 indices across the importer refactor. The measured parse, triangulation, deduplication and normal stages totaled about 199 ms before and 211 ms afterward on the same original grid. The bundled FBX gallery import measured about 5.23 ms before and 5.26 ms afterward. These are single-run timings. The OBJ benchmark also reports decoded image count, Vulkan allocations, and mapped and unmapped frame times for the expanded sample.

## Spatial primitive meshes

Include `<sulfur/math.h>` and link `//:sulfur_math_native` for the native Math library. The full Math library also exposes these functions through `//:sulfur`. The box, sphere, cylinder, cone, frustum, plane, disk, torus, capsule, ellipsoid, elevation-grid and extrusion generators return an owned `sulfur_primitive_mesh`. Its `geometry` view exposes the vertex attributes, indices and bounds. Its sections record triangle ranges and identify geometric surfaces such as caps and box faces. Generation and cleanup need only native Math.

The writable arrays belong to the primitive. Call `sulfur_primitive_mesh_update_bounds` after editing positions and `sulfur_primitive_mesh_destroy` when finished. Optional tangent frames store the direction in XYZ and the handedness sign in W. Mesh rendering can reconstruct tangent frames from normals and UVs.

Existing generator and cleanup function names are available through Math, including for code that still includes the Format model header. Replace uses of the former `primitive->asset` field with `primitive->geometry` for geometry inspection. If you need a `sulfur_mesh_asset` for Graphics or a scene, call `sulfur_mesh_asset_from_primitive` and supply a section array with at least `primitive->section_count` entries. The resulting asset borrows the primitive's arrays and the caller's section array. Populate materials on the asset as needed and pass it to `sulfur_graphics_mesh_create`. You can destroy the primitive once upload returns, or make an independent CPU copy with `sulfur_mesh_copy`.

Revolved primitives and elevation grids use +Y up. The angular seam starts at +X and advances toward −Z. Disks lie in XZ with +Y normals. Plane normals and in-plane up vectors are supplied by the caller. Boxes expose independently selectable faces with sharp edges and separate UVs. Revolved caps have their own UVs and normal vertices. An elevation grid reads row-major samples from left to right along +X, with rows advancing along −Z. Forward diagonals join the next column to the next row. Backward diagonals connect the first and last corner of each cell. Alternating diagonals switch by cell parity. Smooth normals preserve shared indices and flat normals duplicate triangle corners.

`sulfur_primitive_disk_xy` generates the same disk or annulus in XY with +Z
normals and unchanged UVs. `sulfur_circle_arc_sample_f32` writes `segments + 1`
ordered samples into caller-owned storage. Its angles start along +X and
advance toward +Y, and a full turn repeats the first point at the end.

Pass a `sulfur_elevation_frame` to set the first sample's origin and
orthogonal column, row, and height directions. Direction lengths are normalized.
The default frame keeps the centered +X/−Z grid. Use `reverse_winding` to
face away from the supplied up direction and `use_crease_angle` with
`crease_radians` for angle-limited smoothing. When retaining sources,
`source_vertices` maps rendered vertices to elevation samples and
`source_cells` maps triangles to cells. A topology-only grid keeps the
source vertices and UVs for the mesh builder, where vertex- and face-rate
attributes can supply explicit normals, colors, and UVs. Set
`max_working_bytes` to bound allocations from the native primitive path.

Pass a `sulfur_primitive_extrusion_desc` to `sulfur_primitive_extrusion` with
profile points expressed in local XZ and a piecewise-linear 3D spine. Set
`closed_profile` and `closed_spine` independently. Each spine point supplies
the origin and the surrounding segments define its frame. Collinear sections
reuse the previous frame orientation or the first defined orientation at the
start of the spine. Coincident positions share a
frame and keep their independently authored scales and rotations. Each ring is
scaled in its local plane, rotated by a local axis-angle `(x, y, z, radians)`
and placed in the spine frame. Omit scales or rotations for the identity, or
supply one array element to broadcast it. Set `origin` to subtract an FP64
placement from each spine point before writing local FP32 mesh positions.

Side UVs follow accumulated distance along the profile and spine. Closed
seams retain distinct UV vertices and share geometric identities where their
positions coincide. Each requested cap closes its own outline, so an open
side stays open. Cap UVs use the larger dimension of the original profile
and follow its X and Z axes. Sides and caps have separate sections. Cap
normals follow the transformed planes, and `crease_radians` controls smoothing
across side-cell boundaries. Suitable side quads use the shared nonplanar
triangulator. When two side boundary edges cross in the same plane, the two
oriented pieces meet at the crossing, with separate UVs from their crossing
edges. The generator preserves intersections between different surfaces.

With `retain_sources`, `source_vertices` gives the authored spine index
times `cross_section_count` plus the profile index, `position_ids` links
coincident vertices at seams, and `source_cells` gives the row-major side
cell per triangle. Beginning and ending cap triangles use `UINT32_MAX` and
`UINT32_MAX - 1` as their cell IDs. A generated crossing corner has source
vertex ID `UINT32_MAX`. The primitive owns the arrays. Set
`max_profile_points`, `max_indices`, `max_working_bytes` or
`max_retained_bytes` to override the defaults of 4,096 points, 2,000,000
indices, 256 MiB working and 128 MiB retained. The optional `profile` output
reports generation times, the conservative working allocation bound and
retained mesh storage.

`sulfur_primitive_extrusion` requires simple cap boundaries and supports
concave outlines and collinear corners. `sulfur_primitive_extrusion_ex` adds
work and cancellation limits and reports the failure stage, source indices,
polygon work and the result for each requested cap. Enable `split_touching_caps`
to fill two simple outlines with the same winding whose interiors are disjoint
and whose boundaries meet at one repeated authored point. Enable
`omit_invalid_caps` to keep valid sides and caps when a cap boundary cannot
be triangulated. The result identifies each omitted cap. Resource limits,
allocation failures, cancellation and precision failures fail the operation.
An empty extrusion returns success with a null mesh and an explicit empty result.

| Extrusion API or implementation | Visibility and owning SDK library |
| --- | --- |
| `sulfur_primitive_extrusion_ex`, `sulfur_extrusion_options`, `sulfur_extrusion_result` | Public Math, `libsulfur-math` |
| `extrusion.c`, `extrusion_surface.c`, shared primitive allocation and polygon triangulation | Internal Math, `libsulfur-math` |
| `sulfur_mesh_map_primitive_sources` | Public Mesh, `libsulfur-scene` |
| Generated geometry replacement with sections, source maps and a caller byte budget | Internal Scene, `libsulfur-scene` |

The additions preserve the existing descriptor layout, legacy entry point
and SONAME major 3. X3D reads `convex` as an authored hint and validates
the actual cap outline. X3D's `recover_malformed_assets` option enables
touching-outline fill. An incomplete multi-value scale or orientation array
is rejected. Excess values are ignored until the spine has matching points.
Initial conversion and ROUTE updates use the same geometry policy.

Run the Math-only example to print vertex and triangle counts, AABBs and bounding sphere radii. The Graphics example renders a generated torus with a material, ambient and directional lighting, and a camera. Omit the arguments to run the windowed example.

```bash
bazel run //examples/math:primitives
bazel run //examples/graphics:geometry -- --demo primitives --headless --frames 3
```

The existing Math benchmark runner measures generation time, geometry bytes and verified surface, normal, UV, bounds and index results for six primitives. The small, medium, large and extreme presets use 8, 32, 128 and 384 base subdivisions. Select the native single-threaded backend and one or more workloads.

```bash
bazel run -c opt //benchmarks:benchmark -- primitive-box primitive-sphere primitive-cylinder primitive-torus primitive-capsule primitive-elevation --backend native-single --size extreme --repeat 15 --warmup 3
```

In a before-and-after optimized build on the same pinned CPU, all 24 workload and preset combinations passed numerical verification. The extreme preset reported these median generation times over 21 runs.

| Primitive | Before (ms) | Math (ms) | Retained Math storage |
| --- | ---: | ---: | ---: |
| Box | 29.100 | 29.265 | 47.39 MiB |
| Sphere | 3.450 | 3.449 | 3.95 MiB |
| Cylinder | 2.872 | 2.876 | 4.01 MiB |
| Torus | 3.453 | 3.452 | 3.96 MiB |
| Capsule | 3.423 | 3.421 | 3.97 MiB |
| Elevation grid | 250.089 | 250.916 | 7.90 MiB |

Peak process memory for the extreme suite was about 166 MiB in both builds. Repeated medium sphere and torus timings ranged from about 21 to 27 microseconds in both builds, so that comparison is inconclusive.

## NURBS evaluation and tessellation

Link `//:sulfur_math_native` and include `<sulfur/math/geometry.h>`. Borrow
Euclidean FP64 controls and positive weight arrays through `sulfur_nurbs_curve`
or `sulfur_nurbs_surface`. Omit weights for a nonrational spline. For two-
dimensional inputs, set the third coordinate to zero. The corresponding
axes borrow nondecreasing knot arrays with `count + order` entries. The
active domain extends from knot `order - 1` through knot `count`, inclusive.
Use `sulfur_nurbs_knots_f64` to fill caller storage with uniform clamped or
unclamped knots. A periodic spline repeats its limiting controls explicitly.

`sulfur_nurbs_curve_evaluate_f64` returns position and the unnormalized first
derivative. `sulfur_nurbs_surface_evaluate_f64` returns position, both partials,
and a normal oriented along `dP/du × dP/dv` where defined. A singular point
reports `normal_defined == false`. The batch forms use the same local knot
basis and accept cancellation and work limits. Evaluating an internal knot
uses its right-hand span. At the final endpoint it uses the left-hand span.

Tessellation uses a uniform parameter grid augmented with knot boundaries.
Separate samples at derivative breaks preserve independent shading or a
position discontinuity. The mesh retains distinct texture vertices at a
periodic seam. Derivative normals are used where defined, with normals from
valid adjacent triangles at singular vertices. An origin can rebase mesh
positions before FP32 conversion. The caller owns returned sample arrays and
releases them with `free`. Release generated meshes with
`sulfur_primitive_mesh_destroy`.

Trimmed tessellation validates closed, nonintersecting loops and alternating
winding for nested regions. It triangulates in parameter space, clips that
region against the sampled grid, and evaluates the resulting boundary and
interior vertices on the surface. Swept and swung surfaces use evaluated
profiles and trajectories with the native extrusion frame and no caps.
The swept profile is interpreted in YZ for travel along +X. For swung
surfaces the trajectory is in XZ and the profile supplies height and radial
offset in the local frame. `NurbsSet` matches equivalent clamped edge
control curves, including reversed edge order, and synchronizes subdivisions
without adding renderable occurrences.

The native defaults cap order at 32, control points at 262,144, samples and
vertices at 1,048,576, and indices at 2,000,000. Working storage is bounded to
256 MiB and retained mesh storage to 128 MiB by default. Trim contours allow
up to 1,024 sampled points in total. Trimming uses FP32 parameter vertices in
the contour triangulator, so extremely small or narrowly separated boundaries
may reach its precision limit. Boundary coordination requires equivalent
control curves and normalized knots. Different representations of the same
geometric edge, including different knot refinements, can require authored
matching tessellation. Tessellation is fixed and view-independent.

## Coordinate systems and scenes

Include `<sulfur/math.h>` and link `//:sulfur_math_native` for native coordinate and reference-frame mathematics. Include `<sulfur/scene.h>` and link `//:sulfur_scene` for native scene construction and instance evaluation. Scene depends on native Math and neutral mesh declarations in `<sulfur/mesh.h>`. Format importers translate into the same scene types. `<sulfur/format/scene.h>` remains a forwarding header. Existing scene and animation function names remain available, and direct Graphics calls use the existing Vulkan APIs independently of Scene.

### Coordinate conventions

Angles are radians. All built-in charts map to a right-handed Cartesian embedding. For the angular charts the azimuth follows +X toward +Y viewed from +Z. This mathematical axis convention gives cylindrical height and geographical north the +Z axis. Choose scene orientation separately with a frame rotation. Lengths use the units of the chart, which are separate from a reference frame's scale. A null chart denotes Cartesian 3D.

| Chart | Native order | Domain and equivalent values |
| --- | --- | --- |
| Cartesian 2D | X, Y | Finite coordinates in the XY plane. |
| Cartesian 3D | X, Y, Z | Finite coordinates in space. |
| Polar | Radius, azimuth | Radius ≥ 0. All azimuths are equivalent at radius zero. |
| Cylindrical | Radius, azimuth, height | Radius ≥ 0. Azimuth is indeterminate on the +Z/−Z axis. |
| Spherical | Radius, inclination, azimuth | Radius ≥ 0. Inclination is measured from +Z in [0, π]. Azimuth is indeterminate at either pole, and both angles are indeterminate at the origin. |
| Geodetic | Latitude, longitude, altitude | Latitude is measured from the equator in [−π/2, π/2]. Longitude is indeterminate at the poles. Altitude is along the outward normal of a caller-supplied ellipsoid of revolution. |

Azimuths and longitudes differing by a whole turn are equivalent. Inverse and normalization operations wrap periodic angles into [−π, π), with an inverse choosing zero for indeterminate angles. Geodetic equatorial and polar radii must be positive and use the same units as altitude. Spherical, oblate, and prolate ellipsoids are supported within FP64 range. To keep the inverse single-valued, altitude must exceed the negative of the shortest principal curvature radius. The center of the ellipsoid has no inverse. Near singularities, a stable physical position may have poorly determined angles and unavailable inverse derivatives.

Use `sulfur_coordinate_convert_f64` or `sulfur_coordinate_convert_bulk_f64` to map between charts with the same embedding dimension. A 2D frame can embed a chart in its own XY plane in 3D. Resolving into a planar target requires the point to lie in that plane within roundoff. FP32 entry points use FP64 intermediates and round on output. Convert into separate storage to preserve authoritative samples. Bulk conversion may write output before a failed item. Exact in-place conversion is supported when input and output strides match, and partial overlap returns an error.

Custom descriptors declare their native and embedding dimensions, callback availability, optional periods, and caller-owned context. Forward maps receive a native vector and write an embedding vector. Inverse maps receive an embedding vector and write a native vector. Normalization returns a native vector. Differential and metric callbacks receive a native point. Their row-major output shapes are embedding × native for the Jacobian, native × embedding for the inverse Jacobian, and native × native for the metric. Capabilities are queried with `sulfur_coordinate_supports`. A missing operation returns `SULFUR_STATUS_UNSUPPORTED`. Callbacks must fill every promised element on success and must not retain input or output pointers. Descriptors, period arrays, and user contexts must outlive their callers. Native calls are synchronous. The context-enabled bulk operation only partitions a custom mapping when the caller marks its callbacks thread-safe. General dimensions are supported by the Math mapping APIs. Scene placement accepts two or three native and embedding components.

Position mapping, local displacement and velocity, unit direction, normal, and local measure use different operations. The Jacobian maps displacements and coordinate rates. Normal conversion uses the inverse transpose. The metric gives local length, area, and volume for supplied tangent vectors. It does not compute a global geodesic. Nonlinear native acceleration and generalized forces return unsupported. Reference-frame kinematics can add frame motion to velocities and Cartesian accelerations when the application supplies homogeneous matrix derivatives. Derivative matrices must have a zero bottom row. The optional second-derivative pointer is null when acceleration is not requested.

### Scene assets and frames

Use `sulfur_scene_instance_set_axes` to choose the axes and meters per unit for an instance. Scene evaluates the authored transforms under that conversion and then applies the application-defined root. Read the root with `sulfur_scene_instance_get_root_f64` and the presented convention with `sulfur_scene_instance_get_axes`. For assets without declared axes, Scene uses +X, +Y and +Z.

Build a native asset with `sulfur_scene_create`. Add mesh, camera and light resources, then create definitions with `sulfur_scene_add_definition`. A definition owns its name and material-index array. Its address stays stable across insertions and authoring edits. Names and material-index arrays returned through a definition are borrowed until the next edit or removal. Mesh arrays, decoded images, coordinate systems, frames and callback contexts remain borrowed from their resource owners.

Use `sulfur_scene_add_definition_child` to connect definitions in a directed acyclic graph. Duplicate edges are distinct uses. `sulfur_scene_instantiate` expands the graph into parent-first occurrence slots under the requested parent. Late edges expand only branches of existing occurrences that reference the edited definition. Removing an edge removes its expanded branches, and removing an occurrence removes its subtree. A definition with remaining references returns `SULFUR_STATUS_RESOURCE_BUSY` on removal. Native definition, edge and occurrence IDs are local and never recycled. A removed occurrence leaves a slot that can be checked with `sulfur_scene_occurrence_exists`. Expansion defaults to a depth of 256 and 1,048,576 occurrence slots, including removed slots. Set different limits before adding definitions. Invalid relationships and allocation failures leave the authored hierarchy usable.

`sulfur_scene_add_node` creates a definition and its first occurrence in one call. `sulfur_scene_add_occurrence` reuses a Scene-owned definition pointer or copies an external descriptor into a new definition. Use the ID API to share a temporary descriptor across placements. `sulfur_scene_copy_definition` makes an independent definition and can copy each reachable definition once while preserving repeated edges within the copy.

`sulfur_scene_get_asset` seals the authored topology. Instances retain native assets and can outlive disposal of the original Scene builder handle. Imported and application-authored flat assets remain borrowed and must outlive their instances.

Use the `sulfur_scene_instance_*` hierarchy operations to add definitions, instantiate
or remove occurrences, reparent occurrences, and add, remove or replace lists of
definition children. An operation validates its proposed hierarchy before publishing.
Unaffected definitions and occurrences keep their IDs and instance overrides.
Shared child changes update all applicable occurrences in that instance.
`sulfur_scene_instance_get_source_asset` returns the original authored asset.
`sulfur_scene_instance_get_asset` returns the current topology as a borrowed view
valid until the next structural change. Observe topology changes with
`sulfur_scene_instance_structure_revision`. The existing Graphics scene renderer
updates its occurrence mapping after edits, shares mesh uploads, and retains
resources used by frames that are still in flight.

Each instance starts with authored defaults. Its definition edits override those defaults for every occurrence of that definition. Explicit occurrence overrides take precedence, and parent transforms and visibility resolve last. A definition's mutable matrices, placement, visibility, mesh, material assignments, morph weights, and camera or light associations belong only to that instance. Changing a mesh binding preserves unrelated occurrence overrides and resets material and morph overrides for occurrences of that definition. Reset restores the authored native state. `sulfur_scene_instance_get_bounds` returns an FP64 world box from the mesh's stored local bounds. Deformed vertex bounds can be computed from deformed geometry through the Math bounds APIs.

An enabled placement retains the supplied FP64 native position. Resolution selects a chart from the node placement, its assigned frame, or the scene default. Placement adds a converted translation to the local affine matrix. A node with an explicit frame resolves relative to that frame and the scene root. Its parent still controls hierarchy and inherited visibility. Without an explicit frame, the parent's world transform supplies the spatial basis. Reference-frame origins use the parent's chart, orientations use quaternions, and units scale into the parent's units. The optional motion matrix is applied in local frame space at the caller's explicit time. Compatible frames convert through their common ancestor to avoid large shared translation cancellation.

Legacy Cartesian instances use FP32 affine state. A coordinate placement, a frame association, or an explicit FP64 transform enables FP64 spatial evaluation. `sulfur_transform_spatial_f64` composes translation, center, rotation, oriented scale, and the inverse center shift. `sulfur_scene_instance_get_render_transform` subtracts a caller-supplied world origin in FP64 before narrowing the result to FP32 for Vulkan. Resolution is limited by the precision of the authoritative world representation. Local offsets smaller than its FP64 spacing cannot be recovered from an already rounded absolute position.

Evaluate with `sulfur_scene_instance_update_at` after modifying state. Unchanged frame-free scenes return immediately. A dirty node and its descendants are reevaluated in parent order. Advancing time invalidates moving frames and their dependents. Increment a frame's revision after changing its published data or motion parameters. Increment the placement revision and set it again, or call `sulfur_scene_instance_invalidate`, after edits to a borrowed chart or geometry. GPU mesh uploads remain explicitly managed by the application. Read resolved state after a successful update. Serialize authoring and access to each mutable instance. Separate threads may retain a published native asset for their own instances while a caller holds it alive.

Mesh placement leaves vertex data Cartesian. For nonlinear vertex coordinates, call `sulfur_geometry_map_coordinates` with native FP64 samples and caller-owned position, index, normal, and tangent output arrays. The mapper handles differential normals and tangents, flips winding for a consistently orientation-reversing mapping, rejects singular or mixed-orientation indexed samples, and recomputes bounds. It maps an existing tessellation. Callers choose sufficient tessellation for curvature and split surfaces across discontinuities.

Tracks target occurrences by default. Set the scope to `SULFUR_ANIMATION_DEFINITION` to animate shared definition state. Native clips can combine both scopes and preserve untargeted overrides. Occurrence mapping and explicit definition mapping are supplied separately in an animation sample. Automatically matching named external clips uses the existing occurrence binding API. A skin authored with definition identities resolves each joint within the nearest enclosing occurrence subtree that contains it. Ambiguous matches return an error. Imported skins keep their original occurrence bindings.

`sulfur_animation_apply_position` and `sulfur_animation_apply_definition_position` select the same native, Cartesian, periodic, spherical-direction, or application callback interpolation policies. Frame evaluation follows the regular Scene update path. With one definition and multiple occurrences, X3D-style DEF/USE placements can share authored and animated state without independent property copies. The X3D runtime connects these instance-level edits through typed ROUTEs in document-local scopes.

Graphics can draw one resolved occurrence with `sulfur_graphics_draw_scene_mesh`, using its effective visibility and camera-relative transform. Upload each mesh once and reuse it across occurrences. The occurrence material helper creates variants with shared vertex, index and image allocations. Give independently deformed occurrences their own existing mesh deformers, and prepare a new deformer when an occurrence uses a different mesh. Use the same occurrence IDs, world transforms and FP64 boxes with the existing Math intersection and collision APIs. The Scene architecture audit checks native target dependencies and runs the headless machinery example without a Vulkan driver.

### Examples and performance

```bash
bazel run //examples/math:coordinates
bazel run //examples/scene:shared_hierarchy
bazel run //examples/graphics:showcase -- --demo procedural_forest
bazel run //examples/graphics:showcase -- --demo shared_buildings
bazel run //examples/graphics:showcase -- --demo shared_animation
bazel run //examples/graphics:showcase -- --demo mixed_coordinates --headless --frames 3
bazel run //examples/graphics:showcase -- --demo planetary_frames --headless --frames 3
bazel run //examples/graphics:showcase -- --demo custom_coordinates --headless --frames 3
bazel run -c opt //benchmarks:benchmark -- coordinate-spherical coordinate-geodetic scene-dynamic scene-full --size extreme --backend native-single --backend native-multi --backend sulfur-math --threads 4
bazel run -c opt //benchmarks:lighting_bench -- --large-world
```

Omit the headless options for interactive rendering. The mixed-coordinate example uses one marker definition and one uploaded mesh at four independent positions in three frames. Tab selects a marker, Up and Down select a native component, and Left and Right change it. The planetary example uses the existing FP64 N-body solver in a planet-centered frame and applies a rotating geodetic surface frame. The custom example implements parabolic shear in application callbacks and uses it for placement and a tessellated surface.

In the forest and building examples, **S** changes a shared component, **I** changes the selected occurrence, **Tab** selects it, and **R** resets the scene. Use **+** and **−** to change the number of trees. The animation example shows synchronized deformation on the left and independent phases on the right. Use **Space** to pause or resume and **R** to reset playback time.

#### Shared Scene measurements

```bash
bazel run --config=release //benchmarks:benchmark -- shared-machinery shared-buildings shared-deep shared-mixed shared-animated --size extreme --backend native-single
bazel run --config=release //benchmarks:fbx_benchmark -- --shared-occurrences
```

The CPU benchmark verified all five workloads at each scale. These optimized-run medians include authoring, expansion, structural edits, instance construction, evaluation and destruction. The runner reports those phases individually. The mixed workload includes the initial promotion of the full instance from Cartesian FP32 to FP64.

| Occurrences | Machinery | Building components | Ten-level hierarchy | Mixed coordinates | Shared and independent animation |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 100 | 0.0106 ms | 0.0102 ms | 0.0107 ms | 0.0157 ms | 0.0115 ms |
| 1,000 | 0.0894 ms | 0.0837 ms | 0.0829 ms | 0.4770 ms | 0.1031 ms |
| 10,000 | 0.9018 ms | 0.8444 ms | 0.7844 ms | 5.1427 ms | 1.0170 ms |
| 100,000 | 39.181 ms | 35.875 ms | 35.908 ms | 64.415 ms | 42.659 ms |

At 100,000 machinery occurrences, the last measured phases were 0.003 ms for definitions, 12.689 ms for expansion, 3.556 ms for adding and removing a live edge, 14.784 ms for instance creation, 0.001 ms for a sparse transform update, 3.444 ms for the shared edit, and 4.266 ms for destruction. The instance owned 19,000,728 bytes and the asset owned 39,849,200 bytes with reserved capacity and retired slots. Its one mesh retained 48 borrowed bytes of positions and indices across all four scales.

The Vulkan benchmark measured 181,168 bytes for one FBX mesh and two shared images, two buffer allocations, and 124,352 uploaded bytes at every scale. The runtime allocation below excludes the asset and GPU memory. Peak process RSS for this run was 225,596 KiB. The larger two cases limited recorded draws to 4,096 per frame and verified the rendered pixels after submission.

| Occurrences in Scene | Draws per frame | Scene-owned instance bytes | Scene preparation | Mesh upload | Mean warm frame | Destruction |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 100 | 100 | 16,924 | 0.040 ms | 2.592 ms | 0.181 ms | 3.113 ms |
| 1,000 | 1,000 | 165,424 | 0.205 ms | 2.370 ms | 1.480 ms | 3.612 ms |
| 10,000 | 4,096 | 1,650,424 | 2.167 ms | 2.601 ms | 6.577 ms | 6.783 ms |
| 100,000 | 4,096 | 16,500,424 | 27.977 ms | 2.986 ms | 6.506 ms | 10.509 ms |

Alternating before-and-after runs of the existing Scene evaluator found the 262,144-node sparse update improved from 182.298 µs to 0.405 µs for 16 affected nodes. Tracking each subtree's last descendant let the existing parent-first traversal stop after the affected range. An unchanged scene stayed at 0.030 µs, full invalidation improved from 6.170 to 5.980 ms, and time-dependent frame evaluation went from 7.189 to 7.468 ms.

Use the context-enabled bulk API from `//:sulfur` for the existing measured native strategy selection. The benchmark compares native single-threaded and multithreaded conversion and uses the existing Vulkan Compute affine point path to evaluate transfer costs for the Cartesian workload. Nonlinear built-in charts and custom callbacks execute natively. Applications with a matching Vulkan program can submit it through the existing Compute API and are responsible for validating its equivalence to their callbacks.

The optimized benchmark verified 27 backend runs in each of four presets, from 256 to 1,048,576 positions and up to 262,144 scene nodes. The largest run produced the following medians on this machine. The parent-first baseline reproduces the old Cartesian traversal without Scene's incremental cache.

| Workload | Native single or parent-first baseline | Four CPU workers | Sulfur Math or Scene |
| --- | ---: | ---: | ---: |
| Cartesian, 1,048,576 positions | 2.86 ms | 1.89 ms | 5.42 ms, existing Vulkan affine path |
| Spherical, 1,048,576 positions | 62.64 ms | 16.09 ms | 17.96 ms, native strategy |
| Geodetic, 1,048,576 positions | 66.15 ms | 16.81 ms | 18.90 ms, native strategy |
| Static scene, 262,144 nodes | 6.78 ms | — | 0.0005 ms, zero nodes evaluated |
| Sparse change, 262,144 nodes | 6.84 ms | — | 0.193 ms, 16 nodes evaluated |
| Full invalidation, 262,144 nodes | 6.72 ms | — | 6.16 ms |
| Moving frames, 65,536 affected nodes | — | — | 7.19 ms |

Peak process RSS for the extreme suite was about 433 MiB, including setup, coexisting benchmark buffers and device allocations. At one million Cartesian positions, the existing Vulkan path used two reported participants, two partitions and two submissions. It reported 48 MiB of upload and about 115 MiB peak device allocation, with about 2.38 ms upload and 2.19 ms readback. That workload favored native execution. The maximum measured absolute analytical error in the largest geodetic conversion was about 7 × 10⁻¹⁰ chart length units.

The Vulkan large-world benchmark matched pixels exactly between equivalent scenes at the origin and a world offset of 10¹². It rendered 128 draws in 6.15 and 6.19 ms respectively, including submission and wait, and verified 589,824 bytes of FP32 pixel readback per case. These are workload-specific measurements.

## Windowing

Link the `//:sulfur_window` Bazel target and include `<sulfur/window.h>`. A window context owns one Wayland connection and can hold multiple independent windows. Create it with `sulfur_window_context_create`, create windows with `sulfur_window_create`, process events with `sulfur_window_poll_events` or `sulfur_window_wait_events`, and destroy each window before destroying the context. Destroying a context also destroys any windows still owned by it. Close requests set `sulfur_window_should_close`; they do not destroy a window or close other windows.

A close request stops submissions for the window, cancels active window frames and input capture, and publishes one close event. Call `sulfur_window_destroy_checked` or `sulfur_window_context_destroy_checked` to receive cleanup status. If a borrowed Graphics resource keeps cleanup busy, release it and retry with the returned owner pointer. Wayland presentation uses swapchain maintenance presentation fences when supported. The compatibility path tracks image reacquisition to retire old swapchains during rendering and checks queue idle at final teardown. Queue idle does not provide the presentation-resource lifetime guarantee of a presentation fence. Set `SULFUR_WSI_TRACE=1` before launching a client to log swapchain generations, submissions, image indices, fence waits, and close and cleanup operations to standard error.

Pass `NULL` as the window configuration for the defaults: title `Sulfur`, 1280 by 720 logical content pixels, resizable, decorated, and initially visible. To override individual values, call `sulfur_window_config_default`, change the desired fields, and pass the resulting structure. Set `decorated` to `false` for a borderless request. On the XDG fallback path, Windowing requests server-side decorations through `xdg-decoration` and draws its own title bar and controls when the compositor selects client-side decorations or does not support that protocol. This fallback needs Vulkan Wayland presentation, subsurfaces, and an installed TrueType sans-serif font. A compositor can override a borderless request; the effective `decorated` state reports its decision. Configuration structures supplied to `sulfur_window_create` must have nonzero width and height. Minimum and maximum dimensions use zero for no constraint; `sulfur_window_set_size_limits` can update them later. Use `sulfur_window_get_requested_info` for requested properties and `sulfur_window_get_info` for compositor-confirmed properties, including effective `decorated` state, logical content size, framebuffer content size, scale, fullscreen, and maximized state. `outer_width` and `outer_height` include client-side decorations, equal the content size for borderless windows, and are zero when the compositor owns decorations because Wayland does not expose its frame size. Visible windows receive an initial solid-color Vulkan frame before application drawing begins.

Each window owns a default pane that follows its logical content size. Additional panes are independent rectangles in logical coordinates, relative to the upper-left content corner. Their bounds may overlap or extend beyond the window. New panes with default configuration cover the window's current logical content and receive a stacking order above existing panes. Panes can be moved, resized, reordered, and hidden without changing other panes. The default pane cannot be destroyed separately. Graphics clips pane drawing to pane bounds and composites visible panes by stacking order.

Call `sulfur_window_request_size(window, width, height)` between frames to request a new logical content size. Dimensions must be positive and within the configured size limits. A fixed-size window can be resized by the application. Requests made while the compositor controls the size, such as in fullscreen, are applied within the current limits when the window returns to an ordinary windowed state. A later size request replaces the pending one. Read the last requested dimensions with `sulfur_window_get_requested_info` and the current content dimensions with `sulfur_window_get_info`. A size change uses the existing `SULFUR_WINDOW_CONFIGURED` event.

Enumerate displays with `sulfur_window_display_count` and `sulfur_window_get_display`. The calls read the context's current output list. Process window events to observe hotplug and mode updates. Indices can change as outputs come and go. IDs stay valid for a connected output in that context. Names and descriptions can be empty, and zero mode dimensions or refresh indicate unavailable data. Mode dimensions are in physical pixels as reported by the compositor, refresh is in millihertz, and scale is the advertised integer buffer scale. These values describe the display. Use window info for rendering and layout dimensions.

Pass a display ID to `sulfur_window_set_fullscreen_display` before calling `sulfur_window_set_fullscreen` to prefer that display. Changing the preference while fullscreen is requested sends the preference for the current fullscreen window as well. Pass zero to let the compositor choose. Sulfur also lets the compositor choose when the preferred display disconnects before a later fullscreen request. The compositor decides where fullscreen is placed and controls physical display modes and desktop positioning.

Compare decorations with `bazel run //examples/graphics:showcase -- --demo window --native`, `--sulfur`, or `--borderless`. Omit the decoration flag for Automatic. Use `--frames N` for a finite run. The example uses the same content and keyboard actions in every mode. Press M to maximize or unmaximize, F to toggle fullscreen, N to minimize, or Q to close.

`sulfur_window_config.decoration_mode` accepts `AUTO`, `LIBDECOR`, `SULFUR`, and `NONE` under the `SULFUR_WINDOW_DECORATION_` prefix. `AUTO` and `LIBDECOR` both prefer native decorations and can fall back to Sulfur-rendered Vulkan decorations. An explicit mode takes precedence over `decorated`. Automatic with `decorated = false` keeps the borderless request. The Wayland compositor has final authority over server decorations. `app_id` selects the Wayland application ID at creation.

Native mode negotiates compositor decorations when the compositor supports `xdg-decoration`. Otherwise it uses libdecor's standard initialization and plugin selection. Sulfur checks for client frame activity before presenting. Requested policy and effective provider are available through `sulfur_window_get_requested_info` and `sulfur_window_get_info`. Fullscreen can suppress decorations.

Use `sulfur_window_set_application_icon` to supply a compositor icon for a native window through Wayland's `xdg-toplevel-icon-v1`. It copies straight-alpha sRGB RGBA8 pixels and centers rectangular images on a transparent square. Pass `NULL` to restore the compositor's default icon. The change takes effect on the next surface commit, normally when the window presents. The API returns `SULFUR_STATUS_UNSUPPORTED` when the compositor or active decoration backend lacks the required support. Desktop launchers use the desktop entry associated with `app_id`. Sulfur-drawn title bars use `sulfur_window_set_title_icon`.

Building the Linux Window library uses the system `libdecor-0` development headers discovered through pkg-config. The runtime library is optional. Sulfur reports backend startup failures and the selection of the Vulkan fallback. Graphics allocation and presentation errors propagate to the caller.

libdecor 0.2.5 exposes the frame's requested visibility and does not expose
the active plugin or confirm that title-bar pixels were drawn. Sulfur waits
for the initial configure, applies the requested visibility, and uses
decoration activity reported by the frame when selecting a provider.
When client decoration activity cannot be observed and the compositor
provides no decorations, Sulfur releases the managed frame and starts its
Vulkan decoration backend on a fresh Wayland surface.

Run `bazel test //tests/unit:window_test //tests/integration/window:window_test` for Window integration and pane checks. Set `SULFUR_TEST_WAYLAND_DISPLAY` to a test compositor for the native part of `//tests/integration/graphics:visual_examples_test`. Set `SULFUR_TEST_REQUIRE_LIBDECOR=1` when running the Window integration executable to require a confirmed libdecor client frame.

An event-driven window can end a frame with `sulfur_window_frame_present`.
When it returns success with `presented` set to false, the window is still
ready for a subsequent frame. Keep the redraw pending and process window
events before retrying. This covers transient swapchain changes during a
fullscreen transition or resize.

Set a live presentation preference with `sulfur_window_set_presentation_preference`. The default `SULFUR_PRESENTATION_VSYNC` uses synchronized queued presentation. `SULFUR_PRESENTATION_LOW_LATENCY` prefers the latest eligible frame at refresh and falls back to the synchronized queue. `SULFUR_PRESENTATION_ALLOW_TEARING` prefers immediate presentation, then falls back to latest-frame or queued synchronization. The compositor still controls display timing.

`sulfur_window_get_presentation_info` reports the requested preference, the effective mode of the content swapchain, and whether configuration is pending. The effective mode is unconfigured until the first swapchain is ready. A preference change queues `SULFUR_WINDOW_CONFIGURED` for the next redraw and takes effect when the swapchain is updated during presentation. Use the Window owner thread for both calls. Direct Graphics presentation targets provide the corresponding `sulfur_graphics_target_set_presentation_preference` and `sulfur_graphics_target_get_presentation_info` calls. Offscreen targets return `SULFUR_STATUS_UNSUPPORTED`.

Wayland does not support application-controlled absolute desktop positions. The compositor chooses the final window size and may ignore maximize or fullscreen requests. Visibility changes to hidden and general restore requests for minimized windows return `SULFUR_STATUS_UNSUPPORTED`. Compositors that support xdg-shell suspension report when a window is suspended. The window exposes that state through `sulfur_window_info.minimized`.

## Input

Link `//:sulfur_input` and include `<sulfur/input.h>`. This target depends on Sulfur Event and can run without Vulkan, Windowing, or Runtime. Create a `sulfur_event_context` and `sulfur_event_loop`, create an Input context, initialize `SULFUR_INPUT_BACKEND_APPLICATION`, and attach Input to the loop. Subscribe to `sulfur_input_event_type` with `sulfur_event_on` or `sulfur_event_once`; collect native sources with the existing Event Loop and deliver queued events with `sulfur_event_loop_dispatch`. The application backend lets an application register virtual or remote input sources with an arbitrary number of controls and publish their events. `//examples/input:discovery` demonstrates the current API without a compositor or graphics device.

Device IDs increase for the lifetime of an Input context and do not silently refer to a different device after removal. Device descriptions copy name, manufacturer, persistent ID, and controls at registration. Enumeration and `sulfur_input_device_get` return borrowed string pointers, valid until that device is removed or the Input context is destroyed. Events contain IDs rather than borrowed device or window pointers; queued text and native byte payloads are copied and released after dispatch. State is updated before event publication, so a query may show an event that subscribers have not received yet. Key and button values are 0 or 1 after their first event; controls and focus with no observed state return `SULFUR_STATUS_RESOURCE_BUSY`. Relative controls are event data and return `SULFUR_STATUS_UNSUPPORTED` from `sulfur_input_state_get`. Contact and focus queries return the current state. Consuming an event does not undo its state change.

Input contexts and their state operations belong to the thread that created them. Create and use the attached Event Loop on that same thread. The caller owns the Event context and Event Loop; detach and destroy Input before destroying either. Duplicate attachments return `SULFUR_STATUS_RESOURCE_BUSY`; detaching an unattached Input context returns `SULFUR_STATUS_INVALID_ARGUMENT`. Input events are queued into the shared Event context. On queue saturation, Input retains state, records dropped event counts, and schedules retry with bounded Event Loop timer backoff. `sulfur_input_get_diagnostics` also reports timer registration failures. A later `SULFUR_INPUT_EVENTS_LOST` event reports the gap before `SULFUR_INPUT_STATE_SYNCHRONIZED`; subscribers should query current state after synchronization. Lost text, gestures, and relative movement cannot be reconstructed. Event `monotonic_ns` uses `CLOCK_MONOTONIC` unless the publisher provides a timestamp. `native_timestamp` is supplied by the source and its clock domain is source-specific; sequence numbers describe publication order in one Input context, not exact chronology across devices.

For native input, attach the Window context to the shared Event Loop, then call `sulfur_window_attach_input` with a borrowed Input context. Windowing registers the compositor's keyboard, pointer, and touch capabilities and publishes events with the matching `sulfur_window_info.id`. Pointer and touch coordinates are logical content coordinates. Windowing uses libxkbcommon to interpret the compositor's keymap for modifiers and repeat. Building Windowing requires the libxkbcommon development headers and library. Destroy the Window context or detach Input before destroying the borrowed Input context.

Register pane input handlers with `sulfur_pane_set_input_handler` and pass Input events to `sulfur_pane_route_input`. Use the default pane as the root to reach all panes in a native window. Handlers receive pane-local coordinates and can consume events or request pointer capture on press. Focused panes receive keyboard and text events. Use `sulfur_scene_document_runtime_input` in the handler to pass input to a scene document with the application's simulation time and the pane viewport.

Runtime applications can obtain the existing loop with `sulfur_runtime_get_event_loop`, attach Input to it, and subscribe with `sulfur_runtime_on`. Input needs no Runtime hooks. In on-demand mode, a subscriber may call `sulfur_runtime_request_render` during Dispatch; Runtime evaluates that request before Prepare and renders in the same tick. A request made during Render remains pending for the next eligible tick.

```bash
bazel run //examples/input:discovery
bazel test //tests/unit/input:input_test //tests/integration/input:event_loop_test //tests/integration/input:runtime_test
```

## Typed event connections

Use `sulfur_event_endpoint_add` to register an output and an input on an
Event context. The input supplies a receiver and owner. Connect them using
`sulfur_event_connect` with identical `sulfur_event_type` descriptor
addresses. Publish output values with `sulfur_event_publish` or inject
input values with `sulfur_event_send`. Dispatch through the existing
`sulfur_event_dispatch` queue. The creating thread owns connected endpoint
management and delivery. Existing publish/subscribe operations retain
their threading and dispatch behavior.

Each queue entry borrows its type descriptor until dispatch or context
destruction. Fixed values are copied, while owned variable-length values
supply copy, destruction, and retained-size callbacks. One copy is shared
across fan-out deliveries. Remove endpoints before releasing their owners.
Removal and disconnection invalidate queued deliveries without calling
their receivers. Duplicate connections return the existing ID.

Receivers publish forward through the queue and inherit the originating
FP64 timestamp. With `once_per_timestamp` enabled, root timestamps must be
nondecreasing and each connection delivers once at each timestamp. Cycles
are allowed and simultaneous deliveries use deterministic FIFO order.
Queue, endpoint, connection, retained byte, cascade and dispatch limits
bound the work. Ordinary subscriptions continue to receive their original
payloads and priorities.


## Audio

Sulfur Audio is an independent, platform-neutral subsystem. Link
`//:sulfur_audio` and include `<sulfur/audio.h>`. The target depends only
on Sulfur status reporting and Math Core, which supplies angles, vectors,
quaternions and coordinate conversions for spatial rendering. It builds and runs without Vulkan, Graphics,
Window, UI, Input, Scene, Compute, PipeWire or Wayland development headers,
audio hardware, or a running audio service. Audio failures do not affect
other Sulfur subsystems. The distribution stages it as `libsulfur-audio`
with the `sulfur-audio` pkg-config module, which requires `libsulfur-math`. The Linux PipeWire backend is a
separate target, `//:sulfur_audio_pipewire`, staged as
`libsulfur-audio-pipewire`. Applications that use the PipeWire backend need
`libpipewire-0.3.so.0` at run time.

### Implemented functionality

- `sulfur_audio_context_create` and `sulfur_audio_context_destroy` create
  and destroy an opaque Audio context. Contexts are independent and share no
  global state. Sulfur has no audio singleton or application object.
  Creating a context does not open a device, start playback or initialize
  another subsystem.
- `sulfur_audio_backend_initialize` activates a borrowed, immutable backend
  descriptor on a context. `sulfur_audio_backend_shutdown` releases it.
  `sulfur_audio_context_backend` returns the active descriptor or `NULL`.
  A context with no active backend remains valid. Shutting down a context
  without a backend succeeds and changes nothing.
- A context owns the state of its active backend. Destroying a context shuts
  the backend down first. The caller keeps each backend descriptor valid
  while it is active in a context. One descriptor can be active in several
  contexts, and each context receives separate backend state.
- Status codes reuse the existing `sulfur_status` values. `NULL` arguments and
  incomplete descriptors return `SULFUR_STATUS_INVALID_ARGUMENT`. A second
  initialization of an active context returns `SULFUR_STATUS_RESOURCE_BUSY`.
  A failed context allocation returns `SULFUR_STATUS_ALLOCATION_FAILED`
  and stores `NULL`. A backend initialization failure returns the backend's
  status. The context is left without a backend and can be initialized again.
- Callers serialize access to one context. Separate contexts can be used from
  separate threads.
- `sulfur_audio_device_refresh` asks the active backend for its devices and
  replaces the context's device snapshot. Read it with
  `sulfur_audio_device_count`, `sulfur_audio_device_at` and
  `sulfur_audio_device_get`. Each `sulfur_audio_device_info` has a
  backend-assigned `id`, a stable `name`, a human-readable `description`,
  the `SULFUR_AUDIO_DEVICE_PLAYBACK` and `SULFUR_AUDIO_DEVICE_CAPTURE`
  `directions` the device supports, and the `default_directions` for which it
  is the system default. Device strings are copied into the context and are
  borrowed until the next successful refresh, backend shutdown or context
  destruction. Refresh is a control operation and can block while the backend
  queries its service. A failed refresh returns the failure and keeps the
  previous snapshot. Without an active backend the snapshot is empty. An
  index past the end returns `SULFUR_STATUS_INVALID_RANGE`. An unknown device
  ID returns `SULFUR_STATUS_INVALID_ARGUMENT`. Backends never assign
  `SULFUR_AUDIO_DEFAULT_DEVICE` (0) to a device.
- Each refresh compares the new snapshot with the previous one and queues
  device events: `SULFUR_AUDIO_DEVICE_REMOVED` and
  `SULFUR_AUDIO_DEVICE_ADDED` with the device's directions, then
  `SULFUR_AUDIO_DEVICE_DEFAULT_CHANGED` with the new default device, or
  `SULFUR_AUDIO_DEFAULT_DEVICE` when none remains, and the directions whose
  default moved. The first refresh announces every device.
  `sulfur_audio_device_poll_event` returns the next event. A backend that
  watches its service tells the context when devices or defaults change, and
  the next poll refreshes the snapshot first, so an application that polls
  once per frame sees hot-plugging without calling refresh. A failed refresh
  queues nothing and the next poll retries it. Backend shutdown discards
  pending events.
- `sulfur_audio_playback_create` opens a stopped playback stream on the
  active backend from a `sulfur_audio_playback_desc`: the
  `SULFUR_AUDIO_DEFAULT_DEVICE` or a playback device from the snapshot, the
  stream's `sulfur_audio_format`, and the number of frames the stream queues
  ahead of the device. `sulfur_audio_stream_start` and
  `sulfur_audio_stream_stop` start and pause the device, and
  `sulfur_audio_stream_destroy` closes the stream. These are control
  operations and can block. Streams belong to their context: backend shutdown
  and context destruction destroy the remaining streams. Without a backend, or
  with a backend that has no playback, creation returns
  `SULFUR_STATUS_UNSUPPORTED`. An invalid description, an unknown device or a
  capture-only device returns `SULFUR_STATUS_INVALID_ARGUMENT`.
- `sulfur_audio_stream_write` queues samples from a buffer view and reports how
  many frames fit; `sulfur_audio_stream_writable` reports the free space. One
  producer thread writes while the device consumes. Writes neither block nor
  allocate, and convert the source's sample type and layout into the stream
  format. A source with another sample rate or other channel positions
  returns `SULFUR_STATUS_UNSUPPORTED`. The device plays silence when the
  queue runs empty. Stopping keeps queued frames.
  `sulfur_audio_stream_get_format` returns the stream format.
- `sulfur_audio_stream_get_state` reports `SULFUR_AUDIO_STREAM_STOPPED`,
  `SULFUR_AUDIO_STREAM_RUNNING` or `SULFUR_AUDIO_STREAM_DISCONNECTED`. A
  stream on a named device is disconnected when a refresh no longer lists the
  device for its direction, or when the backend reports that it lost the
  stream. A stream on `SULFUR_AUDIO_DEFAULT_DEVICE` follows the default.
  `sulfur_audio_stream_reconnect` reopens the stream on a device from the
  snapshot or the default device, keeping its format, queue, timeline and
  clock, and restarts it if it was running. It can also move a working
  stream. If reopening fails the stream stays disconnected; start and stop
  still record the request, which the next successful reconnect applies.
  `sulfur_audio_stream_get_device` returns the device the stream targets.
  Reconnect is a control operation and can block.
- `sulfur_audio_capture_create` opens a stopped capture stream from a
  `sulfur_audio_capture_desc` with the same fields: the default device or a
  capture device from the snapshot, the format the application reads, and
  the number of frames the stream holds before the application reads them.
  Start, stop and destroy work as for playback. A playback-only device
  returns `SULFUR_STATUS_INVALID_ARGUMENT`, and a backend without capture
  returns `SULFUR_STATUS_UNSUPPORTED`.
- `sulfur_audio_stream_read` copies captured frames into a buffer view,
  converting to its sample type and layout, and reports how many it copied.
  `sulfur_audio_stream_readable` reports how many are waiting. One consumer
  thread reads while the device produces, and neither side blocks or
  allocates. When the application falls behind and the queue is full, the
  device's newest frames are dropped and counted in the clock's
  `dropped_frames`. Writes on a capture stream, and reads on a playback
  stream, return `SULFUR_STATUS_INVALID_ARGUMENT`.

### Clock and scheduling

Each stream has a timeline of frames that starts at 0 when the stream is
created and counts every frame the device renders, including the silence it
plays when the queue runs empty. Audio uses the timebase that Event Loop,
Runtime and Input already share: nanoseconds of the system monotonic clock,
`CLOCK_MONOTONIC` on Linux. Audio reads no clock itself. The backend reports
when each device buffer reaches the output, and callers pass in their own
monotonic times, such as a Runtime tick time or an Input event's
`monotonic_ns`. Audio does not depend on Event, Runtime or Graphics.

`sulfur_audio_stream_get_clock` reads a `sulfur_audio_clock` without
blocking: `frame` and `monotonic_ns` pair the first frame of the most recent
device buffer with the time it reaches the output, `rendered_frames` counts
frames the device has taken, `write_frame` is the next frame a write queues,
and `timed` stays false until the backend has reported timing.
On a capture stream the timeline counts captured frames: `frame` and
`monotonic_ns` pair the first frame of the most recent device buffer with
the time it entered the input, `rendered_frames` counts frames the device
has delivered, `write_frame` is the next frame a read returns, and
`dropped_frames` counts frames lost to a full queue.
`sulfur_audio_clock_frame_at` converts a monotonic time to the frame heard
at that time, and `sulfur_audio_clock_time_at` converts a frame to the time
it is heard. Both extrapolate at the stream's sample rate and assume the
stream keeps playing. Results before frame 0 or time 0, or past the 64-bit
range, return `SULFUR_STATUS_INVALID_RANGE`, as do conversions before the
clock is timed.

To keep pictures and sound together, read the clock once per frame and ask
for the audio frame heard when the picture will be presented, or the time a
scheduled frame will be heard.

`sulfur_audio_stream_write_at` schedules samples to start at a timeline
frame. Silence fills the gap after the queued frames. Samples scheduled
before `write_frame` are late: their leading frames are dropped so the rest
stays on its frames. `frames_consumed` counts dropped and queued source
frames. It is 0 while the gap does not fit into the queue yet, and the gap
that fits is queued as silence. A plain `sulfur_audio_stream_write` after an
underrun continues at the device position, so it plays late instead of
dropping samples. Like writes, the clock and scheduling calls neither block
nor allocate.

### Offline rendering

`sulfur_audio_offline_backend` is a backend without a device that renders
playback streams into buffers as fast as the caller asks, faster than real
time. It is part of `//:sulfur_audio` and needs no audio service or
hardware. It reports no devices and opens streams on
`SULFUR_AUDIO_DEFAULT_DEVICE`. Streams use the same queue, writes,
`write_at` scheduling and clock as device streams.

`sulfur_audio_offline_render` takes the next `destination->frames` frames
of a started offline stream's timeline into a buffer view, as a device
would: queued frames first, then silence. The destination needs the stream's
sample rate and channel positions and may use another sample type or layout,
which is converted. Each call advances `rendered_frames` and the timeline,
so `write_at` frames keep their meaning. Offline streams report no device
timing: their clock stays untimed, and frame N is heard at N divided by the
sample rate seconds into the render. Like a device, a render consumes the
queue on one consumer thread while one producer writes, and it neither
allocates nor blocks. A stopped stream returns
`SULFUR_STATUS_INVALID_ARGUMENT`, a stream of another backend returns
`SULFUR_STATUS_UNSUPPORTED`, and a destination with another sample rate or
other channel positions returns `SULFUR_STATUS_UNSUPPORTED`.
`sulfur_audio_offline_capture` delivers a buffer view to a started offline
capture stream, as a microphone would, so tests and tools can feed recorded
or generated samples through the capture path.
`//tests/unit/audio:audio_test` covers offline rendering and capture, and the
distribution consumer renders a scheduled tone through it.

### Formats and buffers

`sulfur_audio_format` describes uncompressed sample data: a
`sulfur_audio_sample_type`, an interleaved or planar
`sulfur_audio_sample_layout`, a sample rate in frames per second, and up to
`SULFUR_AUDIO_MAX_CHANNELS` (64) channels with a `sulfur_audio_channel`
position each. Sample types are `U8`, `S16`, `S24` (three packed bytes),
`S24_32` (24 bits sign-extended in 32), `S32`, `F32` and `F64`, all in native
byte order. Integer samples map to the range -1 to 1 by dividing by 2 to the
power of the bit depth minus one; `U8` is offset by 128. The positions cover
the speaker layouts used by IAMF and OAR, up to 22.2 with wide, top-side and
bottom speakers and a second LFE. `SULFUR_AUDIO_CHANNEL_UNPOSITIONED` marks channels
without a speaker position, such as Ambisonics components or discrete
outputs, and may repeat. Other positions may appear once.
`sulfur_audio_format_validate`, `sulfur_audio_format_equal`,
`sulfur_audio_sample_size`, `sulfur_audio_format_frame_size` and
`sulfur_audio_format_storage_size` check formats and compute sizes with
overflow checks. Formats describe sample data only. Compressed audio
belongs to the Format subsystem.

`sulfur_audio_buffer_create` allocates an owned buffer of silent samples for
a fixed number of frames. Planar buffers store their planes contiguously.
`sulfur_audio_buffer_get_view` describes its memory as a
`sulfur_audio_buffer_view`. A view borrows memory and can also describe
memory owned by an application or a platform backend: interleaved views use
`planes[0]` and planar views use one plane per channel. Destroy a buffer
only after its views are no longer used.

`sulfur_audio_buffer_view_slice`, `sulfur_audio_buffer_view_silence` and
`sulfur_audio_buffer_view_convert` neither allocate nor block, so real-time
code can use them. Conversion changes sample type and layout between
non-overlapping views with the same sample rate, channel positions and frame
count. Different rates or positions return `SULFUR_STATUS_UNSUPPORTED`,
because resampling and channel mixing are not implemented. Integer output
rounds to nearest and saturates, and NaN becomes silence. Create and destroy
buffers on the control side.

### Resources and sources

A `sulfur_audio_resource` holds immutable samples that many sources share.
`sulfur_audio_resource_create` copies a buffer view in its own format.
`sulfur_audio_resource_retain` adds a reference and
`sulfur_audio_resource_destroy` drops one; the last drop frees the samples.
`sulfur_audio_resource_get_view` returns a read-only view. Resources follow
the reference counting of Format images. Create, retain and destroy them on
the control side.

A `sulfur_audio_source` supplies samples. A resource source, from
`sulfur_audio_source_create_resource`, retains its resource and keeps its own
position, so several sources play one resource independently.
`sulfur_audio_source_set_looping` wraps it to frame 0 at the end. A
generator source, from `sulfur_audio_source_create_generator`, calls a
`sulfur_audio_generate_fn` with its position on the source timeline to
produce procedural samples in a format of its choice; a short generation ends
it. `sulfur_audio_source_read` converts into any sample type and layout with
the source's sample rate and channel positions, and a short read marks the
end. `sulfur_audio_source_seek` moves the position. Resource reads, seeks and
looping neither allocate nor block.

A stream source, from `sulfur_audio_source_create_stream`, plays samples
that arrive while it plays, such as a long file decoded a block at a time or
a network or synthesized feed. It owns a queue of the given number of frames
in its format. One producer thread calls `sulfur_audio_source_stream_write`,
which converts sample type and layout and reports how many frames fit, and
`sulfur_audio_source_stream_writable` for the free space, while one consumer
reads; neither side blocks or allocates. When the queue runs dry the source
plays silence and counts it in `sulfur_audio_source_stream_starved`, so a
late producer causes a gap, not an end. `sulfur_audio_source_stream_end`
marks the last write: once the queue drains the source reads short and ends,
and further writes return `SULFUR_STATUS_INVALID_ARGUMENT`.
`sulfur_audio_source_stream_clear` drops the queued frames and the end mark
so the producer can start over, for example after seeking its decoder; call
it from the consumer's side while the producer is idle. Stream sources play
forward: a seek ahead drops queued frames up to that position and a seek back
only moves the position count. They do not loop; the producer loops its
input instead.

`sulfur_audio_sound_create_stream` makes a sound over a new stream source
and `sulfur_audio_sound_get_stream` borrows that source for writing, or
returns `SULFUR_STATUS_UNSUPPORTED` for other sounds. A streamed sound has no
known duration, and its status reports `starved_frames`. Start, stop, pause,
pitch, ramps and spatial rendering work as for any sound. Generator reads are real-time safe when
the generator is. Callers serialize access to one source. Read sources on the
producer thread and pass the frames to `sulfur_audio_stream_write`,
`sulfur_audio_stream_write_at` or offline rendering. Audio generates and
plays procedural sound without any file format code.

### Resampling

A `sulfur_audio_resampler` converts a stream of samples from one sample rate
to another. `sulfur_audio_resampler_create` takes the input format and the
output rate; the ratio between them, times the largest pitch, stays within 64.
`sulfur_audio_resampler_process` consumes input frames of any sample type and
layout and produces output frames with the same channel positions at the
output rate, reporting how many of each it used. It keeps the input it still
needs between calls, so input and output can arrive in blocks of any size.
Passing `NULL` input only produces what the buffered input allows. Output frame
n samples input position n times the rate ratio, starting at input frame 0;
`sulfur_audio_resampler_latency` reports how many input frames past that
position it needs, and feeding that much silence after the end flushes the
tail. `sulfur_audio_resampler_set_pitch` scales the playback speed from above 0
up to `SULFUR_AUDIO_MAX_PITCH` (4), raising pitch and shortening duration
together. `sulfur_audio_resampler_reset` forgets the buffered input.

The filter is a band-limited windowed sinc (Blackman window, eight zero
crossings) whose cutoff follows the effective rate, so downsampling and
raised pitch filter out frequencies the output cannot hold. Weights are
normalized, so constant signals keep their level. Only create and destroy
allocate; process, pitch and reset neither allocate nor block.

### Sound objects

A `sulfur_audio_sound` is one independent playback and spatial occurrence.
Resources are the reusable definitions and sounds are their occurrences, as
in Scene. `sulfur_audio_sound_create` retains a resource, so any number of
sounds play one set of samples, each with its own schedule, position,
looping, gain and spatial state. `sulfur_audio_sound_create_generator` makes
a sound from a procedural generator. Create and destroy sounds on the control
side.

A sound runs on a caller timeline of frames at its sample rate, normally the
timeline of the playback stream it feeds. `sulfur_audio_sound_start`,
`sulfur_audio_sound_stop`, `sulfur_audio_sound_pause` and
`sulfur_audio_sound_resume` take timeline frames, so changes are
sample-accurate. Start uses source frame 0 or the position set by a seek while stopped and clears the stop,
pause and resume; a stop at or before the start cancels it; a resume
continues at the paused position. Frames already rendered take effect at the
next window. `sulfur_audio_sound_set_looping` loops resource sounds and
`sulfur_audio_sound_set_gain` sets a linear gain.

`sulfur_audio_sound_seek` moves a decoded sound to a source frame and resets
resampling history while preserving its scheduled playback state.

A sound plays at its source's sample rate until
`sulfur_audio_sound_set_sample_rate` moves its timeline to another rate, such
as the rate of the stream it feeds; that control call allocates a new
resampler. `sulfur_audio_sound_set_pitch` changes speed and pitch at any time
without allocating, as X3D `AudioClip` `pitch` does. A sound resamples only
when its rates differ or its pitch is not 1.

`sulfur_audio_sound_render` writes a window of the timeline into a buffer
view: the sound times its gain while it plays and silence otherwise.
`sulfur_audio_sound_mix` adds the same samples to an `F32` or `F64` view, so
several sounds share one buffer before `sulfur_audio_stream_write` or
offline rendering. Windows are consecutive; a gap advances the sound as if it
had been rendered, wrapping looping sounds and ending others.
`sulfur_audio_sound_get_status` reports `STOPPED`, `SCHEDULED`, `PLAYING` or
`PAUSED` at the end of the last window, the source frames played since the
start, and whether a non-looping source ended. Everything except create and
destroy neither allocates nor blocks, so a producer thread can render sounds
directly; callers serialize access to one sound. Control changes travel
through a command queue once one exists.

A `sulfur_audio_mixer` combines many sounds into one output.
`sulfur_audio_mixer_create` fixes its format and how many sounds it holds, so
mixing never allocates. `sulfur_audio_mixer_add` and
`sulfur_audio_mixer_remove` borrow sounds with the mixer's sample rate and
channel positions; a full mixer returns `SULFUR_STATUS_RESOURCE_BUSY`.
`sulfur_audio_mixer_render` mixes every sound in `F32` for a window of the
timeline, applies the gain from `sulfur_audio_mixer_set_gain` and converts into
the destination, so integer outputs saturate instead of wrapping. A sound that
fails keeps its silence in the mix, the others still play, and render returns
the first failure. Callers serialize access to a mixer and its sounds.

A `sulfur_audio_destination` is an output endpoint for rendering.
`sulfur_audio_destination_create_stream` feeds a playback stream,
`sulfur_audio_destination_create_buffer` fills a caller's buffer view from
frame 0, and `sulfur_audio_destination_create_callback` hands each rendered
block of a chosen format to a function, for example a Format encoder writing a
file, so Audio itself never touches file formats.
`sulfur_audio_destination_writable` reports the destination's next timeline
frame and how many frames it accepts now: a stream's write frame and free
queue space, a buffer's remaining frames, or no limit for a callback.
`sulfur_audio_mixer_render_to` renders up to `max_frames` of what the
destination accepts at that frame, so a producer thread keeps a stream full by
calling it whenever space opens. Stream and callback destinations render
through a block buffer allocated at creation; rendering does not allocate.
A callback runs on the rendering thread, so it is real-time safe only if the
callback is. A failing callback stops the render and returns its status.

Rendering records the playback lifecycle as events on the timeline.
`sulfur_audio_sound_poll_event` returns them oldest first:
`SULFUR_AUDIO_SOUND_EVENT_STARTED` when a start frame is reached, `PAUSED` and
`RESUMED` around a pause, `STOPPED` when a stop frame ends audible playback,
and `ENDED` when a non-looping source runs out. Each carries the frame where it
happened, so an adapter can report X3D `isActive`, `isPaused` and
`elapsedTime` exactly. A sound keeps the latest
`SULFUR_AUDIO_SOUND_EVENT_CAPACITY` (16) events and drops older ones. The
status reports `duration_frames`, the resource length, or 0 for generators.

`sulfur_audio_sound_set_spatial` stores a `sulfur_audio_sound_spatial`: a
position and direction in the listener's coordinate system, in metres, an
attenuation region of minimum and maximum distances in front of and behind
the sound, and whether to spatialize it. New sounds sit at the origin facing
+Z with minimums of 1 and maximums of 10. Spatial rendering and listeners are
planned; sounds validate and keep the state for them. X3D `Sound` and
`AudioClip` map onto sounds in the X3D format adapter: `location`,
`direction`, `minFront`, `minBack`, `maxFront`, `maxBack` and `spatialize`
onto the spatial state, `intensity` onto gain, `loop` onto looping, and the
clip times onto timeline frames, and `pitch` onto a pitch step at the
audio frame of the routed event.

Sound parameters animate on the timeline. `sulfur_audio_sound_ramp` moves
`SULFUR_AUDIO_SOUND_GAIN` or `SULFUR_AUDIO_SOUND_PITCH` in a straight line
from the value it has at `frame` to a new value over `frames` frames, and 0
frames makes a step at `frame`. `sulfur_audio_sound_ramp_spatial` does the
same for the position, direction and attenuation region; `spatialize` takes
its new value where the ramp starts, and a direction that would pass
through zero length takes the new direction. A frame already rendered means
the next window. A ramp replaces any ramps that start at or after its frame,
so a sound keeps up to `SULFUR_AUDIO_SOUND_RAMP_CAPACITY` (4) pending ramps
per parameter and another returns `SULFUR_STATUS_RESOURCE_BUSY`. Gain
follows its ramps sample by sample, pitch in steps of 256 frames, and the
spatial state at the end of each rendered window, which the renderer
already smooths across its blocks. `sulfur_audio_sound_set_gain`,
`sulfur_audio_sound_set_pitch` and `sulfur_audio_sound_set_spatial` cancel
the ramps of their parameter, and the getters return the value at the end of
the last window. Ramps neither allocate nor block.
`//tests/unit/audio:sound_test` covers sharing, scheduling, looping, gaps,
parameter ramps, streamed sounds, mixing and offline playback.

### MIDI instrument synthesis

A `sulfur_audio_synth` turns MIDI channel messages into samples without any
file format code. `sulfur_audio_synth_create` fixes the output format, the
number of voices and the capacity of its event queue.
`sulfur_audio_synth_send` queues one channel message at a timeline frame, in
nondecreasing frame order; a full queue returns
`SULFUR_STATUS_RESOURCE_BUSY` and system messages return
`SULFUR_STATUS_UNSUPPORTED`. `sulfur_audio_synth_render` renders consecutive
windows into any sample type and layout and applies each message at its exact
frame. `sulfur_audio_synth_advance` moves the timeline forward without output,
for seeking. `sulfur_audio_synth_generate` is a `sulfur_audio_generate_fn`, so
`sulfur_audio_sound_create_generator` turns a synth into a sound with gain,
pitch, lifecycle events and mixing; reset the synth with
`sulfur_audio_synth_reset` before starting that sound again.

It handles note on and off, program change, pitch bend over two semitones,
and controllers 7 (volume), 10 (pan), 11 (expression), 64 (sustain), 120 (all
sound off), 121 (reset controllers) and 123 (all notes off). Each General MIDI
program family has a waveform (sine, triangle, sawtooth, square or noise)
with an attack, decay, sustain and release envelope; channel 10 plays
percussion from tuned sines and noise. When every voice is busy, a new note
takes the oldest released voice, then the oldest voice. Noise comes from a
per-synth generator, so output is deterministic. Only create and destroy
allocate. Sample-based instruments such as SoundFont banks are planned.

Platform backends translate these descriptions at their boundaries. The
PipeWire column is implemented; the WASAPI and AAudio columns are planned:

| Sulfur | PipeWire (SPA) | WASAPI (`WAVEFORMATEXTENSIBLE`) | Android AAudio |
| --- | --- | --- | --- |
| `U8` | `SPA_AUDIO_FORMAT_U8` | PCM, 8 bits | none |
| `S16` | `S16` | PCM, 16 bits | `PCM_I16` |
| `S24` | `S24` | PCM, 24 bits | `PCM_I24_PACKED` |
| `S24_32` | `S24_32` | PCM, 32 bits with 24 valid | none |
| `S32` | `S32` | PCM, 32 bits | `PCM_I32` |
| `F32` | `F32` | IEEE float, 32 bits | `PCM_FLOAT` |
| `F64` | `F64` | IEEE float, 64 bits | none |
| Planar layout | `*P` formats | none | none |
| Channel positions | `SPA_AUDIO_CHANNEL_*` | `SPEAKER_*` mask | `AAUDIO_CHANNEL_*` mask |

### Processing graphs

A `sulfur_audio_graph`, declared in `<sulfur/audio/graph.h>` and part of
`//:sulfur_audio`, connects processing nodes the way Web Audio and X3D 4.0
Sound do, so one engine backs every format. `sulfur_audio_graph_create` takes
a `sulfur_audio_graph_desc`: the output `format`, whose sample rate and
channel positions every render uses, the `block_frames` the graph processes
at a time (`SULFUR_AUDIO_GRAPH_BLOCK_FRAMES`, 128, when 0), the most channels
a connection carries (`channel_capacity`, the output channel count and at
least 2 when 0), and how many nodes, connections and pending commands it
holds. The graph allocates everything it needs up front: node creation
allocates on the control thread, and rendering never allocates.

Every graph has one output node, `SULFUR_AUDIO_NODE_OUTPUT`, from
`sulfur_audio_graph_get_output`. `sulfur_audio_graph_create_sound` adds a
`SULFUR_AUDIO_NODE_SOUND` node that plays a borrowed `sulfur_audio_sound`
with the graph's sample rate, so resources, generators, streamed sounds,
schedules, pitch and gain ramps all feed the graph. The caller keeps the sound
alive while the graph exists. `sulfur_audio_node_get_info` reports a node's
kind and how many inputs and outputs it has.

`sulfur_audio_node_connect` routes an output of one node into an input of
another. An input sums every connection into it, and an output can feed any
number of inputs. Connecting twice changes nothing, a connection that would
close a cycle without a delay node returns `SULFUR_STATUS_INVALID_ARGUMENT`,
and a full graph
returns `SULFUR_STATUS_RESOURCE_BUSY`. `sulfur_audio_node_disconnect` removes
a connection.

`sulfur_audio_graph_render` renders a window of the graph's timeline into a
buffer view with the output's sample rate and channel positions, in any
sample type and layout. The graph processes whole blocks in dependency order
and keeps the rest of a block for the next window, so windows of any length
produce the same samples. A window that does not follow the previous one
starts a new block at its frame. `sulfur_audio_graph_generate` is a
`sulfur_audio_generate_fn`, so `sulfur_audio_sound_create_generator` turns a
graph into a sound for a mixer, a stream destination, or an object element
in the renderer, as X3D `SpatialSound` needs.

`sulfur_audio_node_destroy` disconnects a node and removes it from the
graph; the output node cannot be destroyed. The renderer hands the node back
to the control thread, which frees it during later graph calls or
`sulfur_audio_graph_collect`. Collect also reports how many destroyed nodes
the renderer has not released yet: keep a sound borrowed by a sound node
alive until that count reaches 0 or the graph is destroyed.

Scheduled source nodes play between a start and a stop frame on the graph's
timeline. `sulfur_audio_node_start` sets the start frame and clears the stop,
`sulfur_audio_node_stop` sets the stop frame of a started node, and a stop at
or before the start keeps the node silent. `sulfur_audio_node_get_state`
reports `SULFUR_AUDIO_SOUND_SCHEDULED`, `PLAYING` or `STOPPED` at the end of
the last rendered block; nodes without a schedule return
`SULFUR_STATUS_UNSUPPORTED`. `sulfur_audio_graph_create_constant` adds a
`SULFUR_AUDIO_NODE_CONSTANT` source that outputs its
`SULFUR_AUDIO_PARAM_OFFSET` parameter, 1 by default, for driving other
parameters.

Node parameters follow Web Audio `AudioParam` automation on the graph's
timeline of frames. `sulfur_audio_node_get_param_info` reports a parameter's
default, nominal range and whether it changes per sample or per block, and
`sulfur_audio_node_get_param` the value at the end of the last rendered
block. `sulfur_audio_node_set_param` cancels every scheduled change and sets
the value from the next block, which is how an X3D field event applies.
`sulfur_audio_node_set_param_at` steps to a value at a frame,
`sulfur_audio_node_ramp_param` ramps linearly or exponentially from the
previous event's frame and value to a value at a frame, and
`sulfur_audio_node_approach_param` moves exponentially toward a target from a
frame with a time constant in frames. An exponential ramp between values of
different signs or from 0 holds until its end frame. `sulfur_audio_node_cancel_param`
removes the changes at and after a frame. Each parameter holds
`SULFUR_AUDIO_PARAM_EVENT_CAPACITY` (16) future changes; another returns
`SULFUR_STATUS_RESOURCE_BUSY` until rendering passes the earlier ones.
Values are clamped to the nominal range. `sulfur_audio_node_connect_param`
adds a node's output, mixed down to mono, to a parameter sample by sample,
and `sulfur_audio_node_disconnect_param` removes it. A node or parameter a
node does not have returns `SULFUR_STATUS_UNSUPPORTED`.

Each node mixes the connections into its inputs with Web Audio channel rules,
set with `sulfur_audio_node_set_channel_config` and read with
`sulfur_audio_node_get_channel_config`. A `sulfur_audio_channel_config` holds
a `channel_count` and a count mode: `SULFUR_AUDIO_CHANNELS_MAX` uses the
largest connection, `CLAMPED_MAX` limits that to `channel_count`, and
`EXPLICIT` always uses `channel_count`. With
`SULFUR_AUDIO_INTERPRETATION_SPEAKERS`, mono, stereo, quad (L, R, SL, SR) and
5.1 (L, R, C, LFE, SL, SR) mix up and down with the Web Audio speaker
equations, such as stereo to mono at half of each side and 5.1 to stereo with
center and surrounds at -3 dB; other counts, and
`SULFUR_AUDIO_INTERPRETATION_DISCRETE`, copy channels by index and fill or
drop the rest. Nodes start at 2 channels, `MAX` and speakers, and the output
node is fixed at the output format's channel count with `EXPLICIT`, so its
channels follow the format's order. A setting a node fixes returns
`SULFUR_STATUS_UNSUPPORTED`.

`sulfur_audio_graph_create_splitter` adds a `SULFUR_AUDIO_NODE_CHANNEL_SPLITTER`
with one mono output per input channel, read discretely.
`sulfur_audio_graph_create_merger` adds a `SULFUR_AUDIO_NODE_CHANNEL_MERGER`
whose inputs are each mixed to mono and become the channels of its one
output. `sulfur_audio_graph_create_selector` adds the X3D `ChannelSelector`,
`SULFUR_AUDIO_NODE_CHANNEL_SELECTOR`, which outputs one channel of its input,
or silence when the input has fewer channels;
`sulfur_audio_node_select_channel` changes the channel.

Parameter values use Web Audio units: seconds for times, hertz for
frequencies, cents for detune and decibels for levels.
`sulfur_audio_graph_create_gain` adds the X3D `Gain` node,
`SULFUR_AUDIO_NODE_GAIN`, which multiplies every channel by
`SULFUR_AUDIO_PARAM_GAIN` sample by sample, 1 by default.
`sulfur_audio_graph_create_delay` adds the X3D `Delay` node,
`SULFUR_AUDIO_NODE_DELAY`, with a maximum delay of up to 180 seconds that
sizes its history once. `SULFUR_AUDIO_PARAM_DELAY_TIME`, 0 by default and at
most the maximum, delays each sample by a fractional number of frames with
linear interpolation. A cycle is allowed when it passes through a delay node,
as in Web Audio, so echoes and feedback networks work; a delay in a cycle
delays by at least one block, and a cycle without one returns
`SULFUR_STATUS_INVALID_ARGUMENT`.

`sulfur_audio_graph_create_oscillator` adds the X3D `OscillatorSource`,
`SULFUR_AUDIO_NODE_OSCILLATOR`, a scheduled source with a
`sulfur_audio_oscillator_type` of `SINE`, `SQUARE`, `SAWTOOTH` or
`TRIANGLE`. `SULFUR_AUDIO_PARAM_FREQUENCY`, 440 Hz by default and within the
Nyquist frequency, and `SULFUR_AUDIO_PARAM_DETUNE` in cents set its pitch
sample by sample. A `sulfur_audio_periodic_wave`, the X3D `PeriodicWave`, is
an immutable, reference-counted waveform from the cosine (`real`) and sine
(`imaginary`) coefficients of its harmonics, with the first entry, the
constant term, ignored. `sulfur_audio_periodic_wave_create` computes it once
on the control thread, normalized to a peak of 1 unless asked not to, and
`sulfur_audio_periodic_wave_retain` and `sulfur_audio_periodic_wave_destroy`
share it. `sulfur_audio_node_set_periodic_wave` plays it as the `CUSTOM`
type, and `sulfur_audio_node_set_oscillator` returns to a built-in type.
Square, sawtooth and triangle are periodic waves from the Web Audio Fourier
series, made once per graph. Each wave keeps 2048-sample tables with fewer
harmonics per octave, up to 1024, and an oscillator reads the richest table
whose harmonics stay below the Nyquist frequency, so waves do not alias.
Waves an oscillator stops using return to the control thread for release.

`sulfur_audio_graph_create_biquad` adds the X3D `BiquadFilter`,
`SULFUR_AUDIO_NODE_BIQUAD`, a second-order filter per channel with the Web
Audio coefficients from the Audio EQ Cookbook. Its
`sulfur_audio_biquad_type` is `LOWPASS`, `HIGHPASS`, `BANDPASS`,
`LOWSHELF`, `HIGHSHELF`, `PEAKING`, `NOTCH` or `ALLPASS`, changed with
`sulfur_audio_node_set_biquad`. `SULFUR_AUDIO_PARAM_FREQUENCY` (350 Hz),
`DETUNE`, `Q` (1) and `GAIN` (0 dB) follow the Web Audio meaning for each
type. The filter recomputes its coefficients once per block while the
parameters hold still and every sample while they move.
`sulfur_audio_node_biquad_response` fills the magnitude and phase at a list of
frequencies for the current type and the parameter values of the last
rendered block, with NaN outside 0 to the Nyquist frequency.

`sulfur_audio_graph_create_compressor` adds the X3D `DynamicsCompressor`,
`SULFUR_AUDIO_NODE_COMPRESSOR`. It follows the loudest channel's peak in
decibels and reduces it above `SULFUR_AUDIO_PARAM_THRESHOLD` (-24 dB) by
`SULFUR_AUDIO_PARAM_RATIO` (12), with a quadratic soft knee
`SULFUR_AUDIO_PARAM_KNEE` (30 dB) wide that starts at the threshold. The
reduction moves toward its target with `SULFUR_AUDIO_PARAM_ATTACK` (0.003 s)
when it deepens and `SULFUR_AUDIO_PARAM_RELEASE` (0.25 s) when it recovers,
as one-pole time constants. Like Web Audio, it applies the gain to the signal
delayed by a 6 ms look-ahead, adds makeup gain of 0.6 times the reduction a
full-scale signal receives, takes up to 2 channels (`CLAMPED_MAX`) by
default, and reads its parameters once per block.
`sulfur_audio_node_compressor_reduction` reports the reduction in decibels
at the end of the last rendered block.

`sulfur_audio_graph_create_convolver` adds the X3D `Convolver`,
`SULFUR_AUDIO_NODE_CONVOLVER`, which convolves its input with an impulse
response. `sulfur_audio_node_set_convolver` takes the response as a
`sulfur_audio_resource` with 1, 2 or 4 channels at the graph's sample rate,
and NULL for silence; other channel counts and rates return
`SULFUR_STATUS_UNSUPPORTED`. With `normalize`, the response is scaled by the
Web Audio power normalization so responses of any loudness play at a similar
level. The control thread converts the response and computes its spectra
with the Math Core FFT, and the renderer swaps it in at the next block and
hands the previous one back for release. The renderer applies uniform
partitioned FFT convolution with one partition per block, so the output has
no added latency and each block costs time in proportion to the response
length. Input takes up to 2 channels (`CLAMPED_MAX`; more channels or `MAX`
return `SULFUR_STATUS_UNSUPPORTED`) and follows the Web Audio channel rules:
a mono response convolves each input channel, a stereo response maps a mono
input to both outputs or each input channel to its own response, and a
4-channel response is true stereo, with left out from L·r0 + R·r2 and right
out from L·r1 + R·r3.

`sulfur_audio_graph_create_analyser` adds the X3D `Analyser`,
`SULFUR_AUDIO_NODE_ANALYSER`, which passes its input through unchanged and
records it, mixed down to mono, for the control thread to inspect. The
renderer writes each block into a fixed history with relaxed atomic stores,
so it never waits for a reader. A `sulfur_audio_analyser_config` holds the
Web Audio `fft_size`, a power of two from
`SULFUR_AUDIO_ANALYSER_MIN_FFT_SIZE` (32) to
`SULFUR_AUDIO_ANALYSER_MAX_FFT_SIZE` (32768) and 2048 by default,
`min_decibels` (-100) and `max_decibels` (-30), and the `smoothing` time
constant from 0 to 1 (0.8); `sulfur_audio_node_set_analyser` and
`sulfur_audio_node_get_analyser` change and read it.
`sulfur_audio_node_analyser_time_data` copies the most recent `fft_size`
frames, and `sulfur_audio_node_analyser_time_bytes` the same as bytes where
128 is silence. `sulfur_audio_node_analyser_frequency_data` reports
`fft_size / 2` bins in decibels from a Blackman window, the Math Core FFT and
smoothing with the previous analysis, computed at most once per rendered
block, and `sulfur_audio_node_analyser_frequency_bytes` maps them from
`min_decibels` to `max_decibels` onto 0 to 255. Each read fills at most
`count` values, and a new `fft_size` restarts the smoothing. A reader that
falls a whole history behind the renderer returns
`SULFUR_STATUS_RESOURCE_BUSY`.

One control thread creates nodes and changes connections while one real-time
thread renders. Changes, including node removal, scheduling and
parameter automation, travel to the renderer through a fixed-size,
lock-free command queue and take effect at the next block; a full queue
returns `SULFUR_STATUS_RESOURCE_BUSY` until the next render drains it.
Connections the renderer has released return to the control thread through
a second queue, so neither side blocks, allocates or frees on the other's
behalf. Destroying the graph destroys its nodes; do not render while it is
destroyed. `//tests/unit/audio:graph_test` covers the graph.

### Audio elements

An audio element is the rendering representation of a sound: it borrows a
sound object and says how a renderer places it. The caller keeps the sound
alive while the element exists, and destroying the element leaves the sound
untouched.

- `sulfur_audio_element_create_channel_based` wraps a sound of any channel
  count. Each channel is a speaker feed at its nominal channel position.
- `sulfur_audio_element_create_object_based` wraps a mono sound as a point
  source; other channel counts return `SULFUR_STATUS_UNSUPPORTED`. Its
  position is a `sulfur_audio_polar` relative to the listener: azimuth in
  degrees, positive to the left and 0 straight ahead, elevation in degrees
  from -90 to 90, positive upward, and distance normalized so that 1 is the
  loudspeaker radius. It starts straight ahead at distance 1.
  `sulfur_audio_element_set_position` and `sulfur_audio_element_get_position`
  return `SULFUR_STATUS_UNSUPPORTED` for channel-based elements.
- `sulfur_audio_element_set_gain` scales the element on top of the sound's
  own gain and defaults to 1. `sulfur_audio_element_get_kind` and
  `sulfur_audio_element_get_sound` read the remaining metadata.

- `sulfur_audio_element_create_scene_based`, from
  `<sulfur/audio/ambisonics.h>`, wraps an Ambisonics sound. Its channel
  count sets the order, from 0 (1 channel) to 7 (64 channels), and the call
  names its `SULFUR_AUDIO_AMBISONICS_SN3D` or `SULFUR_AUDIO_AMBISONICS_N3D`
  normalization. Other channel counts return `SULFUR_STATUS_UNSUPPORTED`.
  `sulfur_audio_element_get_ambisonics` reads the order and normalization,
  and `sulfur_audio_element_set_orientation` turns the whole sound field,
  as described under Ambisonics. Positions and following a sound do not apply
  to scene-based elements.

### Ambisonics

Scene-based audio carries a sound field as spherical harmonic components in
the AmbiX convention that OAR requires: Ambisonics Channel Number (ACN)
ordering with SN3D normalization, as in ITU-R BS.2076-2. Channel `k` holds
order `n = ⌊√k⌋` and degree `m = k − n(n + 1)`, which
`sulfur_audio_ambisonics_component` returns;
`sulfur_audio_ambisonics_channel_count` and
`sulfur_audio_ambisonics_order_from_channels` convert between orders and
channel counts. Orders run from 0 to 7, so a field fits in the 64 channels of
a format. Ambisonics channels are `SULFUR_AUDIO_CHANNEL_UNPOSITIONED`.

`sulfur_audio_ambisonics_encode` evaluates the real spherical harmonics for
a direction in the polar convention of elements and layouts, azimuth
positive to the left and elevation positive upward, without the
Condon-Shortley phase. With SN3D the zeroth component is 1 and the first
order is `Y = sin(az) cos(el)`, `Z = sin(el)`, `X = cos(az) cos(el)`. N3D
scales order `n` by `√(2n + 1)`, so its components are orthonormal over the
sphere; `sulfur_audio_ambisonics_normalization_gain` returns the factor
between the two for a channel. Multiplying a mono signal by the coefficients
encodes it at that direction.

`sulfur_audio_ambisonics_rotation_create` builds the rotation of a field up
to an order from a `sulfur_quatd` in the listener's frame: a source at
direction `d` moves to the direction the quaternion turns `d` to. It builds
the first-order block from the rotation matrix and each higher order with
the Ivanic and Ruedenberg recursion, and stores the blocks, which never mix
orders, in `sulfur_audio_ambisonics_rotation`. Building one is a bounded
computation without allocation. `sulfur_audio_ambisonics_rotate` applies it
to one frame of components, and `sulfur_audio_ambisonics_rotate_view` turns
a planar `F32` buffer view of that order in place. Neither allocates nor
blocks. The same blocks rotate SN3D and N3D fields, because the two differ
by a gain per order.

`//tests/unit/audio:ambisonics_test` checks the channel numbering, the
closed forms up to second order, the orthonormality of N3D up to seventh
order by integrating over the sphere, and that rotating an encoded direction
matches encoding the rotated direction for arbitrary rotations.

### Output layouts

A `sulfur_audio_layout` lists the loudspeakers a renderer feeds, in output
channel order. Each `sulfur_audio_speaker` has a channel position and a
direction in the same polar convention as elements: azimuth in degrees,
positive to the left, and elevation in degrees, positive upward. Layouts are
plain values, so building and copying one never allocates.

`sulfur_audio_layout_get_standard` fills in a standard layout with the
ITU-R BS.2051 directions that OAR uses:

| Layout | Speakers |
| --- | --- |
| `MONO` | C |
| `STEREO` | L/R at ±30° |
| `3_1_2` | L, R, C, LFE, and top front at ±45°, 30° up |
| `5_1` | L, R, C, LFE, and side at ±110° |
| `5_1_2` | 5.1 and top front at ±30°, 30° up |
| `5_1_4` | 5.1.2 and top back at ±110°, 30° up |
| `7_1` | L, R, C, LFE, side at ±90° and back at ±135° |
| `7_1_2` | 7.1 and top front at ±45°, 30° up |
| `7_1_4` | 7.1.2 and top back at ±135°, 30° up |
| `9_1_6` | wide at ±60°, L/R at ±30°, C, LFE, side at ±90°, back at ±135°, and top front at ±45°, top side at ±90° and top back at ±135°, 30° up |
| `7_1_5_4` | 7.1.4, top center straight up, and bottom front at ±45° and bottom back at ±135°, 30° down |
| `22_2` | 9.1.6 with back center at 180°, a second LFE, top front center and top back center 30° up, top center, and bottom front center and bottom front at ±45°, 30° down |

The 9.1.6 and 22.2 orders follow IAMF: the wide pair comes first, as IAMF's
FL and FR, and the ±30° pair takes IAMF's FLc and FRc places. The 7.1.5.4
bottom speakers sit 30° down at the azimuths of the layers above them.

The low-frequency channels carry no direction; check one with
`sulfur_audio_layout_is_low_frequency`. `sulfur_audio_layout_fill_format`
writes a layout's channel count and positions into a
`sulfur_audio_format`. `sulfur_audio_layout_from_format` goes the other way:
when the format's channels match a standard layout in any order, the
standard directions are used, so a 5.1 format places its side channels at
±110°; otherwise each channel takes its nominal direction. Unpositioned
channels return `SULFUR_STATUS_UNSUPPORTED`.
`sulfur_audio_layout_validate` accepts custom layouts with unique,
positioned channels, finite angles and elevations from -90 to 90.

### Channel-based rendering

A `sulfur_audio_renderer` renders audio elements for one output layout at one
sample rate. `sulfur_audio_renderer_create` takes the layout, the sample
rate and the most elements it holds. `sulfur_audio_renderer_add` and
`sulfur_audio_renderer_remove` borrow elements, and
`sulfur_audio_renderer_render` renders a window of the shared timeline into
a buffer view whose channels are the layout's, in its order, in any sample
type and layout. A sound whose sample rate differs from the renderer's
returns `SULFUR_STATUS_UNSUPPORTED` from add; change it with
`sulfur_audio_sound_set_sample_rate`. A full renderer returns
`SULFUR_STATUS_RESOURCE_BUSY`. Only create and destroy allocate, so add,
remove and render are real-time safe.

Read the configured linear gains with `sulfur_audio_renderer_get_output_gain`
and `sulfur_audio_renderer_get_gain_bus_gain`. Both default to unity and
reflect successful setters immediately. The bus getter requires a live bus
owned by the renderer. Serialize these queries with other renderer control
calls.

Each input channel of a channel-based element takes its direction from
`sulfur_audio_layout_from_format` and reaches the output as in the EAR
Direct Speakers renderer that OAR uses:

- A channel the output layout also has plays on that speaker unchanged.
- A low-frequency channel plays on the output's LFE and is dropped when the
  layout has none.
- Any other channel is panned from its direction, so 5.1 folds down to
  stereo with the center at -3 dB on both sides and the surrounds on their
  own side.

Changes to an element's gain ramp linearly over the next 256-frame block, so
they never click.

`sulfur_audio_layout_pan` is the point-source panner behind this. It fills
one gain per speaker for a direction, with a total power of 1. It groups the
directional speakers into layers by elevation, splits a source between the
two layers around it with a constant-power law, and pans within a layer
between the two adjacent speakers with 2D vector base amplitude panning
(VBAP). In a layer that covers less than half the circle, such as the top
front pair of 5.1.2, a source behind is mirrored to the front and a source
outside the arc snaps to the nearest end speaker. Sources above or below
every layer use the nearest layer. LFE speakers always receive 0.

Layers that cover only the front, such as the top front pair of 7.1.2 or the
bottom front speakers of 22.2, follow the OAR rule for asymmetric layers.
Within 45° of straight ahead a source keeps its elevation. Further round, its
elevation moves toward the neighbouring layer in proportion to how far past
45° it is, until a source straight behind plays entirely in that layer, so a
source above and behind a 7.1.2 listener comes from the back surrounds
instead of the front heights. A layer straight up or down, such as the top
center speaker, is never asymmetric.

A channel-based element with top back channels rendered to a layout with top
front speakers but no top back ones uses the OAR height downmix: each top
back channel joins the top front speaker on its side at 0.707, so 7.1.4 plays
on 7.1.2 as `Ltf2 = Ltf4 + 0.707 × Ltb`.

### Listeners and spatial coordinates

A `sulfur_audio_listener` is a listening position and orientation in the
caller's own coordinate system: a `sulfur_vec3d` position, a `sulfur_quatd`
orientation, and the `loudspeaker_distance` in the caller's units that maps
to the loudspeaker radius. Audio imposes no global coordinate system and no
units. The listener's local frame follows X3D and Sulfur cameras: it faces
-Z, with +Y up and +X to the right. `sulfur_audio_listener_default` is at
the origin with the identity orientation and a loudspeaker distance of 1.
Orientations need not be unit length; zero or non-finite values return
`SULFUR_STATUS_INVALID_ARGUMENT` from `sulfur_audio_listener_validate`.

`sulfur_audio_listener_locate` turns a point in the caller's coordinates
into the `sulfur_audio_polar` that object-based elements and the panner use.
It rotates the offset from the listener into the listener's frame with the
Math quaternion functions, then converts it with the Math spherical
coordinate conversion: azimuth positive to the left, elevation positive
upward, and distance divided by the loudspeaker distance. A point at the
listener's position is straight ahead at distance 0.

### Object-based loudspeaker rendering

The renderer also takes object-based elements: mono point sources at a
position. Each block it pans the source with
`sulfur_audio_layout_pan_position`, multiplies by the element gain, and
ramps every speaker gain from the previous block's value, so moving sources
glide instead of jumping.

`sulfur_audio_layout_pan_position` adds distance to the direction panner,
following the OAR combination of VBAP with distance-based amplitude panning
(DBAP). The DBAP gains are inversely proportional to the distance from a
virtual source, at a radius inside the loudspeaker sphere, to each speaker:

| Distance `d` | DBAP virtual source radius | Share of power |
| --- | --- | --- |
| `d` ≥ 1 | none | VBAP only |
| 0.9 ≤ `d` < 1 | 0.8 | DBAP falls from half to none as `d` reaches 1 |
| 0.5 ≤ `d` < 0.9 | 2`d` - 1 | half each |
| `d` < 0.5 | 0, every speaker equal | VBAP falls from half to none as `d` reaches 0 |

The result is normalized to a total power of 1, so a source at the listener
plays equally from every directional speaker and a source at or beyond the
loudspeakers is pure VBAP.

An object element either sits at its own `sulfur_audio_polar` position or
follows its sound. `sulfur_audio_element_set_follows_sound` switches to the
sound's spatial state, which the renderer reads every block through its
listener, set with `sulfur_audio_renderer_set_listener` (the default
listener until then):

- The sound's position is located with `sulfur_audio_listener_locate`.
- `sulfur_audio_listener_attenuation` applies the X3D Sound ellipsoids.
  Each ellipsoid has a focus at the sound's position and its axis along the
  sound's direction, reaching `min_front` or `max_front` ahead and
  `min_back` or `max_back` behind. Inside the inner ellipsoid the gain is 1.
  Between the two it falls linearly in decibels from 0 to -20 dB along the
  ray from the sound to the listener, and outside the outer ellipsoid it is
  0.
- A sound with `spatialize` false keeps its attenuation but is placed at
  distance 0, so it plays from every speaker equally.

### Scene-based loudspeaker rendering

The renderer also takes scene-based elements and decodes them to its
loudspeakers, as the EAR HOA renderer that OAR uses does, with all-round
Ambisonics decoding (AllRAD). `sulfur_audio_ambisonics_decoder_matrix`
returns the same decoder for a layout and order, one row of channel gains per
speaker:

- 2702 virtual sources on a Fibonacci sphere, a near-uniform design that
  integrates spherical harmonics to seventh order, are panned onto the
  layout with `sulfur_audio_layout_pan`, so the decoder inherits its layers,
  frontal-layer rule and VBAP.
- Virtual sources below the lowest speaker layer fade out toward straight
  down, as if they reached an imaginary speaker underneath whose signal is
  discarded. Sources above the top layer are kept on it.
- Each order is weighted for maximum energy vector length (max-rE),
  `Pₙ(cos(137.9° / (N + 1.51)))`, and the decoder is scaled so that a sound
  field averaged over every direction keeps its energy.
- LFE speakers receive nothing.

A front source in third order on 7.1.4 is loudest from the center, its
energy varies by less than 3 dB around the upper hemisphere, and its energy
vector points within 25° of the source.

The renderer computes the decoders for every order from 0 to 7 when it is
created, so adding a scene-based element stays real-time safe. Each block it
multiplies the field by the decoder of the element's order, after turning it
by the element's orientation and converting N3D to SN3D, and scales it by the
element gain. A change of gain or orientation ramps every speaker gain across
the block. An order 0 field plays equally from every directional speaker.

### HRTF and HRIR sets

`<sulfur/audio/hrtf.h>` holds head-related impulse responses (HRIRs): for a
set of directions, the impulse response from a source in that direction to
each ear. Sulfur ships no measured HRIR data. Applications load a measured
set, such as one converted from a SOFA file, and pass it to
`sulfur_audio_hrtf_create` in a `sulfur_audio_hrir_set_desc`: the sample
rate, the number of measurements, the frames in every response, up to
`SULFUR_AUDIO_HRIR_MAX_FRAMES` (4096), a `sulfur_audio_polar` direction per
measurement in the convention of elements and layouts, and the left and right
responses one measurement after another. The set copies the samples, so the
caller's arrays can go once it returns. Directions outside -90° to 90°
elevation and samples that are not finite return
`SULFUR_STATUS_INVALID_ARGUMENT`. `sulfur_audio_hrtf_get_info` and
`sulfur_audio_hrtf_get_measurement` read the set back.

`sulfur_audio_hrtf_create_spherical_head` generates a set from the Brown and
Duda structural model of a spherical head, so binaural rendering works
without any data file. A `sulfur_audio_spherical_head` from
`sulfur_audio_spherical_head_default` describes an 8.75 cm head in air at
343 m/s with ears 100° to either side:

- The interaural time difference follows Woodworth's formula on the sphere:
  a source reaches an ear after `r/c (1 − cos θ)` while the ear faces it and
  after `r/c (1 + θ − π/2)` once it wraps around the head, where `θ` is the
  angle between the source and the ear.
- Head shadow is a one-pole, one-zero filter, discretized with the bilinear
  transform, whose high frequencies rise by up to 6 dB toward the source and
  fall to `minimum_shadow` (0.1) at `shadow_angle_degrees` (150°) from the ear.
- With `pinna_echoes` each ear adds five pinna reflections whose delays
  depend on elevation, which give elevation-dependent notches.

The model is sampled every 10° of elevation from -80° to straight up, with
rings about every 5° of azimuth, into responses of at least 5 ms: 256 frames
at 48 kHz.

`sulfur_audio_hrtf_interpolate` returns the responses for any direction. It
splits every measurement into its onset, the frame where the response first
reaches a tenth of its peak, and the response aligned to that onset. For the
target it blends the three measurements nearest in angle, weighted by the
inverse of their angular distance, and blends the onsets in the same way, so
the time difference glides smoothly between measurements instead of combing.
The blended response is then delayed to the blended onset with cubic
interpolation. A direction that matches a measurement returns it unchanged.
Interpolation is a bounded computation without allocation that scans every
measurement, so do it on the control side. Sets keep their sample rate; a
renderer needs a set at its own rate, which a `sulfur_audio_resampler` or
the spherical-head generator provides.

### Binaural rendering

`sulfur_audio_renderer_create_binaural`, from `<sulfur/audio/binaural.h>`,
creates a renderer for headphones, following the Open Binaural Renderer (OBR)
that OAR uses. A `sulfur_audio_binaural_desc` names an HRTF set at the
renderer's sample rate, or `SULFUR_STATUS_UNSUPPORTED` is returned, and the
Ambisonics order of its internal sound field, from 1 to 7.
`SULFUR_AUDIO_BINAURAL_DEFAULT_ORDER` is 3, the order OBR renders channel and
object audio at. Its layout is stereo, left ear then right ear, and it takes
the same elements, listener, motion and render calls as a loudspeaker
renderer. `sulfur_audio_renderer_is_binaural` tells the two apart.

Every block, each element is encoded into one SN3D field at the renderer's
order:

- An object is encoded at its direction, with the encoding coefficients
  ramped across the block so moving sources glide. As in OBR, distances from
  0.1 to 1 and beyond add no distance processing, and below 0.1 each order
  `n` is scaled by `(d / 0.1)ⁿ`, so a source at the listener collapses to
  the zeroth order and sits inside the head. Attenuation from following a
  sound and motion delays apply as on loudspeakers.
- Each channel of a channel-based element is encoded at its direction at
  unit distance; LFE channels feed the zeroth order.
- A scene-based element is turned by its orientation, converted to SN3D, and
  truncated to the renderer's order, or fills only its own orders when it has
  fewer. An order 0 element bypasses binaural processing and reaches both
  ears unchanged, as OAR requires.

`sulfur_audio_renderer_set_head_orientation` takes a head tracker's
orientation relative to the listener. The field is turned by the inverse
rotation, ramped across the block, so the scene stays still while the head
moves: a source straight ahead sounds from the right after the head turns
90° to the left. Loudspeaker renderers return `SULFUR_STATUS_UNSUPPORTED`.

The field reaches the ears through SH-domain filters, the Ambisonics binaural
decoder of OBR. When the renderer is created it decodes the field to a
virtual loudspeaker set, four virtual speakers per field channel and at least
50, placed on a Fibonacci sphere and mirrored left to right so the result is
symmetric, and sums each speaker's interpolated HRIRs into one filter per
field channel and ear. Every 256-frame block it convolves the field with those
filters by uniformly partitioned overlap-save FFT convolution with the Math
Core FFT, one forward transform per field channel and one inverse transform
per ear. The output is therefore `SULFUR_AUDIO_BINAURAL_LATENCY_FRAMES`
(256) frames late, whatever block sizes the caller renders. Creation
allocates and designs every filter; rendering neither allocates nor blocks.

A third-order field keeps the interaural time difference of the HRTF set
below about 2 kHz and the level difference above it. Above that, a
truncated field cannot carry the full time difference, which is why OBR
designs its filters for perception. Sulfur's filters are a plain virtual
loudspeaker decode without magnitude-least-squares optimization.

### Final mix and post-processing

`<sulfur/audio/post.h>` follows the OAR mixer and post-processor. The
renderer already sums its elements, each with its own gain, into one mix.
`sulfur_audio_renderer_set_post_processing` then processes that mix before it
is converted to the destination's sample type, in OAR's order:

1. `output_gain_db`, OAR's output mix gain.
2. With `normalize_loudness`, the gain that takes `program_loudness_lufs`,
   such as the loudness an IAMF mix presentation declares or a meter
   measured, to `target_loudness_lufs`, capped at
   `max_normalization_gain_db`. `sulfur_audio_loudness_normalization_gain`
   computes the same gain for applications that mix several renderers, as
   OAR normalizes each sub-mix before summing them.
3. With `limit`, a true-peak limiter on every channel, linked across them.

Gain changes ramp across the block. `sulfur_audio_post_processing_default`
turns everything off and targets -23 LUFS. Setting post-processing with the
limiter allocates it, so call it on the control side; rendering stays
real-time safe. `sulfur_audio_renderer_get_latency` reports how many frames
the output trails the timeline: the binaural latency plus the limiter's.

`sulfur_audio_limiter` holds output below `threshold_dbtp`, -1 dBTP by
default as OAR requires. It estimates the true peak of every channel by four
times oversampling with a windowed-sinc interpolator, as ITU-R BS.1770-4
describes, and takes the largest. It delays the audio by `lookahead_seconds`
(2 ms by default) plus the interpolator's 6 frames, and its gain is the
smallest gain any peak in the look-ahead window needs, smoothed by a moving
average over the window so it reaches each peak's gain gradually without
overshooting. The gain then recovers exponentially with `release_seconds`
(50 ms by default). A signal 6 dB over full scale comes out at -1 dBTP and a
signal below the threshold passes unchanged, only delayed.
`sulfur_audio_limiter_process` works in place on planar `F32` views, and
`sulfur_audio_limiter_gain_reduction` reports the current reduction.

`sulfur_audio_loudness_meter` measures ITU-R BS.1770-4 loudness for a
layout:

- Each channel is K-weighted by the BS.1770 shelving and high-pass filters,
  derived for any sample rate.
- Channels are weighted 1.0, or 1.41 for surround speakers between 60° and
  120° to either side below 30° of elevation. LFE channels are excluded.
- Momentary loudness covers the last 400 ms and short-term the last 3 s, in
  100 ms steps.
- Integrated loudness gates 400 ms blocks overlapping by 75% at -70 LUFS and
  then 10 LU below the mean of the remaining blocks. Blocks go into 0.1 LU
  bins that keep their exact energy, so an hour of audio uses the same fixed
  memory as a second.
- The meter also reports the sample peak and the true peak from the same
  oversampling interpolator as the limiter.

`sulfur_audio_loudness_meter_process` accepts any sample type and layout of
the meter's channels and neither allocates nor blocks. A 1 kHz stereo sine
at -23 dBFS reads -23 LUFS, and EBU Tech 3341's gating case, 10 s at -36,
60 s at -23 and 10 s at -36 dBFS, reads -23 LUFS integrated.

### Motion and Doppler

`sulfur_audio_renderer_enable_motion` gives every object-based element a
propagation delay, so sound takes time to travel and a moving source or
listener changes its pitch. A `sulfur_audio_motion` holds the
`speed_of_sound` in the caller's units per second, a `doppler_factor` that
scales the delay, and the longest delay in `max_delay_seconds`.
`sulfur_audio_motion_default` uses 343 units per second, a factor of 1 and
one second, which suits metres. A factor of 0 removes the delay and the
pitch change.

Each block the renderer measures how far the sound travels: from the sound's
position to the listener for an element that follows its sound, or the
element's polar distance times the listener's loudspeaker distance. The
delay is that distance divided by the speed of sound and multiplied by the
factor. The renderer writes the element's samples into a delay line and reads
them back with cubic Hermite interpolation while the delay glides linearly
across the block. A delay that grows plays lower and one that shrinks plays
higher, so a source receding at a tenth of the speed of sound plays at nine
tenths of its pitch. The delay changes by at most three quarters of a frame
per frame, which bounds the pitch between a quarter and one and three
quarters of the original, so a jump in position glides instead of clicking.
A sound with `spatialize` false travels no distance.

Enabling motion allocates one delay line for each element the renderer can
hold, so call it on the control side, and call it again to change the
settings. `sulfur_audio_renderer_disable_motion` frees the delay lines and
`sulfur_audio_renderer_get_motion` reports the settings and whether motion
is on. Rendering with motion neither allocates nor blocks. An element added
to the renderer starts with an empty delay line at its current delay.

### Acoustic materials

Include `<sulfur/audio/acoustics.h>`. A `sulfur_audio_acoustic_material`
describes how a surface treats sound in six octave bands from 125 Hz to
4 kHz; `sulfur_audio_acoustic_band_frequency` gives each band's centre. Each
band holds three energy coefficients from 0 to 1. `absorption` is the share
that is not reflected, including what passes through. `transmission` is the
part of that share that passes through, so it never exceeds `absorption`.
`scattering` is the share of the reflected energy that is diffuse rather
than specular. `sulfur_audio_acoustic_material_validate` checks these rules,
and `sulfur_audio_acoustic_material_default` absorbs 10 percent in every
band.

`sulfur_audio_acoustic_material_get_preset` fills common published
absorption values for concrete, brick, plaster, wood floor, glass, carpet,
heavy curtain and acoustic ceiling tile.
`sulfur_audio_acoustic_material_from_coefficients` takes the X3D 4.0
AcousticProperties fields `absorption`, `diffuse`, `refraction` and
`specular` and applies them to every band.
`sulfur_audio_acoustic_material_reflect` turns a material into amplitude
gains for the specular, diffuse and transmitted paths, whose squares are
the energy shares.

`sulfur_audio_acoustic_reverberation_time` estimates a room's RT60 in each
band from its surfaces and volume, using Sabine's formula or Eyring's
formula, which is more accurate for absorbent rooms. The area and volume
use the same unit of length, in metres for the 0.161 constant. A room that
absorbs nothing in a band reports an infinite time.

`sulfur_audio_acoustic_refract` handles a boundary between two media, each
a `sulfur_audio_acoustic_medium` with a speed of sound and a density. It
bends the ray by Snell's law and splits the energy by the media's
impedances, so `transmitted` and `reflected` add up to 1. Past the critical
angle it reports total reflection. Angles are radians from the normal.

`sulfur_audio_acoustic_diffraction` estimates how much sound bends over an
edge, such as the top of a wall, from the extra path length over the edge;
`sulfur_audio_acoustic_path_difference` measures it from the source, edge
and listener positions. Each band's Fresnel number sets the attenuation by
Maekawa's barrier formula, capped at 24 dB, so low frequencies wrap around
the edge more than high ones. Just inside the line of sight it uses the
Kurze and Anderson form, and well above it the gain is 1.

### Environmental reverberation

Include `<sulfur/audio/reverb.h>`. A `sulfur_audio_reverb` adds a room's
reverberant tail to planar F32 audio in place, so it can follow
`sulfur_audio_renderer_render` or run on a bus. It is an eight-line feedback
delay network with a Householder feedback matrix. Each line has a one-pole
absorption filter, so the low bands (125 to 500 Hz) and the high bands (1 to
4 kHz) of `decay_seconds` set the RT60 at low and high frequencies. The input
channels are summed and the lines feed every output channel with different
taps and signs, so the tail is decorrelated.

`sulfur_audio_reverb_desc` also holds a pre-delay of up to 0.5 seconds, a
`size` from 0.1 to 4 that scales the delay lengths, and the `wet` and `dry`
gains. `sulfur_audio_reverb_desc_default` decays in 1.5 seconds with a
20 ms pre-delay. `sulfur_audio_reverb_desc_from_room` takes the per-band
times from `sulfur_audio_acoustic_reverberation_time` and the room volume,
and derives the size and pre-delay from the room's width.
`sulfur_audio_reverb_create` allocates every delay line for the chosen size;
`sulfur_audio_reverb_set_desc` changes the decay, pre-delay and gains
without allocating, but not the size. Processing does not allocate or block.

### Scene integration

`//:sulfur_scene_audio`, staged as `libsulfur-scene-audio` with the
`sulfur-scene-audio` pkg-config module, connects Audio to Scene occurrences.
Include `<sulfur/scene_audio.h>`. Scene does not depend on Audio, and Audio
does not depend on Scene; only this bridge links both.

A `sulfur_scene_audio` bridge borrows a Scene instance and an Audio renderer.
`sulfur_scene_audio_attach` ties an object-based element to an occurrence with
a `sulfur_scene_audio_emitter`: a location and direction in the occurrence's
local coordinates, the inner and outer ellipsoid ranges, a gain and whether
the sound is spatialized. Attaching makes the element follow its sound and
adds it to the renderer; `sulfur_scene_audio_detach` and destroying the bridge
remove it again. The caller keeps the sound, element, renderer and instance
alive while they are attached. `sulfur_scene_audio_set_emitter` replaces an
emitter's description.

Use `sulfur_scene_audio_occurrence_listener` to resolve a listener from an
evaluated occurrence. A runtime host can attach a renderer with
`sulfur_scene_document_runtime_set_audio` and detach it by passing null.
Renderer gain buses group element gains within one renderer. Use
`sulfur_audio_renderer_service_stream` with a stream destination to fill its
playback queue to a target depth.

`sulfur_scene_audio_update` runs on the control thread after the Scene
instance is updated. It sets the renderer's listener and, for every emitter,
transforms the location and direction by the occurrence's world transform
into the sound's spatial state. An occurrence that is not visible, for
example in an unselected Switch branch or under a hidden parent, plays with
gain 0, so its sound keeps its position on the timeline.

### Scene coordinates

The bridge places sounds in the Scene's own world coordinates and units, so
no global coordinate system is imposed. The occurrence's world transform,
including placements and reference frames, moves the emitter's location and
turns its direction. A scale along the direction stretches the ellipsoid
ranges with it, so an emitter under a node scaled by 2 reaches twice as far.

`sulfur_scene_audio_listener` builds the listener from a
`sulfur_scene_camera_pose`: the camera's origin and orientation, whose local
frame already faces -Z with +Y up. Its loudspeaker distance is the bridge's
loudspeaker radius, 1 metre by default and set with
`sulfur_scene_audio_set_loudspeaker_distance`, converted to Scene units with
the asset's `unit_meters`. A Scene in centimetres therefore uses a
loudspeaker distance of 100. Pass the result to `sulfur_scene_audio_update`.


### Acoustic geometry

Include `<sulfur/scene_acoustics.h>`, also in `//:sulfur_scene_audio`. A
`sulfur_scene_acoustic_geometry` reads an evaluated `sulfur_scene_instance`
directly: the same meshes, occurrence transforms, visibility and material
bindings that Graphics draws. It keeps no copy of the geometry, so moving an
occurrence, hiding it or switching a material variant changes what sound
meets after the next `sulfur_scene_instance_update`.

`sulfur_scene_acoustic_geometry_create` takes the instance and a fallback
acoustic material, or NULL for `sulfur_audio_acoustic_material_default`.
`sulfur_scene_acoustic_geometry_set_material` attaches an acoustic material
to a Scene shared material index, the index that
`sulfur_scene_add_material` returns and `sulfur_scene_instance_resolve_material`
reports; passing NULL removes it. Surfaces whose material has no acoustic
binding, or no shared material at all, use the fallback.
`sulfur_scene_acoustic_geometry_get_material` returns the acoustic material
used for an index.

Rays use `sulfur_scene_instance_intersect`, which tests both faces of every
visible triangle. `sulfur_scene_acoustic_geometry_trace` finds the nearest
surface along a ray within a distance, with the hit point, the normal facing
the ray, the occurrence, the shared material and its acoustic material.
`sulfur_scene_acoustic_geometry_transmission` multiplies the amplitude
transmission of every surface between two points, band by band, so an open
path gives 1 and a wall that lets nothing through gives 0. A crossing on an
edge shared by two triangles counts once.
`sulfur_scene_acoustic_geometry_room` sums the area of each shared material
and the enclosed volume of the visible meshes, which feed
`sulfur_audio_acoustic_reverberation_time` directly. It needs room for one
surface per shared material plus a last entry for the fallback. Positions
stay in Scene coordinates; areas, volumes, probe radii, listener radii and
travel times use the asset's `unit_meters`, so a Scene in centimetres still
reports square metres and seconds.

### Occlusion and obstruction

`sulfur_scene_acoustic_geometry_occlusion` describes how the geometry
between a source and a listener changes what the listener hears. The
direct path is obstructed when any surface lies on it; `obstruction` is
then 1, otherwise 0. The function then probes detours: points on a ring of
`probe_radius` around the source, at right angles to the direct path. A
detour is open when neither its leg from the listener nor its leg to the
source crosses a surface. `occlusion` is the share of blocked detours, so a
screen in the same room obstructs the source while a source in another
closed room is fully occluded.

`transmission` holds the per-band amplitude that passes through the
surfaces on the direct path. `gains` combines it with the open detours: a
clear path gives 1, and a blocked one gives the transmission plus the rest
scaled by the open share and `detour_gain`. Low frequencies bend around
obstacles more easily, so `sulfur_scene_acoustic_occlusion_desc_default`
uses 8 probes at radius 1 and detour gains that fall from 1 at 125 Hz to 0.2
at 4 kHz. These gains are a heuristic, not a diffraction model.

`sulfur_audio_renderer_set_element_bands`, declared in
`<sulfur/audio/acoustics.h>`, gives an object-based element one gain per
band in one renderer, so each listener of a renderer group hears its own
occlusion. The loudest band sets the element's level and a low shelf, four
octave peaking filters and a high shelf shape the rest, down to -60 dB.
Equal gains only change the level. Channel-based and scene-based elements
return `SULFUR_STATUS_UNSUPPORTED`.

`sulfur_scene_audio_set_acoustics` gives a Scene audio bridge acoustic
geometry and an occlusion description, or NULL for the default. Each
`sulfur_scene_audio_update` then measures occlusion from every emitter to the
listener and passes the gains to the renderer. Passing NULL geometry
restores flat bands.

### Acoustic ray tracing

`sulfur_scene_acoustic_geometry_trace_energy` traces sound energy from a
source to a listener through the acoustic geometry and fills an energy
histogram: `bin_count` bins of `bin_seconds`, each with one value per band,
in a caller buffer of `bin_count * SULFUR_AUDIO_ACOUSTIC_BANDS` floats. The
direct sound adds its share of a listener sphere of `listener_radius` when
nothing blocks it. Rays leave the source in an even Fibonacci spread, each
with an equal share of unit energy. At every surface a ray loses its
material's absorption; the scattered part is sent straight to the listener
as Lambertian diffuse energy when the listener is visible from the hit, and
the rest reflects specularly, up to `max_order` reflections. A specular ray
that passes through the listener sphere adds its energy at its travel time.
`sulfur_scene_acoustic_ray_desc_default` uses 4096 rays, 32 reflections, a
0.5 m sphere, 343 m/s and 200 bins of 10 ms. The result can be used to read
early reflections and the decay of a room; it runs on the control thread and
spreads rays over the native Scheduler workers.

### Acoustic zones

A `sulfur_scene_acoustic_zones` set holds regions of a Scene instance that
sound treats as rooms. Each `sulfur_scene_acoustic_zone` is a Math signed
distance shape (box, sphere or capsule) in the local frame of an
`occurrence`, or in world coordinates with `UINT32_MAX`, so a zone moves and
hides with its occurrence. `fade` is the depth in metres over which a point
crossing the boundary moves from outside to fully inside; 0 makes a hard
edge. `priority` decides nested zones: a higher priority zone claims its
share first and lower zones and the outside divide the rest.
`transmission` is the per-band amplitude that passes the zone's boundary,
and `reverb` is the zone's `sulfur_audio_reverb_desc`.
`sulfur_scene_acoustic_zone_default` is a 2 m box at the world origin with a
1 m fade, open boundaries and the default reverb.

`sulfur_scene_acoustic_zones_create` takes a fixed capacity, and
`add`, `set`, `get` and `remove` manage zones by stable index.
`sulfur_scene_acoustic_zones_weights` gives each zone's share at a point,
plus the share left outside every zone, in a buffer of at least the capacity.
`sulfur_scene_acoustic_zones_reverb` blends the zones' decay times,
pre-delay, wet and dry at the listener with an outside description; the
result keeps the outside `size`, so it can be passed straight to
`sulfur_audio_reverb_set_desc` for a reverb created with that size.
`sulfur_scene_acoustic_zones_transmission` multiplies the boundary
transmission of every zone that holds the source and not the listener, or
the reverse, so a source shut in another room is muffled without geometry.
`sulfur_scene_acoustic_zones_estimate` measures the surfaces of the
acoustic geometry inside a zone with
`sulfur_scene_acoustic_geometry_room_within`, which uses the shape's own
volume, and sets the zone's decay times, pre-delay and size from Sabine or
Eyring. `sulfur_scene_audio_set_zones` makes the Scene audio bridge apply
zone transmission on top of geometric occlusion at each update.

Shapes are evaluated with `sulfur_sdf_eval_point_f64`, which belongs to
native Math Geometry and needs no Vulkan context.

### Procedural physical sound

`sulfur/audio/physical.h` synthesises impacts and scraping from the
vibration modes of a body. A `sulfur_audio_physical_body` lists up to
`SULFUR_AUDIO_PHYSICAL_MAX_MODES` Math `sulfur_vibration_mode` values, each a
frequency in hertz, a decay time to -60 dB in seconds and a relative
amplitude. The physics lives in `sulfur/math/physics.h`:
`sulfur_vibration_modes_bar` fills the flexural modes of a free bar from
Euler-Bernoulli beam theory, and `sulfur_vibration_modes_plate` fills the
modes of a simply supported rectangular plate from Kirchhoff plate theory,
both in ascending frequency. Each mode decays in ln(1000) / (pi f eta)
seconds for the material's loss factor eta, and the amplitudes sum to 1. A
`sulfur_elastic_material` gives Young's modulus in pascals, density in
kg/m³, Poisson's ratio and loss factor; `sulfur_elastic_material_get_preset`
returns steel, aluminium, glass, oak, concrete or rubber.
`sulfur_elastic_contact_seconds` gives the Hertz contact time of a sphere of
the given mass and radius striking a body at a speed in m/s, and
`sulfur_elastic_contact_spectrum` gives the relative excitation of a
frequency by a half-sine contact of that length.

A `sulfur_audio_physical_synth` renders mono F32 planar audio at its
format's rate, writing the same signal to every channel. `strike` schedules
an impact at a frame: the excitation scales with speed and gain, and a
nonzero `contact_seconds` rolls off modes whose period is shorter than the
contact, so a soft strike sounds dull. `scrape` drives the modes for
`seconds` with noise filtered at speed / roughness and scaled by the square
root of speed. Events must be scheduled in frame order and fill a fixed
queue; a full queue returns `SULFUR_STATUS_RESOURCE_BUSY`. Each event takes a
voice, the oldest voice is reused when all are busy, modes at or above 0.45
of the sample rate are skipped, and a voice ends once its level falls below
-140 dB. `sulfur_audio_physical_synth_generate` is a generator callback for
`sulfur_audio_sound_create_generator`, so impacts can play through any
renderer element.

### Format-independent audio loading

Include `<sulfur/format/audio.h>` and call `sulfur_audio_load` with a resource
location. The loader uses the available codec adapters and caps the source at
64 MiB. For another limit use `sulfur_audio_decoder_load`. Use
`sulfur_audio_load_memory` for bytes. Its decoder owns a copy, so it can keep
reading after the application releases the input buffer. Use
`sulfur_audio_decoder_read`, `sulfur_audio_decoder_feed`, or
`sulfur_audio_decoder_create_resource` to consume the decoded audio.

### PipeWire backend

On Linux, `sulfur_audio_playback_create` and `sulfur_audio_capture_create` initialize
the available PipeWire backend on first use. The backend can be linked with
`//:sulfur_audio_pipewire` or installed as the SDK's `libsulfur-audio-pipewire`
companion. `sulfur_audio_backend_initialize` remains available for applications
that choose offline processing or supply their own backend.
Each context opens its own connection to the session's PipeWire daemon, so
contexts stay independent. When no daemon is reachable, initialization
returns `SULFUR_STATUS_INITIALIZATION_FAILED` and the context remains usable
without a backend. A refresh that loses the daemon returns
`SULFUR_STATUS_ENUMERATION_FAILED`.

The backend reports nodes whose `media.class` is `Audio/Sink` (playback),
`Audio/Source` (capture) or `Audio/Duplex` (both), including their
subclasses such as `Audio/Source/Virtual`. The device `id` is the node's
`object.serial`, which PipeWire does not reuse within a session. The `name`
is `node.name`, which persists across sessions. The `description` is
`node.description`, then `node.nick`, then `node.name`. The default devices
come from the `default.audio.sink` and `default.audio.source` entries of the
`default` metadata object. Application streams and MIDI and video nodes are
not reported.

Playback uses a `pw_stream` that connects to the default sink, or to the
selected device through `target.object`, and offers exactly the stream
format, so PipeWire converts and resamples for the device. Unpositioned
channels become `AUX0` and onward. The bottom front center, left and right
positions become PipeWire's `BC`, `BLC` and `BRC`; PipeWire has no bottom
back positions, so those channels become auxiliary channels too. The stream processes on PipeWire's
real-time data thread and pulls frames from the generic Audio queue. Each
context runs its PipeWire main loop on its own thread, so streams keep
receiving PipeWire control messages between Sulfur calls. Sulfur calls take
that loop's lock. Playback timing comes from `pw_stream_get_time_n`: the
buffer being filled reaches the output after the graph delay and the frames
still buffered in the stream's resampler, measured from the report's
`CLOCK_MONOTONIC` time.

Capture uses a `pw_stream` in the `Capture` media category that connects to
the default source, or to the selected device through `target.object`, and
asks for exactly the stream format. Each buffer PipeWire fills is pushed
into the generic queue on the data thread. Its capture time is the report's
`CLOCK_MONOTONIC` time less the graph delay, the resampler's buffered
frames and the buffer's own length.

The backend keeps a registry listener on its main loop thread. When an audio
node appears or disappears, or the `default` metadata changes the default
sink or source, it tells the context, and the next device event poll
refreshes. A stream on a named device sets `node.dont-reconnect`, so
PipeWire does not move it elsewhere when the device goes away; the stream is
reported disconnected instead and the application chooses where to
reconnect. A stream on the default device follows PipeWire's default.

The backend uses libpipewire directly. The build finds the system PipeWire
headers with `pkg-config libpipewire-0.3`, so it needs the PipeWire
development package, such as `libpipewire-0.3-dev`. At run time the backend
loads the system `libpipewire-0.3.so.0`.

```bash
bazel test //tests/integration/audio:pipewire_test --test_env=XDG_RUNTIME_DIR --test_output=all
```

The integration test prints the discovered devices and plays two quiet
quarter-second 440 Hz tones, one through the default device and one through
the named default sink. It checks that PipeWire consumes every queued frame,
that the clock advances at the sample rate over 200 ms of monotonic time,
and that a short tone scheduled 100 ms ahead is queued on its frame and
rendered. Halfway through each tone it reconnects the stream to the default
device and checks that playback continues. It checks that device events
announce every device, then records a quarter second from the default source
and from the named default source, and checks the capture clock and
positions.
In the Bazel sandbox
without `XDG_RUNTIME_DIR` it prints a skip message. Set
`--test_env=SULFUR_TEST_REQUIRE_PIPEWIRE=1` to make an unreachable daemon
fail the test.

The backend abstraction is private to the implementation in
`src/audio/audio_internal.h`. A `sulfur_audio_backend` holds `initialize`,
`shutdown` and `enumerate_devices` function pointers, an optional
`watch_devices` hook that reports device changes from any thread, the optional
`open_playback` and `open_capture` hooks, which need the `start_stream`,
`stop_stream` and `close_stream` group, and backend user data. A capture
stream calls a capture callback on the backend's real-time thread with each
filled device buffer and the time its first frame entered the input. Both
hooks also receive a lost callback, which a backend that loses a stream
calls with the stream's callback target, from any thread. A playback stream calls a render callback on the
backend's real-time thread to fill each device buffer from the generic
queue. The backend passes the monotonic time at which the buffer's first
frame reaches the output, or 0 when it cannot tell. The generic stream
publishes that timing with a sequence lock, so the real-time thread never
waits for a reader.
Enumeration reports each device through a context callback that validates
and copies it. A failing
`initialize` releases everything it acquired before it returns. A backend
is limited to communication with operating-system audio services and
devices. The generic subsystem owns processing and rendering. Public Audio
headers contain no platform types, constants, callbacks or handles.
`//tests/unit/audio:audio_test` uses a private test backend to verify
lifecycle, failure cleanup, isolation and destruction order without
operating-system audio services.

```bash
bazel test //tests/unit/audio:audio_test //tests/unit/audio:renderer_test //tests/unit/audio:ambisonics_test //tests/unit/audio:hrtf_test //tests/unit/audio:binaural_test //tests/unit/audio:post_test //tests/unit/audio:oar_validation_test //tests/unit/audio:acoustics_test //tests/unit/audio:reverb_test
```

### Audio files

Audio file decoding and encoding belong to Format. Include
`<sulfur/format/audio.h>` and link `//:sulfur_format_audio` for every codec
Format provides, or link one codec target such as
`//:sulfur_format_audio_wav` with `<sulfur/format/audio/wav.h>`. The
common interface is `//:sulfur_format_audio_codec` in
`<sulfur/format/audio/codec.h>`. These targets depend on `//:sulfur_audio`
for sample formats and buffer views. Audio does not depend on Format, and
the other Format targets do not depend on Audio. The distribution ships the
codecs in `libsulfur-format-audio`, which requires `libsulfur-audio`.

`sulfur_audio_decoder_open` borrows encoded bytes, such as an asset resource,
and uses the first codec in the caller's list that recognizes them.
`sulfur_format_audio_codecs` lists every codec Format provides. Bytes no
codec recognizes return `SULFUR_STATUS_UNSUPPORTED`. A recognized file with
an unsupported encoding also returns `SULFUR_STATUS_UNSUPPORTED`, and a
malformed one returns `SULFUR_STATUS_INVALID_ARGUMENT`.
`sulfur_audio_decoder_get_info` reports the codec, the stored
`sulfur_audio_format` and the frame count, or
`SULFUR_AUDIO_UNKNOWN_FRAME_COUNT`. `sulfur_audio_decoder_read` decodes the
next frames into a buffer view with the stored sample rate and channel
positions and any sample type and layout. A short read marks the end.
`sulfur_audio_decoder_seek` moves to a frame.
`sulfur_audio_decoder_feed` decodes straight into a stream source until its
queue is full and reports the frames it added. The source needs the stored
sample rate and channel positions. At the end of the file it marks the end of
the stream, or with `loop` it seeks back to frame 0 and keeps going. Call it
on the producer thread whenever the queue has room. Decoded frames also feed
`sulfur_audio_stream_write`, `sulfur_audio_stream_write_at` and offline
rendering without a separate engine. Decode on the producer thread, not in
real-time code. `sulfur_audio_decoder_create_resource` decodes from the
current frame to the end into a shared `sulfur_audio_resource` in a chosen
sample type and layout, or the stored format. With no frames left it returns
`SULFUR_STATUS_INVALID_RANGE`. An application can decode a file, analyze
its samples and encode the result without an Audio context or backend.

`sulfur_audio_encoder_create` starts encoding samples in a format the codec
supports. `sulfur_audio_encoder_write` converts each source's sample type and
layout, and `sulfur_audio_encoder_finish` returns the encoded bytes, which
the encoder owns until `sulfur_audio_encoder_destroy`.
`sulfur_audio_encoder_create_with_options` also takes a
`sulfur_audio_encoder_options`. `quality` runs from 0 to 1, where 0 picks
the codec's default, and a nonzero `bitrate` in bits per second asks a lossy
codec for that rate instead. Lossless codecs read `quality` as compression
effort, and WAV ignores both.

Codecs plug in through a private descriptor in
`src/format/audio/codec_internal.h` with recognize, open, decode, seek and
close hooks and an optional encoding group. A codec returns decoded frames
in the stored format, and the generic decoder converts them, so codecs do
not convert samples.

`sulfur_audio_wav_codec` reads and writes RIFF WAVE files with PCM `U8`,
`S16`, `S24` and `S32` samples or IEEE float `F32` and `F64` samples,
plain or `WAVE_FORMAT_EXTENSIBLE`. Speaker mask bit n is Sulfur channel
position n + 1, from front left to top back right. Channels past the mask
are unpositioned. Plain files with one or two channels are front center or
front left and right; others are unpositioned. Decoding reads samples in
place without copying. It accepts chunks in any order before `data`, skips
unknown chunks, and accepts a truncated or streaming `data` chunk, keeping
its whole frames. A 32-bit container with fewer valid bits decodes as `S32`.
Encoding writes interleaved samples. It writes a plain header for `U8` and
`S16` with default mono or stereo positions, and `WAVE_FORMAT_EXTENSIBLE`
otherwise. Positioned channels must follow the speaker mask order and
precede unpositioned channels. `S24_32`, planar formats, wide, top side and
second LFE positions, and files past 4 GiB return
`SULFUR_STATUS_UNSUPPORTED` or `SULFUR_STATUS_INVALID_RANGE`. WAV samples are
little endian, so big-endian hosts return `SULFUR_STATUS_UNSUPPORTED`.
RF64 and compressed WAV encodings are not supported.

`//:sulfur_format_audio_midi` with `<sulfur/format/audio/midi.h>` reads
Standard MIDI Files, formats 0, 1 and 2, with pulses-per-quarter-note or
SMPTE timing. `sulfur_audio_midi_sequence_create` parses the bytes it borrows
into one list of events from every track, ordered by tick and then by file
order, and `sulfur_audio_midi_sequence_get_event` returns each one: channel
messages with running status resolved, meta events and system exclusive
messages with their bytes. Every event carries its tick, its track and its
time in nanoseconds through the tempo map, and
`sulfur_audio_midi_sequence_get_info` reports the format, track count,
division, event count and duration. Parsing translates the file only;
synthesis belongs to Audio. `sulfur_audio_midi_codec` decodes a file to
48 kHz stereo `F32` by sending its channel messages to a
`sulfur_audio_synth`, so MIDI plays through the same decoder, resource, sound
and X3D `AudioClip` paths as WAV. The frame count adds one second after the
last event for releases, and seeking replays the events before the target.
The codec does not encode.

`//:sulfur_format_audio_vorbis` with `<sulfur/format/audio/vorbis.h>` reads
and writes Ogg Vorbis through the Xiph.Org libogg and libvorbis libraries
(BSD-3-Clause), fetched by Bazel and built into the scoped audio format SDK.
`sulfur_audio_vorbis_codec` decodes to planar `F32` at the stream's rate with
sample-accurate seeking, and maps one to eight channels in the Vorbis I
order: mono front center, then L R, L C R, quad, 5.0, 5.1, 6.1 and 7.1 with
the LFE last. More channels are unpositioned. A chained file ends where the
rate or channel count changes. Encoding accepts any sample type and layout,
reorders channels whose positions match a Vorbis order, and writes variable
bitrate audio from `quality`, which maps to Vorbis quality -0.1 to 1.0 with a
default of 0.4, or managed bitrate audio from `bitrate`.

`//:sulfur_format_audio_opus` with `<sulfur/format/audio/opus.h>` reads and
writes Ogg Opus (RFC 7845) through libopus, opusfile and libopusenc
(BSD-3-Clause). `sulfur_audio_opus_codec` decodes interleaved `F32` at
48 kHz, as Opus always does, applies the pre-skip and output gain, and seeks
to an exact frame. Channel mapping families 0 and 1 carry one to eight
channels in the Vorbis order; families 2, 3 and 255 return
`SULFUR_STATUS_UNSUPPORTED`. Encoding takes any input rate, which libopusenc
resamples, chooses the bitrate automatically, from `bitrate`, or from
`quality` as 6 to 128 kbit/s per channel, and accepts the channel sets of the
Vorbis order. Opus decoders predict band energies from earlier packets, so
the first frames after a seek can differ slightly in level from continuous
decoding.

`//:sulfur_format_audio_flac` with `<sulfur/format/audio/flac.h>` reads and
writes FLAC through libFLAC (BSD-3-Clause; the GPL command-line tools in the
same release are not built). `sulfur_audio_flac_codec` decodes native FLAC,
with or without a leading ID3v2 tag, and Ogg FLAC. Files of up to 16 bits
decode as interleaved `S16` and deeper files as `S32`, both shifted to full
scale, so decoding is exact. Seeking is sample-accurate. Channels follow the
FLAC defaults, mono front center through 7.1, unless a
`WAVEFORMATEXTENSIBLE_CHANNEL_MASK` comment gives a speaker mask, which maps
like WAV. Encoding writes native FLAC with `U8` as 8 bits, `S16` as 16 bits,
`S32` as 32 bits, and 24-bit or float input as 24 bits. Channels that match
the default order are reordered; other positioned channels must follow the
speaker mask order and are described by the mask comment. More than eight
channels return `SULFUR_STATUS_UNSUPPORTED`. `quality` selects compression
levels 0 to 8, default 5. The encoder rewrites STREAMINFO when it finishes,
so the output carries the total length and MD5 signature.

`//:sulfur_format_audio_mp3` with `<sulfur/format/audio/mp3.h>` decodes MPEG-1,
MPEG-2 and MPEG-2.5 audio layers I, II and III through minimp3 (CC0). The
MP3 patents have expired. `sulfur_audio_mp3_codec` recognizes a leading
ID3v2 tag or a valid frame header followed by a run of consistent frames,
skips ID3v1 and APE tags, decodes mono as front center and stereo as front
left and right in interleaved `F32`, removes encoder delay and padding that a
LAME or Xing header declares, and seeks to an exact frame through a frame
index it builds on first use. A change of rate or channel count mid-stream
ends decoding.

`//:sulfur_format_audio_aac` with `<sulfur/format/audio/aac.h>` reads AAC-LC
from ADTS streams and from the `mp4a` track of MP4 and M4A files. Decoding is
native: Sulfur parses the syntax elements and reconstructs the spectrum with
intensity, mid/side, perceptual noise substitution, pulse data and temporal
noise shaping, and the filterbank uses the Math MDCT and windows. The
Huffman and band tables come from vo-aacenc. Channel configurations 1 to 7,
11, 12 and 14 decode to planar `F32` in their standard positions. An MP4 edit
list removes encoder priming and padding; ADTS has no such field, so its
length is a whole number of 1024-frame blocks. Seeking decodes the preceding
block to rebuild the overlap. HE-AAC streams decode their AAC-LC core at the
core rate, without SBR or parametric stereo. Main, SSR, LTP and 960-frame
profiles, coupling channel elements and configuration 0 with a program config
element return `SULFUR_STATUS_UNSUPPORTED`. Encoding goes through vo-aacenc
(Apache 2.0) and writes ADTS for mono front center or stereo at one of the
twelve AAC sample rates. `bitrate` is passed through, or `quality` selects
24 to 160 kbit/s per channel. AAC-LC remains subject to patent licensing,
which is the distributor's concern.

`//:sulfur_format_audio_iamf` with `<sulfur/format/audio/iamf.h>` reads IAMF
2.0 from raw OBU streams and from the `iamf` sample entry of MP4 files.
`sulfur_iamf_document_parse` exposes the sequence header, codec
configurations, audio elements, mix presentations, parameter blocks and
temporal units. Substreams decode through Opus, AAC-LC, FLAC or LPCM.
`sulfur_iamf_decode_audio_element` reconstructs a channel-based element at
its highest layer: scalable layers are demixed with the signalled demixing
mode and recon gains, and output gain is applied. Scene-based elements decode
mono and projection Ambisonics. Rendering does not have its own engine:
`sulfur_iamf_presentation_create` turns a mix presentation into Audio
elements with their mix gains, `sulfur_iamf_presentation_attach` places them
in any Audio renderer, and `sulfur_iamf_render` renders a mix to a
loudspeaker layout or binaurally, optionally normalized to the declared
loudness. `sulfur_iamf_select_mix` chooses the mix and loudness entry for a
playback layout. `sulfur_iamf_encode` writes raw IAMF or MP4 from
channel-based elements, with optional scalable layers built by downmixing,
and from mono Ambisonics, using LPCM, Opus, AAC-LC or FLAC; loudness is
measured on the rendered result for each requested layout. The
`sulfur_audio_iamf_codec` descriptor decodes the first mix to its first
loudness layout. A single-object element becomes one native object voice,
and a dual-object element becomes two independently positioned mono voices.
The adapter reads polar and 8-bit or 16-bit Cartesian positions, including
defaults and timed updates. Cartesian positions use the ITU-R BS.2127
ADM conversion in Sulfur Math. The adapter aligns position parameters to the decoded
audio timeline, including leading trim. Fixed element gain offsets and
ranged offsets at their authored default combine with the existing element
and output mix gains. Recon gain is smoothed per frame. Opus encoding
requires 48 kHz, and object-based support is on the decoding side.

The native object position provider receives the absolute render frame and
returns the number of frames that share the supplied position, up to the
requested span. Providers run on the rendering thread. The caller supplies
valid positions, keeps callback state alive while attached, and serializes
configuration edits with rendering.

```bash
bazel test //tests/unit/format:audio_test
```

### Planned platform support

Linux uses libpipewire directly. Windows will use WASAPI and MMDevice.
Sulfur will not implement macOS, PulseAudio, JACK or direct ALSA backends.
Each platform backend is a separate Bazel target that provides a backend
descriptor and keeps its system dependencies to itself. The private
abstraction will gain device capabilities and latency reports. Playback,
capture, device events and stream reconnection are implemented.

### Architectural boundaries

Audio separates these responsibilities:

- Context and resource management own lifetimes and backend activation.
- Platform backends communicate with operating-system audio services and
  devices only.
- Sources and sound objects supply samples and represent playback
  occurrences.
- Processing graphs connect processing nodes.
- Rendering converts channel, object and scene representations for a
  destination.
- Digital signal processing provides reusable sample operations.
- Acoustic simulation models propagation in resolved physical space.
- Scene integration connects Audio to Scene occurrences without making Scene
  a dependency of Audio.
- Decoding and encoding of audio files belong to the Format subsystem.

The following concepts stay distinct:

| Concept | Responsibility |
| --- | --- |
| Audio buffer | Sample data |
| Audio resource | Reusable asset that several sound objects can share |
| Audio source | Supplies or generates samples |
| Sound object | Independent playback and spatial occurrence of a resource |
| Audio element | Rendering representation and metadata |
| Audio listener | Listening position and orientation |
| Processing node | One operation in a processing graph |
| Processing graph | Connected processing nodes |
| Audio renderer | Produces output for a destination layout |
| Audio destination | Output endpoint of rendering |
| Audio device | Operating-system input or output device |
| Audio stream | Exchange of buffers with a device |

Resources and sound objects follow the Scene distinction between reusable
definitions and independent occurrences. Many sound objects can reference
one resource with independent playback and spatial state.

### Standards alignment

One rendering environment will hold channel-based audio, object-based audio
and scene-based audio, including Ambisonics. Open Audio Renderer (OAR) is
the architectural and algorithmic reference for immersive rendering. IAMF
2.0 is an interchange format. X3D 4.0 Sound is a format-specific description
of sources, processing graphs and spatial sound. Format adapters translate
IAMF and X3D into the shared Audio representations. Sulfur will not build a
separate audio engine for any format. Channel-based and object-based
elements, BS.2051 loudspeaker layouts and their loudspeaker renderers are
implemented, and so are scene-based Ambisonics elements and their loudspeaker
decoding, and binaural rendering of all three. The IAMF adapter is
implemented and the X3D adapter is planned.

### OAR reference validation

`//tests/unit/audio:oar_validation_test` compares Sulfur against numerical
outputs captured from the [AOMedia OAR reference renderer](https://github.com/AOMediaCodec/oar/tree/fd429b5bfb4dc0b138bca76d47ea8e6c6482e3a4)
at commit `fd429b5bfb4dc0b138bca76d47ea8e6c6482e3a4`. Both renderers use the
same synthetic 48 kHz inputs in 256-frame blocks. The test stores only the
observed channel values. No reference audio files or renderer dependencies
are needed for a normal test run.

| Reference comparison | Measurement |
| --- | --- |
| 7.1.4 bed identity and 7.1.2 fold-down | Steady sample per output channel. The fold-down tolerance is 0.00005 to allow the rounding from the published 0.707 coefficient. |
| Object placement and distance | Steady sample per speaker at the listener origin, off-axis at distances 0.5, 0.7, and 0.95, and front-center at distance 1. |
| First-order Ambisonics | Steady sample per speaker for separate ACN/SN3D W and X inputs. |
| Binaural objects | Per-ear L2 norm of left, right, and center impulse responses. OAR uses its own filter set and Sulfur uses its spherical-head HRTF. |
| Loudness and limiter | Steady gain for -18 to -24 LUFS and the steady sample peak of a 1 kHz tone limited at -1 dBTP. |

The default suite requires agreement for bed identity, height fold-down,
front-center placement, loudness gain, and the limiter peak within their
declared tolerances. It reports the speaker or ear with the largest difference
for every case, including the current differences in object distance panning,
Ambisonics decoding, and binaural response. Set
`--test_env=SULFUR_OAR_REQUIRE_MATCH=1` to fail on differences in any fixture.

```bash
bazel test //tests/unit/audio:oar_validation_test --test_output=all
```

To regenerate the reference measurements, copy
`tests/unit/audio/oar_validation_test.c` into a temporary checkout of the
pinned OAR revision as `sulfur_oar_capture.c`. Add a temporary Bazel target to
the OAR checkout's root `BUILD.bazel`, using its existing `cc_binary` load,
and run `bazel run //:sulfur_oar_capture` with the default OAR build options
(binaural enabled, Ambisonics LFE disabled).

```starlark
cc_binary(
    name = "sulfur_oar_capture",
    srcs = ["sulfur_oar_capture.c"],
    defines = ["SULFUR_CAPTURE_OAR_REFERENCE"],
    deps = [":oar"],
)
```

The suite also checks these properties from the specification and EBU
loudness tests.

| OAR property | What the test verifies |
| --- | --- |
| Loudspeaker layouts | Every standard layout lists the BS.2051 and IAMF channel order, including 9.1.6, 7.1.5.4 and 22.2 |
| Channel-based identity | A bed rendered to its own layout passes through unchanged, and every LFE channel feeds the target LFE |
| Static height downmix | 7.1.4 to 7.1.2 gives Ltf2 = Ltf4 + 0.707 Ltb and the same on the right |
| Object distance zones | Gains at a distance of 1 or more match direction-only VBAP, gains inside the head keep unit power and leave the LFE silent, the 0.5, 0.9 and 1.0 zone edges are continuous, and distance 0 spreads evenly |
| Asymmetric layers | 7.1.2 keeps elevated sources in the top front pair within 45 degrees of azimuth and fades them to the main layer behind |
| Ambisonics conventions | ACN index to order and degree, and third-order SN3D harmonics against closed forms |
| Binaural object rendering | Distances from 0.1 out give identical output, closer sources collapse toward a centred image, and a head turn matches the same relative source direction |
| Mix linearity | Two objects rendered together equal the sum of each rendered alone |
| Loudness | EBU Tech 3341 style cases: -23 and -33 LUFS sine at 44.1, 48 and 96 kHz, relative and absolute gating, a level step, and 5.1 channel weights |
| True-peak ceiling | The limiter holds 7.1.4 sines from 50 Hz to 19 kHz at -1 dBTP within the meter's 0.2 dB oversampling tolerance |

### Real-time execution

Control operations run on application threads. They create and destroy
resources and change configuration. Real-time execution produces audio on
the device's schedule. It is independent of graphics frame rates and window
event processing. Real-time processing will not allocate or free memory,
block on synchronization, access files or the network, run unbounded work,
wait synchronously for Vulkan, call potentially blocking application
callbacks, or create or destroy resources. Control changes will reach the
real-time side through bounded, real-time-safe mechanisms. Playback samples
already do: each stream has a lock-free single-producer, single-consumer
queue that the backend's real-time thread drains, and processing graphs
receive control changes through a bounded command queue.

Applications can drive `sulfur_audio_mixer_service_stream` from a producer
thread or an application timer. It fills the existing playback queue up to
the requested frame count and uses native mixing below the configured queue
reserve. Schedule the producer often enough to maintain that reserve. The
device callback drains the queue independently.

For Vulkan acceleration, link Audio and Compute and create a
`sulfur_math_context`. Pass its `sulfur_math_context_executor` to
`sulfur_audio_mixer_set_acceleration`,
`sulfur_audio_graph_render_accelerated`,
`sulfur_audio_renderer_render_accelerated`, or
`sulfur_scene_acoustic_geometry_trace_energy_accelerated`. Keep the context
alive while its executor is in use and serialize use of each context. Pass
`NULL` to the mixer setter to release its acceleration workspace. Run the
accelerated calls on the producer thread or during offline rendering.

The existing Math scheduler selects native or Vulkan execution for source
mixing, batched forward FFTs in the graph convolver and binaural renderer,
and batched FP64 triangle intersections for acoustic reflections. Inspect
`sulfur_math_last_diagnostics` for the most recent Math operation.

`sulfur_acoustic_wave_2d_f32` and `sulfur_acoustic_wave_2d_f64` advance a
row-major pressure grid from two consecutive time levels. The output holds
the last time level and can alias either input exactly. Supply sound
speed in meters per second, cell spacing in meters, and the step duration in
seconds. Stability requires `(speed * dt / dx)^2 + (speed * dt / dy)^2 <= 1`.
Dirichlet boundaries keep the current edge pressure fixed and Neumann
boundaries use zero normal pressure gradient. Vulkan keeps both time levels
on the selected device across the step batch. With a `NULL` context, the
same operation runs natively.

The Audio and Scene acoustics tests accept
`--test_env=SULFUR_TEST_AUDIO_VULKAN=1` to require Vulkan dispatch when
checking numerical agreement with native execution.

### Multimedia and remote audio

Use `sulfur_audio_video_sync` with a fresh playback clock snapshot. Provide
one audio frame and media timestamp that refer to the same instant, then
pass each video's frame timestamp, duration, and the current monotonic time
in nanoseconds. The result gives the presentation time and tells the video
presenter to hold, present, or drop the frame. Refresh the anchor after a
seek or timeline discontinuity. Include codec and renderer latency when
anchoring remotely decoded audio.

`sulfur_audio_encoder_record` drains up to the requested number of queued
capture frames into any supported encoder. Capture and encoder formats
share a sample rate and channel order. Their PCM sample type and layout
may differ. Use `sulfur_audio_encoder_write` for rendered PCM. Call
`sulfur_audio_encoder_finish` to get the file bytes, such as WAV, FLAC, or
Ogg Opus. The bytes belong to the encoder. Record on the
application thread and inspect the capture clock's `dropped_frames` for
gaps caused by a full capture queue.

Remote endpoints use `<sulfur/format/audio/opus.h>`. The application agrees
on the stream ID, channel count, packet frame count, and whether the stream
is positional. Use 48 kHz PCM with Front Center for mono or Front Left
followed by Front Right for stereo. Packet durations are 2.5, 5, 10, and
20 ms. Voice mode uses mono. Set the expected loss percentage with 10 or
20 ms voice packets to enable Opus in-band FEC. Advertise the value from
`sulfur_audio_opus_sender_get_latency` in the shared media clock setup when
synchronizing remote video.

1. Pass one PCM packet to `sulfur_audio_opus_sender_encode`, or use
   `sulfur_audio_opus_sender_capture` to assemble it from a capture stream.
   Use the first sample's media frame as the timestamp. Use the same frame
   and capture stream on retries while a capture packet is accumulating.
2. Send the resulting bytes as one WebTransport datagram. Pass the current
   session's outgoing datagram size as the encode capacity. To multiplex
   talkers or media tracks, route datagrams by
   `sulfur_audio_opus_datagram_stream_id` and use one receiver per ID.
3. Submit each received datagram with its local monotonic arrival time. The
   receiver buffers up to 64 packet positions, starts after its configured
   delay, and decodes in timestamp order. It attempts FEC from the next
   timely packet and generates concealment when recovery is unavailable.
4. Register the receiver's borrowed element with a 48 kHz renderer. Call
   `sulfur_audio_opus_receiver_playout` with the local presentation time
   and audio frame immediately before rendering the corresponding packet.
   Render each packet before feeding the next. Use the returned media
   frame and the local audio frame to maintain the synchronization anchor.
   Reset the receiver to rebuffer after a discontinuity. Remove the element
   from the renderer before destroying its receiver.

Positional streams carry a mono source and a position in the application's
shared Cartesian reference frame in meters. The receiver applies position
updates at playout and keeps the latest position through packet loss. The
existing object renderer handles listener-relative placement for speakers
and headphones. Serialize packet ingestion, playout, and rendering on the
producer side of the playback queue.

For WebTransport, link `//:sulfur_audio_opus_webtransport` and include
`<sulfur/format/audio/opus_webtransport.h>`. The installed SDK component is
`network-webtransport-audio`. Link `sulfur-network-webtransport-audio` or
`sulfur-monolithic-network-webtransport-audio` through pkg-config. One bridge
borrows an open session and a dedicated bidirectional control stream. The
session must already have passed WebTransport's TLS and server authorization
policy. Call `sulfur_audio_opus_webtransport_create_negotiated` at both ends
of the control stream. Drain `sulfur_audio_opus_webtransport_control_receive`
to exchange `HELLO` and select a common version and positional and voice
capabilities. Version 1 uses SAO1 at 48 kHz. The plain `create` entry point
continues to support application-managed version 1 peers.

Use `sulfur_audio_opus_webtransport_offer` to register a borrowed sender.
It advertises its stream ID, channels, packet duration, mode, and codec
latency. The receiving application validates the offer, binds a borrowed
receiver, then echoes the parameters in `ACCEPT` or sends
`REJECT`. Local and peer stream IDs have separate namespaces. Each sender
owns its outgoing IDs and allocates them in increasing order. Pending and
accepted tracks in both directions count against the configured track limit.
The bridge rejects new remote offers automatically at capacity and reports
`OFFER_REJECTED` locally. The offering peer receives `REJECT`. When a
control operation waits for writable capacity, flush its pending record
before retrying. A bridge retains at most one partially queued outgoing
control record and one incoming record.

Bind one borrowed receiver per negotiated stream ID before accepting the
offer. Use `sulfur_audio_opus_webtransport_send` or `_capture` with a positive
packet lifetime in milliseconds. The bridge limits packetization to the
current datagram limit and drops a packet if the send queue rejects it.
Use the optional `packet_consumed` result to advance the media timestamp
once the packet is encoded, including after a queue rejection. A capture
packet still being assembled keeps its original timestamp across calls.
Submit packets at the source's capture or media cadence. The QUIC backend
paces transmissions under congestion control and the datagram lifetime
bounds how long an audio packet can wait to be sent.
On datagram availability, call `sulfur_audio_opus_webtransport_receive`
to drain a bounded batch. If the batch fills, continue draining or schedule
another pass. The bridge consumes the session's datagrams, routes
`SAO1` records to the matching receivers, and supplies their monotonic
arrival times. It reports unknown, malformed, and rejected packets as
discarded. A negotiated `STOP` retires the sender's ID and clears the peer's
jitter and queued audio. For a seek, changed stream configuration, or a
large timeline jump, send `STOP` and offer a fresh ID with a new sender and
receiver. Late datagrams for the retired ID are discarded. For reconnection
the application opens a newly authorized session and renegotiates the
tracks. Each replacement session has its own registry and accepts no
datagrams left over from the previous connection. Destroy the bridge before
its borrowed transport handles. Unbind a receiver, and remove it from the
renderer, before destroying it. Run network I/O, packet routing, and
producer-side scheduling outside the real-time audio callback.

Publish periodic `CLOCK` records with `sulfur_audio_opus_webtransport_publish_clock`.
Use positions in the same 48 kHz timeline as the packets. The peer compares
successive samples from that clock with its own playback clock to estimate
the rate difference. Different monotonic clock origins are supported. The
application selects the first local output frame. Use
`sulfur_audio_opus_webtransport_playout` and advance the local output cursor
by the returned number of frames. The existing resampler applies bounded
drift correction, including its startup lookahead. Feed video timestamps
from the same media timeline to `sulfur_audio_opus_webtransport_video_sync`.
It uses the current audio presentation anchor, codec latency, and corrected
rate to return a hold, present, or drop decision.

The control stream carries big-endian records with a 16-byte header.

| Byte offset | Field |
| --- | --- |
| 0 | Four bytes `SAOC` |
| 4 | Version byte set to 1 |
| 5 | Record type, 1 for `OFFER`, 2 for `ACCEPT`, 3 for `REJECT`, 4 for `STOP`, 5 for `HELLO`, 6 for `CLOCK` |
| 6 | Flags with bit 0 for positional mono and bit 1 for voice. `HELLO` uses these as capability bits. |
| 7 | Unsigned 8-bit channel count, or the minimum supported version in `HELLO` |
| 8 | Unsigned 32-bit stream ID, or the maximum supported version in the first byte for `HELLO` |
| 12 | Unsigned 16-bit frames per packet |
| 14 | Unsigned 16-bit encoder latency in frames for negotiated `OFFER`, zero elsewhere |

`CLOCK` appends two unsigned 64-bit values to the header, the 48 kHz media
frame and the sender's monotonic time in nanoseconds at that frame.
Other unused header fields are zero.

Each datagram begins with the following big-endian application header.

| Byte offset | Field |
| --- | --- |
| 0 | Four bytes `SAO1` |
| 4 | Unsigned 32-bit stream ID |
| 8 | Unsigned 64-bit media frame at 48 kHz |
| 16 | Unsigned 16-bit frames per packet |
| 18 | Flags with bit 0 for positional mono and bit 1 for stereo |
| 19 | Reserved byte set to zero |
| 20 | Three signed 32-bit millimeter coordinates when positional |
| 20 or 32 | One raw Opus packet through the end of the datagram |

The application datagram is at most 1,200 bytes. A WebTransport session
may report a smaller limit. [WebTransport datagrams](https://www.w3.org/TR/webtransport/)

Run `bazel run //examples:webtransport_audio -- CA.pem server.pem server.key`
to negotiate and render positional Opus in both directions on loopback. The
example uses the offline stereo renderer and reports peak output. Use
`--events` for the Event Loop. The benchmark target
`//benchmarks:webtransport_audio_benchmark` runs the same path with
`--packets N` after the certificate arguments. Build it with `-c opt`
to measure loopback packets per second through encode, transport, decode,
and render.

### Timing and coordinates

- Processing operates on sample frames. A frame holds one sample for each
  channel. Counts and positions distinguish frames from individual channel
  samples.
- Scheduling is sample-accurate on a stream timeline, and stream clocks are
  correlated with monotonic system time. Sound objects schedule start, stop,
  pause and resume on that timeline, and processing graphs schedule source
  nodes and parameter changes on theirs.
- Spatial audio imposes no global scene coordinate system. Physical acoustic
  calculations use resolved coordinates with explicit units.
- Coordinate transformations reuse `<sulfur/math/coordinate.h>`. OAR, IAMF
  and X3D conventions are translated at their integration boundaries.

## Event System and Runtime

Sulfur provides an optional, standalone event system (`//:sulfur_event`, `<sulfur/event.h>`) and application runtime (`//:sulfur_runtime`, `<sulfur/runtime.h>`) with no dependency on Vulkan, graphics, windowing, math, or input:

- **Event System** ([include/sulfur/event.h](../../include/sulfur/event.h), [src/event/event.c](../../src/event/event.c)): Independent `sulfur_event_context` instances without global state, extensible address-identified `sulfur_event_type` descriptors with explicit copy/destroy ownership, prioritized subscribers (`sulfur_event_on`, `sulfur_event_once`, `sulfur_event_off`), event consumption (`SULFUR_EVENT_STOP`), immediate synchronous `sulfur_event_emit`, thread-safe FIFO `sulfur_event_enqueue`, bounded `sulfur_event_dispatch`, and safe registration, removal, and nested emission during dispatch.
- **Event Loop** ([src/event/loop_linux.c](../../src/event/loop_linux.c)): Linux `epoll`/`eventfd`/`timerfd` loop (`sulfur_event_loop`) supporting nonblocking (`poll`), blocking (`wait`), and timed (`wait_timeout`) waiting without busy polling, native fd sources with prepare/ready/cancel hooks (`sulfur_event_loop_add_source`, `update_source`, `remove_source`), cross-thread wakeups and stop (`wake`, `stop`), one-shot and recurring monotonic timers (`after`, `every`, `cancel_timer`, `reschedule_timer`), and injectable clocks for deterministic testing. Windowing integrates optionally via `sulfur_window_attach_event_loop` / `sulfur_window_detach_event_loop` (preserving Wayland prepare-read/flush/read/cancel-read/dispatch semantics and publishing `sulfur_window_event_type`) while keeping standalone `sulfur_window_poll_events` and `sulfur_window_wait_events` intact.
- **Application Runtime** ([include/sulfur/runtime.h](../../include/sulfur/runtime.h), [src/runtime/runtime.c](../../src/runtime/runtime.c)): Optional lifecycle and tick coordinator with the 13 standard phases (`Initialize`, `Startup`, `BeginTick`, `Poll`, `Dispatch`, `FixedUpdate`, `Update`, `Prepare`, `Render`, `Present`, `EndTick`, `Shutdown`, `Cleanup`), custom ordered phases (`sulfur_runtime_add_phase`) with cycle rejection, prioritized/toggleable hooks (`sulfur_runtime_hook_add`, `hook_remove`, `hook_enable`), continuous/fixed-rate/event-driven/manual execution modes, fixed-timestep catch-up with interpolation, frame-rate limiting, external pacing, on-demand rendering, and initialization-failure cleanup.

Change the render cap on the Runtime owner thread with `sulfur_runtime_set_frame_rate_limit` and inspect it with `sulfur_runtime_get_frame_rate_limit`. Rates are in frames per second. Zero removes the cap. Positive rates are represented as a minimum whole-nanosecond interval, rounded up so the effective rate stays within the requested cap. Event-driven Runtime wakes when a deferred redraw becomes eligible. Fixed updates and external pacing continue to follow their existing configuration. Window presentation synchronization is configured independently for each window.

Examples and benchmark:

```bash
bazel run //examples:event_dispatcher
bazel run //examples:event_timers
bazel run //examples:runtime_headless
bazel run --config=release //benchmarks:event_benchmark
```

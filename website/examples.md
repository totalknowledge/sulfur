# Examples and tutorials

Start with the [SDK quick start](getting-started.html) for compiling an external application. The repository examples show how the same public operations fit into full applications.

| Learn | Command | Source and notes |
| --- | --- | --- |
| Native Math | `bazel run //examples/math:vector` | [Vectors](https://github.com/totalknowledge/sulfur/blob/main/examples/math/vector.c) |
| Graphics showcase | `bazel run //examples/graphics:showcase` | Browse seven demonstrations in one window |
| Particle effects | `bazel run //examples/graphics:showcase -- --demo particles` | Compare moving local-space and world-space dust. Press Space for sparks and mesh debris. |
| Scientific visualization | `bazel run //examples/graphics:showcase -- --demo planetary_frames` | [Coordinate frames](https://github.com/totalknowledge/sulfur/blob/main/examples/graphics/coordinate_scene.c) |
| Adaptive Compute | `bazel run //examples/scheduler:rotation` | [Adaptive rotation](https://github.com/totalknowledge/sulfur/blob/main/examples/scheduler/rotation.c) |
| Mixed-format scene behavior | `bazel run //examples/graphics:x3d -- --frames 120` | [X3D gallery](https://github.com/totalknowledge/sulfur/blob/main/examples/graphics/x3d.c) and [generic scene runtime guide](technical-reference.html#format-independent-scene-documents) |
| Raster and SVG artwork | `bazel run //examples/graphics:images` | [Image gallery](https://github.com/totalknowledge/sulfur/blob/main/examples/graphics/images_app.c) |
| Geometry, materials and lighting | `bazel run //examples/graphics:geometry` | [Geometry gallery](https://github.com/totalknowledge/sulfur/blob/main/examples/graphics/geometry_app.c) |
| Animated FBX scenes | `bazel run //examples/graphics:fbx` | Use the arrows to browse animation clips |
| OBJ geometry and materials | `bazel run //examples/graphics:obj` | Use the arrows to compare material and geometry-only loading |
| Virtual panes | `bazel run //examples/graphics:showcase -- --demo virtual_pane` | [Virtual-pane example](https://github.com/totalknowledge/sulfur/blob/main/examples/window/virtual_pane.c) |
| Desktop controls and layouts | `bazel run //examples/ui:showcase` | [UI showcase](https://github.com/totalknowledge/sulfur/blob/main/examples/ui/showcase.c) |
| Audio and video playback | `bazel run //examples/video:play -- clip.webm` | [Integrated player](https://github.com/totalknowledge/sulfur/blob/main/examples/video/play.c) |
| Scripting and native bindings | `bazel run //examples/embed:languages` | [Script host](https://github.com/totalknowledge/sulfur/blob/main/examples/embed/languages.c) |

Use the arrow buttons or Page Up and Page Down to browse Graphics in one frame, Mixed coordinates, Planetary frames, Custom coordinates, Procedural forest, Shared buildings and Shared animation. Pass `--list` for page numbers and names, or `--demo NAME` or `--demo PAGE` to start on a particular page. Use `--frames N` to stop after N frames or add `--headless` for an offscreen run.

Open a Window demonstration by name to browse its pages. The text page accepts `--font PATH`. The pane pages accept `--retention 0..1`, and the window page shows the active policy selected with `--decoration auto|libdecor|sulfur|none`.

<figure class="demo">
  <img src="assets/visual-demo.webp" alt="A vector landscape and a raster rocket drawn on the same dark Vulkan target" width="704" height="296">
  <figcaption>Offscreen Vulkan capture using <code>sulfur_graphics_draw_visual</code> on the repository’s SVG and WebP examples.</figcaption>
</figure>

Visual examples normally open Wayland windows. Many support `--frames N` for a finite run. Where documented, use `--headless` to run without native windows. Remote X3D examples retrieve assets from their original hosts. [Detailed example inventory](technical-reference.html#examples)

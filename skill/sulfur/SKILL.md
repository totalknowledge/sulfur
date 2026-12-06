---
name: sulfur
description: Build applications with the Sulfur C23 framework or extend its public APIs. Use for resource loading, Math and geometry, Scene and Animation, Vulkan rendering and Compute, desktop UI, media, networking and embedded scripts.
---

# Sulfur

Use the simplest Sulfur capability that fulfills the task. The [Architectural Contract](../../website/guides/technical-reference.md#architectural-contract) governs new designs. Applications supply resources, intent and constraints. Sulfur owns format and adapter dispatch, placement, transfers and synchronization. Extend shared functionality in its foundational owner and keep optional integrations and runtimes out of unrelated dependencies.

## Choose an API in this order

1. **High-level generic.** Use the common loader or integrated operation when it meets the need. For example, use `sulfur_scene_load` even when the source is known to be X3D, and `sulfur_visual_load` with `sulfur_graphics_draw_visual` for raster or vector artwork.
2. **Low-level generic.** Compose the existing Scene, Mesh, Math, Animation, Graphics, Audio, Video, Embed, Compute, Memory, Event or other foundational operations. Use native Math for headless mathematical work and Scheduler for custom workloads that need workload distribution.
3. **Specialized.** Use a format, codec, language, device, or backend interface when the task requires behavior the generic APIs do not offer. An input format or language can identify the data without determining the application workflow.

Check signatures and ownership in `include/sulfur/`, behavior and limitations in `src/`, and working patterns in `examples/` and `tests/`. Select public Bazel targets from `BUILD.bazel` and SDK packages from `src/distribution/libraries.bzl`. The README connects these sources. If an operation is missing, identify the gap. A declaration alone does not establish working support.

Prefer capability-sized dependencies and the bundled SDK when its breadth suits the application. Graphics can render directly with Vulkan, including offscreen, and native Math is available without Vulkan. Bring in Scene, native windowing, an event loop, codecs or script runtimes when the operation requires them. Use Bazel with Bzlmod and C23. Apply the [C skill](../c/SKILL.md) when writing C and the [Vulkan skill](../vulkan/SKILL.md) when writing Vulkan or SPIR-V.

## Read the reference for the task

| Task | Reference |
| --- | --- |
| Load locations or memory, add a resource provider, play audio or video, record output | [Resource loading and media](references/formats.md) |
| Load, instantiate, animate, interact with or compose scenes | [Scene](references/scene.md), [Animation](references/animation.md), [Coordinate systems](references/coordinate-systems.md) |
| Draw visuals, meshes and scenes, or render to a target | [Graphics](references/graphics.md), [Appearance](references/appearance.md), [Materials and lighting](references/materials-and-lighting.md) |
| Compute, generate geometry or build meshes | [Math](references/mathematics.md), [Physics](references/physics.md), [Primitives](references/primitive-geometry.md), [Mesh construction](references/mesh-construction.md), [Compute and Memory](references/device-memory-compute.md), [Scheduler](references/scheduler.md) |
| Add control artwork, virtual panes, windows or input | [UI](references/ui.md), [Panes and windows](references/windowing.md), [Input](references/input.md), [Event and Runtime](references/event-and-runtime.md) |
| Load and run scripts, bind native functions or isolate execution | [Embedding](references/embedding.md) |
| Select dependencies, check ownership, or run a working example | [Build and SDK packages](references/build-and-dependencies.md), [Architecture](references/architecture.md), [Resource lifecycle](references/resource-lifecycle.md), [Examples](references/examples.md), [Testing](references/testing-and-benchmarks.md) |

This revision was checked against commit `ebd66a2` and SDK `3.26.1202`. Recheck the active checkout when applying it.

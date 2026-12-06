# About Sulfur

Sulfur is a compute-first, general-purpose C23 development foundation. It brings the same mathematical, execution, scene and media capabilities to command-line research tools, simulations, desktop software, interactive visualization and games.

## Why Sulfur exists

Native applications often need the same building blocks at very different scales. A numerical tool can begin with scalar Math, adopt adaptive execution for bulk operations and add a window for visualization. A media tool can use Audio or Video independently, then choose the same rendering and UI capabilities as a desktop application.

## How the API fits together

1. Start with a high-level operation such as `sulfur_scene_load` or `sulfur_video_load`. The application provides a location and Sulfur handles retrieval, format identification and adapter selection.
2. Use foundational capabilities directly when you need control over the operation. Math, Mesh, Scene, Graphics, Audio and Event expose independent interfaces.
3. Use specialized APIs for operations such as inspecting glTF accessors, configuring a codec, or importing a native Vulkan resource.

The [architecture](architecture.html) explains which subsystem owns each capability. The [API guide](reference.html) follows the same order.

## Direction

Sulfur aims to keep CPU-only workloads independent of graphical infrastructure, make supported GPU acceleration automatic, and use shared representations across formats. Linux x86-64 is the current SDK target. The [capabilities](capabilities.html) page describes current coverage and known gaps.

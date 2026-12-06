# Capabilities

Sulfur's public operations are grouped by capability. The SDK availability, format limits and platform requirements vary by module.

## Scientific computing and mathematics

Native FP32 and FP64 vector, matrix, transform and coordinate operations run without Vulkan. Bulk Math covers reductions, sorting, signal processing, FFT, statistics and differential equations through the applicable native and execution-enabled APIs. [Math reference]({{api:sulfur_mat4f_identity}})

## GPU computation and adaptive scheduling

Compute accepts declared SPIR-V programs and prepares logical pipelines without an application-facing device argument. Device and Memory handle compatible placement. Scheduler distributes suitable partitionable host workloads and measures execution costs. Adaptive Math chooses among its supported CPU and GPU execution strategies. [Execution guide](technical-reference.html#adaptive-scheduler)

## Physics and simulation

The Math library includes N-body gravity, circle contacts, electrostatics, heat diffusion, ODE integration, spatial queries and geometric analysis. Use its reusable operations in a headless simulation or feed results into Graphics. [Physics and geometry](technical-reference.html#mathematics-library)

## 2D and 3D graphics

Vulkan renders to native presentation targets and offscreen images. Graphics supports vector shapes, SVG, text, textures, 3D meshes, material shading, lights and shadows. Visual resources use a common drawing operation. [Graphics guide](technical-reference.html#graphics)

## Scene and mesh processing

Scene manages hierarchical occurrences and overrides. Mesh owns topology, attributes and material associations. The generic scene loader identifies glTF, GLB, OBJ and FBX, plus X3D when the adapter is available. Nested X3D Inline can compose supported scene formats. [Scene documents](technical-reference.html#format-independent-scene-documents)

## Animation

Native tracks, interpolation, sampling and evaluation support application-authored animation. The scene runtime can play multiple independent model animation clips. Graphics uses shared mesh data for morph targets and skeletal deformation where supported. [Scene animation](reference.html#scene)

## Windowing and user interfaces

Native windows use Wayland. Sulfur includes input routing, controls, modal panes, layouts and UI artwork from raster images and SVG. Virtual panes also work without native windowing. [UI and layouts](technical-reference.html#pane-layout)

## Audio and spatial sound

Audio includes playback, capture, graphs, offline rendering, spatial sound, Ambisonics, binaural rendering and acoustics. PipeWire is the Linux system backend when its companion is installed. [Audio guide](technical-reference.html#audio)

## Video playback and recording

The integrated video loader handles WebM with AV1 and optional Opus. Playback manages timing, decoder feeding, seeking and looping. Recording can capture Graphics targets and source audio with deterministic timestamps. [Video guide](video.html)

## Embedded scripting

Common bindings and context operations support QuickJS, CPython, Java and WebAssembly through the available adapters. Dedicated Linux workers support restricted execution policies. Some language and artifact features depend on the selected adapter. [Scripting guide](technical-reference.html#embedded-languages)

## Networking and WebTransport

Sulfur includes HTTP(S), typed events and a resource resolver. Native QUIC/WebTransport with streams and datagrams is an optional companion staged separately. [Networking guide](technical-reference.html#optional-webtransport)

## Resource loading and formats

Use the appropriate capability loader for local paths, supported URLs, application-provider locations or memory. Register a custom URI scheme once. Shared resolution handles supported relative references and nested assets. [Resource loading](technical-reference.html#resource-loading)

## Supported platforms and limits

The released SDK targets Linux x86-64. Vulkan and native Wayland features depend on the host setup. Importer coverage varies with source features and extensions. The current Linux audio backend is PipeWire. Windows audio through WASAPI and MMDevice is [planned](technical-reference.html#planned-platform-support).

# Architecture and modularity

Sulfur's foundational libraries expose reusable operations. Adapters translate formats, codecs, languages and platform services into common representations. The build or installed SDK determines adapter availability. The application works with capabilities and operational requirements.

## Foundational ownership

| Owner | Responsibility |
| --- | --- |
| Math and Mesh | Numerical and geometric algorithms, plus reusable mesh data and topology |
| Scene and Animation | Definitions, occurrences, spatial state, clips and evaluation |
| Device, Memory, Compute and Scheduler | Logical devices, resource placement, dispatch and workload distribution |
| Graphics | Vulkan targets, draw operations, shaders and synchronization |
| Assets and Formats | Resource identity and retrieval, format identification and adapter dispatch |
| Audio, Video and Embed | Media processing and playback, common scripting contexts and bindings |
| Event, Input and Runtime | Event delivery, user input and optional application lifecycle |

Read the [full architectural contract](technical-reference.html#architectural-contract) for requirements on public interfaces and dependency boundaries.

## Select packages for your application

| Application | Start with | Add when needed |
| --- | --- | --- |
| Headless scientific computation | `sulfur-math` | `sulfur-compute` for adaptive Math, custom SPIR-V or Scheduler |
| Desktop application | `sulfur-graphics`, `sulfur-window` | `sulfur-ui` for controls, `sulfur-graphics-svg` for visual resources |
| Offscreen UI or virtual panes | `sulfur-pane` | `sulfur-ui` for controls |
| Scene or mesh processing | `sulfur-scene` | `sulfur-format-scene` for import, `sulfur-format-x3d` for X3D |
| Media processing | `sulfur-audio` or `sulfur-video` | `sulfur-format-audio`, `sulfur-format-video`, and platform or rendering companions as needed |
| Full graphics application | `sulfur-graphics` | Scene documents, native windows and individual Graphics bridges |
| Scripting host | `sulfur-embed` | The language companion and compatible runtime |

Modular packages carry their link dependencies through pkg-config. The `sulfur-format` pkg-config bundle aggregates the installed format groups. `sulfur-monolithic` selects the bundled library while its backend and language companions remain separately selectable. [Distribution details](technical-reference.html#linux-sdk-distribution)

## Execution capabilities

Native Math can run independently of GPU initialization. Context-taking Math selects a supported strategy based on available implementations and measured workload costs. Custom compute callers describe a shader and its buffers. Scheduler additionally accepts partitionable host workloads, reuses execution resources and balances work across compatible devices. [Execution details](technical-reference.html#adaptive-scheduler)

## How a resource reaches an application

<div class="flow" role="list" aria-label="Scene loading flow">
  <div role="listitem"><strong>Location</strong><span>File, URL, or application provider</span></div>
  <div role="listitem"><strong>Assets</strong><span>Resolve, retrieve, and bound dependencies</span></div>
  <div role="listitem"><strong>Adapter</strong><span>Translate the identified scene format</span></div>
  <div role="listitem"><strong>Scene</strong><span>Instantiate, animate, and render through shared APIs</span></div>
</div>

---
name: vulkan
description: Apply Vulkan API, resource lifecycle, memory, synchronization, graphics, compute, shader, and validation standards when creating, reviewing, debugging, or changing Vulkan code.
---

# Vulkan Engineering

Apply the relevant rules below to the project's target Vulkan version and actual graphics or compute requirements. Use [the C skill](../c/SKILL.md) as well when the implementation is in C. The user's request and repository instructions take precedence if they impose a narrower scope or stricter rule.

## Vulkan Standards

- Follow the official Khronos Vulkan specification.
- Use the Vulkan version configured by the project.
- Do not assume the newest Vulkan version is available on the target device.
- Use current, non-deprecated Vulkan functionality when supported by the project's target version.
- Check physical device capabilities before using optional features.
- Check extension availability before enabling extensions.
- Distinguish between instance extensions, device extensions, and feature requirements.
- Enable only the features and extensions required by the application.
- Do not assume NVIDIA, AMD, Intel, or other vendor-specific behavior.
- Do not require vendor-specific extensions without explicit approval.
- Query device limits rather than hardcoding hardware assumptions.
- Use Vulkan-defined types, flags, constants, and structures.
- Correctly initialize `sType` and `pNext` for Vulkan structures.
- Do not invent Vulkan API functions or structure members.

## Vulkan Architecture

- Keep Vulkan infrastructure independent of application-specific rendering or computation.
- Do not introduce scene graphs, entity systems, rendering frameworks, or game-engine abstractions unless requested.
- Keep graphics and compute functionality independently usable where applicable.
- Compute-only applications must not require windowing, surfaces, or swapchains.
- Share common device, memory, queue, descriptor, pipeline, and synchronization infrastructure where appropriate.
- Do not duplicate Vulkan infrastructure unnecessarily.
- Preserve access to native Vulkan handles when required by the public API.
- Do not introduce abstractions that unnecessarily restrict access to Vulkan functionality.
- Clearly distinguish owned Vulkan handles from externally supplied or borrowed handles.
- Do not destroy resources owned by the caller.

## Vulkan Resource Lifecycle

- Every created Vulkan resource must have a clearly defined owner.
- Every owned Vulkan resource must have a corresponding destruction or release operation.
- Destroy resources in an order consistent with Vulkan lifetime requirements.
- Ensure resources are no longer in use by the GPU before destroying or reusing them.
- Correctly handle partial initialization and creation failures.
- Do not destroy uninitialized or invalid handles.
- Follow Vulkan rules for externally synchronized objects.
- Keep resource ownership and lifecycle management explicit.
- Do not rely on application shutdown to release resources.
- Do not create and destroy expensive Vulkan objects unnecessarily.
- Reuse appropriate resources across frames and compute dispatches.
- Handle device loss and other applicable Vulkan failure conditions explicitly.

## Vulkan Memory Management

- Query memory requirements before allocating or binding memory.
- Select memory types using actual device memory properties.
- Do not assume host-visible memory is device-local or host-coherent.
- Respect memory alignment, allocation size, and buffer offset requirements.
- Correctly flush and invalidate non-coherent mapped memory.
- Respect `nonCoherentAtomSize` and other applicable device limits.
- Use staging buffers where appropriate.
- Avoid unnecessary transfers between host and device memory.
- Avoid unnecessary individual device memory allocations.
- Do not introduce a custom Vulkan memory allocator without justification.
- If an external memory allocator is used, follow its ownership and lifetime contracts.
- Ensure CPU and GPU memory accesses are properly synchronized.

## Vulkan Synchronization

- Treat synchronization as a correctness requirement, not an optimization.
- Explicitly account for execution dependencies and memory dependencies.
- Use appropriate pipeline stages and access masks.
- Use fences, semaphores, events, and barriers according to their intended semantics.
- Use modern synchronization APIs when supported by the project's target Vulkan version.
- Do not use overly broad synchronization merely to hide validation errors.
- Do not use `vkDeviceWaitIdle` or `vkQueueWaitIdle` as routine synchronization mechanisms.
- Idle waits are acceptable when justified, such as controlled shutdown.
- Account for queue-family ownership transfers where required.
- Correctly synchronize host and device memory access.
- Do not reset or reuse command buffers while they are pending execution.
- Do not reuse fences, semaphores, descriptor sets, or other resources in violation of their lifecycle requirements.
- Ensure command pools, descriptor pools, queues, and other externally synchronized objects are accessed safely.
- Never assume that Vulkan commands execute synchronously with the calling CPU thread.
- Never assume successful command submission means execution has completed.

## Vulkan Graphics

Where graphics functionality is applicable:

- Correctly manage surfaces, swapchains, images, and image views.
- Query supported surface formats, presentation modes, and surface capabilities.
- Handle swapchain recreation and window resizing.
- Handle applicable out-of-date and suboptimal swapchain results.
- Account for minimized windows and zero-sized rendering surfaces.
- Correctly manage image layouts and image ownership.
- Use appropriate image usage flags, formats, and sample counts.
- Ensure pipeline state matches rendering attachment requirements.
- Keep frame synchronization and resource ownership explicit.
- Avoid unnecessary pipeline recreation.
- Do not introduce graphics dependencies into compute-only functionality.

## Vulkan Compute

Where compute functionality is applicable:

- Support headless execution.
- Select queue families that support the required compute capabilities.
- Do not assume compute queues are dedicated or independent of graphics queues.
- Query supported workgroup sizes, workgroup counts, shared memory limits, and invocation limits.
- Calculate dispatch dimensions correctly.
- Account for workloads that are not exact multiples of workgroup sizes.
- Ensure shader buffer accesses remain within valid bounds.
- Use appropriate storage buffers, storage images, and descriptor types.
- Ensure host and shader data layouts are compatible.
- Respect buffer alignment and descriptor range requirements.
- Synchronize dependent compute dispatches correctly.
- Do not assume a workgroup barrier synchronizes separate workgroups.
- Avoid unnecessary host-to-device and device-to-host transfers.
- Avoid unnecessary CPU waits between dependent GPU operations.
- Preserve intermediate results on the GPU where practical.
- Check support for optional numerical types, precision, atomic operations, and subgroup functionality.
- Do not assume a fixed subgroup size.
- Do not assume all GPUs have identical floating-point behavior.
- Validate computational results against known reference results where practical.
- Use appropriate numerical tolerances when comparing floating-point results.

## Shader Development

- Use the shader language and compiler established by the project.
- Do not introduce additional shader languages without approval.
- Compile shaders to SPIR-V using the configured Vulkan target environment.
- Validate generated SPIR-V.
- Treat shader compilation failures as build failures.
- Keep shader compilation reproducible.
- Do not silently substitute stale compiled shaders after compilation failures.
- Ensure descriptor bindings, push constants, specialization constants, and shader interfaces match host-side definitions.
- Ensure host and shader structure layouts are compatible.
- Account for padding, alignment, and applicable buffer layout rules.
- Avoid unnecessary shader branching and divergent execution in performance-sensitive workloads.
- Do not sacrifice correctness for speculative shader optimizations.
- Benchmark shader optimizations against representative workloads.
- Do not manually edit generated SPIR-V binaries.

## Concurrency

- Clearly define thread ownership of mutable state.
- Avoid unsynchronized access to shared mutable data.
- Use appropriate synchronization primitives.
- Do not use `volatile` as a substitute for atomic operations or synchronization.
- Use standard C atomic operations where appropriate.
- Document nontrivial memory ordering requirements.
- Avoid unnecessary locks and contention.
- Do not introduce lock-free algorithms without a demonstrated need.
- Distinguish CPU thread synchronization from GPU execution synchronization.
- Do not assume Vulkan objects are safe for concurrent host access.
- Verify concurrency behavior using appropriate tests and analysis tools.

## Build System

- Follow the existing build system.
- Use CMake for new projects unless otherwise specified.
- Use target-based CMake configuration.
- Avoid global compiler and linker settings where target-specific settings are appropriate.
- Keep debug, release, and diagnostic build configurations distinct.
- Use explicit and reproducible dependency versions where practical.
- Do not hardcode developer-specific filesystem paths.
- Do not download or install dependencies without authorization.
- Do not modify system-wide configuration without authorization.
- Do not suppress compiler warnings to achieve a successful build.
- Treat warnings in project-owned code as errors.
- Do not apply project-specific warning requirements indiscriminately to third-party dependencies.
- Support GCC and Clang where practical.
- Support additional compilers when required by the project.
- Do not introduce unnecessary build steps or generated artifacts.

## Testing and Validation

- All modified code must compile successfully.
- Successful compilation alone does not establish correctness.
- Execute relevant tests after making changes.
- Add or update tests when introducing or modifying behavior.
- Test successful operations, invalid inputs, failure paths, and boundary conditions.
- Test partial initialization and resource cleanup.
- Test repeated initialization and destruction where applicable.
- Use AddressSanitizer and UndefinedBehaviorSanitizer in diagnostic builds where supported.
- Use ThreadSanitizer in a separate compatible build for concurrency testing where appropriate.
- Use Vulkan validation layers during development and testing.
- Enable synchronization validation where applicable.
- Investigate Vulkan validation errors rather than suppressing them.
- Use GPU-assisted validation where appropriate and supported.
- Validate compute results against known expected results or reference implementations.
- Use software Vulkan implementations for automated testing where appropriate.
- Do not treat software Vulkan testing as a replacement for testing on physical GPU hardware.
- Do not modify or remove tests merely to accommodate incorrect implementations.
- Do not claim that a test passed unless it was actually executed.

## Performance

- Prioritize algorithmic efficiency over micro-optimizations.
- Avoid unnecessary allocations, copies, conversions, and synchronization.
- Avoid redundant Vulkan commands and state changes.
- Minimize unnecessary CPU-to-GPU and GPU-to-CPU transfers.
- Batch operations where appropriate.
- Avoid unnecessary blocking operations.
- Measure performance before introducing complex optimizations.
- Use Vulkan timestamp queries where supported to measure GPU execution.
- Distinguish CPU submission time from GPU execution time.
- Benchmark representative workloads.
- Do not claim performance improvements without supporting measurements.
- Do not compromise correctness or maintainability for unverified performance benefits.

## Completion Requirements

Before declaring a task complete:

1. Review all modified source files.
2. Verify external API usage against actual headers or specifications.
3. Build the affected targets.
4. Resolve compiler errors and project-owned warnings.
5. Execute relevant tests.
6. Check for memory management and resource lifecycle problems.
7. Check Vulkan validation output when Vulkan functionality is affected.
8. Verify that changes remain within the requested scope.
9. Review the final diff for unintended modifications.

Report:

- What was changed.
- Why it was changed.
- Which builds were executed.
- Which tests were executed.
- Any compiler or Vulkan validation warnings.
- Any unresolved issues.
- Any assumptions or decisions not explicitly authorized.
- Any verification that could not be performed.

Never claim successful compilation, execution, testing, or validation without having actually performed it.

If the environment prevents verification, explicitly state the limitation. Do not represent unverified code as a completed, working implementation.

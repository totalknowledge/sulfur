---
name: c
description: Apply C language, public API, ownership, error handling, build, and testing standards when creating, reviewing, debugging, or changing C code.
---

# C Engineering

Apply the relevant rules below to the current C project. Use its configured C standard and established conventions; use C23 for a new project unless specified otherwise. The user's request and repository instructions take precedence if they impose a narrower scope or stricter rule.

## General Engineering Principles

- Write clean, maintainable, production-quality C.
- Prioritize correctness, simplicity, reliability, and performance.
- Follow the existing project architecture and established conventions.
- Do not introduce architectural changes without explicit approval.
- Do not modify unrelated code.
- Do not introduce dependencies without justification and approval.
- Do not implement functionality that was not requested.
- Do not introduce abstractions solely for hypothetical future requirements.
- Prefer straightforward implementations over unnecessary indirection.
- Do not create single-use helper functions solely to reduce cyclomatic or cognitive complexity. Simplify the control flow instead.
- Never invent functions, types, constants, structures, or external API signatures.
- Consult actual installed headers, official specifications, and dependency documentation.
- Do not create unnecessary documentation, configuration, or source files.
- Do not commit, push, or publish changes without explicit authorization.

## C Language Standards

- Use C23 for new projects unless otherwise specified.
- Respect the configured C standard in existing projects.
- Use standard C rather than compiler-specific extensions unless explicitly required.
- Do not introduce C++ into C projects.
- Use standard library functionality where appropriate.
- Use fixed-width integer types from `stdint.h` where integer width matters.
- Use `size_t` for memory sizes and appropriate array indices.
- Use `bool`, `true`, and `false` for Boolean values.
- Use `const` wherever data is not intended to be modified.
- Use enumerations for well-defined sets of values.
- Use structures to represent related data.
- Avoid unnecessary type casting.
- Never cast pointers merely to suppress compiler warnings.
- Avoid undefined, unspecified, and implementation-dependent behavior where practical.
- Do not assume a particular pointer size, byte order, or structure alignment.

## Naming and Formatting

- Use descriptive, self-documenting names.
- Avoid ambiguous abbreviations and single-character variable names except conventional loop indices.
- Use `snake_case` for functions and variables unless established project conventions differ.
- Use consistent naming conventions for structures, enumerations, and typedefs.
- Use uppercase names for macros and enumeration constants where appropriate.
- Prefix public symbols consistently to prevent namespace collisions.
- Always use braces for conditional statements and loops, including single-statement bodies.
- Prefer early returns where they simplify control flow.
- Avoid unnecessary nesting.
- Comments should explain why something is done, not restate what the code does.
- Do not add redundant or obvious comments.
- Preserve existing formatting conventions.

## Source and Header Organization

- Public headers define the supported public API.
- Internal implementation details must remain private.
- Use opaque structures when callers do not need access to implementation details.
- Use `static` for functions and variables that do not require external linkage.
- Headers must be self-contained.
- Use include guards or the project's established equivalent.
- Do not place non-static function definitions or mutable global variable definitions in headers.
- Include only necessary dependencies.
- Avoid circular header dependencies.
- Do not expose third-party implementation details through public interfaces unless intentionally part of the API.
- Keep platform-specific implementations isolated from platform-independent functionality.

## Memory Management

- Every allocation must have a clearly defined owner.
- Every owned allocation must have a corresponding release operation.
- Ownership transfers must be explicit.
- Document whether pointers are owned, borrowed, transferred, or nullable when the contract is not obvious.
- Check allocation results before accessing allocated memory.
- Check allocation size calculations for integer overflow.
- Never access freed memory.
- Never return pointers to stack-allocated data.
- Never read or write outside allocated memory.
- Never double-free memory.
- Do not silently discard allocation failures.
- Preserve the original allocation when `realloc` fails.
- Initialize structures and variables before use.
- Do not assume allocated memory is zero-initialized.
- Ensure partially initialized objects can be safely cleaned up.
- Ensure failure paths release all resources acquired by the operation.
- Use a centralized cleanup path where it simplifies resource management.
- Structured `goto` cleanup is acceptable in C when it improves correctness and avoids duplicated cleanup logic.
- Avoid unnecessary heap allocations, particularly in frequently executed operations.
- Avoid hidden allocations in performance-sensitive public APIs.
- Do not introduce custom allocators without a demonstrated requirement.

## Error Handling

- Check the return values of operations that can fail.
- Propagate errors rather than silently swallowing them.
- Use consistent error reporting conventions.
- Do not use assertions as a substitute for runtime validation or error handling.
- Assertions are appropriate for internal invariants and programming errors.
- Libraries must not terminate the calling application unless explicitly required by their contract.
- Error messages must provide sufficient context to diagnose the failure.
- Cleanup must occur on both successful and unsuccessful execution paths.
- Do not suppress errors to make tests or builds pass.
- Do not introduce unreachable or contradictory error states.

## Public API Design

- Keep public APIs consistent, predictable, and minimal.
- Separate public API contracts from internal implementation.
- Clearly define object creation, initialization, ownership, and destruction.
- Use consistent parameter ordering and return conventions.
- Avoid unnecessary wrapper functions.
- Do not expose mutable global state.
- Avoid implicit initialization and hidden side effects.
- Public APIs must validate externally supplied arguments as appropriate.
- Do not perform redundant validation of invariants already guaranteed internally.
- Maintain source and binary compatibility where the project promises them.
- Do not change public function signatures without explicit approval.
- Prefer opaque handles for objects whose internal representation may change.
- Document thread-safety guarantees and restrictions.
- Clearly distinguish synchronous operations from asynchronous operations.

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

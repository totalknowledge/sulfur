# Embedded Languages Subsystem

**Headers** — `<sulfur/embed.h>` and adapter, value, binding, runtime and sandbox headers under `<sulfur/embed/>`.
**Bazel targets** — `//:sulfur_embed`, `//:sulfur_embed_runtime` and the adapter and worker targets in [build-and-dependencies.md](build-and-dependencies.md).

## 1. Load scripts and manage contexts

Use `sulfur_embed_load(location, config, &context, &diagnostic)` for trusted scripts with a recognized suffix. It creates and initializes a context and loads the script or artifact. Locations use the Asset resolver. JavaScript uses `.js` or `.mjs`, Python uses `.py`, WebAssembly uses `.wasm`, and Java uses `.class` or `.jar`. Use `sulfur_embed_load_memory(language, bytes, size, config, &context, &diagnostic)` for bytes. Canonical language identifiers are `javascript`, `python`, `webassembly`, and `java`. Java and WebAssembly expect artifacts. Use trusted artifacts compatible with the linked runtime.

Use `sulfur_embed_context_open(language, config, &context, &diagnostic)` to open an initialized empty context when bindings must be available before execution. Register common bindings and call `sulfur_embed_execute` with the needed operation. The build or shared SDK installation supplies the language adapter. See [Build and SDK packages](build-and-dependencies.md) for the target and library names.

```c
#include <sulfur/embed.h>

sulfur_status run_trusted_script(const char *location, sulfur_embed_diagnostic *diagnostic)
{
    sulfur_embed_context *context = NULL;
    sulfur_status status = sulfur_embed_load(location, NULL, &context, diagnostic);
    if (context != NULL) {
        sulfur_status cleanup = sulfur_embed_context_destroy(context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = cleanup;
        }
    }
    return status;
}
```

A script execution error can leave a context to inspect and destroy. Use the current owner thread for execution, registration, value release and destruction. For supported idle contexts, release and acquire thread ownership with `sulfur_embed_context_release_thread` and `sulfur_embed_context_acquire_thread`. Detach Event and Runtime registrations and release retained values first. Serialize interruption and ownership transfer against destruction.

Use the explicit registry and adapter-based context creation when implementing adapters or specialized runtime management. Inspect capabilities before requesting optional operations such as job processing, interruption or native handles. In-process context separation and interpreter limits scope runtime state. For untrusted execution use the existing host policy and worker mechanism below.

## 2. Python and QuickJS Adapter Specifics

- **Python (`<sulfur/embed/python.h>`, `//:sulfur_embed_python`)**:
  - Embeds pinned CPython `3.15.2` on Linux `x86_64`. Pass `--define sulfur_python=free_threaded` to Bazel to select the `3.15t` free-threaded build.
  - Each `sulfur_embed_context` owns an isolated **subinterpreter**; process-wide CPython initialization is shared. Optional `sulfur_embed_python_config { home, allow_threads }` is passed via `cfg.adapter_config`.
  - Interruption and `time_limit_ns` are cooperative at Python trace events (long-running native C calls won't interrupt until returning to bytecode). Native C extensions must support multi-phase init / subinterpreters and the chosen ABI (`3.15` vs `3.15t`).
  - Optional finalization: if the adapter initialized CPython, that initializing thread may call `sulfur_embed_python_finalize()` **only after** all contexts are destroyed and no other Python clients remain.
- **JavaScript (`<sulfur/embed/javascript.h>`, `//:sulfur_embed_javascript`)**:
  - Embeds QuickJS (`2026-06-04`). Each context owns its own `JSRuntime` + `JSContext`.
  - Register native bindings with `binding.space != NULL` *before* importing that native ES module; `SULFUR_EMBED_LOAD_MODULE` loads ES module source, and `SULFUR_EMBED_PROCESS_TASKS` (or `sulfur_embed_jobs_add`) drains microtask/Promise jobs.

## 3. Values, Typed Buffers, and Native Bindings (`value.h`, `binding.h`)

- **Value Ownership (`sulfur_embed_value`)**:
  - Zero-initialized `{0}` is `SULFUR_EMBED_NULL`. Plain struct assignment borrows; `sulfur_embed_value_retain(&src, &dst)` retains/deep-copies; `sulfur_embed_value_release(&val)` releases.
  - **Critical Destruction Rule**: Any `sulfur_embed_value` holding a `RUNTIME_OBJECT`, `CALLABLE`, or runtime-backed `BUFFER` **must** be released with `sulfur_embed_value_release` on the context's owner thread **before** calling `sulfur_embed_context_destroy(ctx)`! Otherwise `sulfur_embed_context_destroy` returns `SULFUR_STATUS_RESOURCE_BUSY` (after having already detached Event/Runtime registrations).
- **Typed CPU Buffers (`SULFUR_EMBED_BUFFER`, `sulfur_embed_buffer`)**:
  - Supports `I8/U8/I16/U16/I32/U32/I64/U64/F32/F64` up to `32` dimensions (`sulfur_embed_buffer_validate`, `sulfur_embed_buffer_contiguous`).
  - **Zero-copy export from C**: Attach an owner via `sulfur_embed_value_own(&val, release_cb, user)` (e.g., a no-op `release_cb` while C keeps stack/heap memory alive).
    - **Python** exports multidimensional & strided read-only or writable `memoryview`-compatible buffers zero-copy!
    - **QuickJS** exports zero-copy `TypedArray`/`ArrayBuffer` views **only** when the buffer is 1D, contiguous, native-endian, aligned, and **`writable == true`**; otherwise it copies. Buffers returned *from* QuickJS to C are copied because JS code can detach `ArrayBuffer`s.
  - Always synchronize CPU/GPU access—never pass an unmapped device-only `sulfur_buffer` to scripts!
- **Reusable Native Bindings (`sulfur_embed_register_bindings`)**:
  - One `const sulfur_embed_binding[]` array (`SULFUR_EMBED_BIND_FUNCTION`, `CONSTANT`, `CLASS` with `construct`, `destroy`, `methods[]`, `properties[]`) works unmodified on **both** Python and QuickJS (`space == NULL` installs into globals; `space = "mod"` installs into a named module).
  - Use `sulfur_embed_register_typed_binding` and `sulfur_embed_signature` for the same native function across JavaScript, Python, Java and WebAssembly. Its arguments are borrowed and owned results transfer to the adapter.

## 4. Event Loop and Runtime Integration (`<sulfur/embed/runtime.h>`, `//:sulfur_embed_runtime`)

All registrations run on the context's owner thread (`callback.function` can be a global `SULFUR_EMBED_STRING` name or retained `SULFUR_EMBED_CALLABLE`):
- `sulfur_embed_event_on(ctx, events, &type, priority, &cb, optional_convert_fn, &reg)` / `sulfur_embed_event_send(ctx, events, &type, &payload, enqueue)`
- `sulfur_embed_timer_add(ctx, loop, delay_ns, repeating, &cb, &reg)`
- `sulfur_embed_hook_add(ctx, runtime, phase, priority, &cb, &reg)`
- `sulfur_embed_jobs_add(ctx, runtime, phase, priority, job_limit, &reg)` *(drains QuickJS Promise jobs at the chosen Runtime phase)*
- Remove explicitly with `sulfur_embed_registration_remove(ctx, reg)` (or automatically when `sulfur_embed_context_destroy` runs before borrowed `events`/`loop`/`runtime` are destroyed).

See `examples/embed/languages.c`.

## Execution Policies and Dedicated Workers

Use `<sulfur/execution_policy.h>`, `<sulfur/sandbox.h>`, and
`<sulfur/embed/sandbox.h>` for host-owned execution policy and Linux workers.
Use in-process contexts for trusted code. QuickJS and WebAssembly support
restricted contexts with named module and binding policies. Descendant grants
match complete namespace segments. Worker execution
requires a host-selected executable and a successful OS isolation handshake.
Submit requests asynchronously and service the worker through the Event Loop.
Register only named broker functions with bounded typed values, and revoke
opaque handles when their backing resources expire. Consult the README for
kernel requirements, supported runtime targets, and current limitations.

## Java and WebAssembly

- Java uses `<sulfur/embed/java.h>`, `//:sulfur_embed_java`, and
  `sulfur_embed_java_adapter`. Contexts share a process JVM and have independent
  loaders and bindings. Follow the class artifact and static method
  calling conventions in `examples/embed/sandbox_workloads.c`.
- WebAssembly uses `<sulfur/embed/webassembly.h>`,
  `//:sulfur_embed_webassembly`, and `sulfur_embed_webassembly_adapter`.
  Configure stack, page and instruction limits with
  `sulfur_embed_webassembly_config`. Use
  `sulfur_embed_register_typed_binding` for common typed native imports and
  the public read/write functions for checked linear-memory access.
- Both adapters and their dedicated workers target Linux x86-64. Consult
  `examples/embed/BUILD.bazel` for Bazel-built artifacts and worker runfiles.

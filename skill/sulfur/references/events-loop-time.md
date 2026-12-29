# Events, Event Loop, Clocks, and Runtime

Event, Event Loop, and Runtime are lightweight, independent subsystems with **zero** dependencies on Vulkan, Graphics, Math, Windowing, Audio, or UI. Use only the layer you need:
1. **`sulfur_event_context`** — Typed pub/sub, endpoint graphs, and thread-safe FIFO event queues.
2. **`sulfur_event_loop`** — Linux `epoll` / `eventfd` / `timerfd` multiplexing and monotonic nanosecond timers *(declared in `<sulfur/event.h>` — there is no separate `<sulfur/event_loop.h>` header)*.
3. **`sulfur_runtime`** — Optional 13-phase application loop with fixed-timestep accumulation, pacing, and zero-CPU event-driven sleep. Never treat `sulfur_runtime` as mandatory for simple tools or headless scripts.

## Targets, Packages, and Headers

| Capability | Bazel Target | SDK Package | Public Headers |
| --- | --- | --- | --- |
| Typed Event Bus, Endpoint Graphs, Linux Event Loop & Timers | `//:sulfur_event` | `sulfur-core` | `<sulfur/event.h>` |
| 13-Phase Application Runtime & Timestep Scheduler | `//:sulfur_runtime` | `sulfur-core` | `<sulfur/runtime.h>` |

## 1. High-Level API: 13-Phase Runtime (`<sulfur/runtime.h>`)

Use `sulfur_runtime` when coordinating input polling, fixed-step simulation, variable updates, and on-demand rendering. It owns an internal `sulfur_event_context` and `sulfur_event_loop` (borrow them via `sulfur_runtime_get_events` and `sulfur_runtime_get_event_loop`; never destroy borrowed handles).

### Execution Modes (`sulfur_runtime_mode`)
- `SULFUR_RUNTIME_CONTINUOUS` — Runs continuously; optionally paced by `tick_interval_ns`, `frame_interval_ns`, or custom `external_pace` callback.
- `SULFUR_RUNTIME_FIXED_RATE` — Paces ticks to `tick_interval_ns` (or `fixed_delta_ns`).
- `SULFUR_RUNTIME_EVENT_DRIVEN` — Sleeps inside `sulfur_event_loop_wait` with **zero idle CPU burn** until an FD event, timer, `sulfur_runtime_request_render`, or `sulfur_runtime_request_stop` wakes it.
- `SULFUR_RUNTIME_MANUAL` — Application calls `sulfur_runtime_tick(rt)` explicitly (ideal for deterministic tests and `--frames N` drivers).

### The 13 Standard Phases (Execution Order)
1. **Startup** (`sulfur_runtime_initialize` or start of `sulfur_runtime_run`):
   - `SULFUR_RUNTIME_INITIALIZE` -> `SULFUR_RUNTIME_STARTUP` *(if either fails, Runtime automatically runs `CLEANUP`)*.
2. **Per-Tick** (`sulfur_runtime_tick` or each iteration of `sulfur_runtime_run`):
   - `SULFUR_RUNTIME_BEGIN_TICK`
   - `SULFUR_RUNTIME_POLL` *(collects `sulfur_event_loop` FD sources and timers)*
   - `SULFUR_RUNTIME_DISPATCH` *(dispatches queued events)*
   - `SULFUR_RUNTIME_FIXED_UPDATE` *(runs `0..max_fixed_updates` times when `fixed_delta_ns > 0`, advancing `simulation_time_ns` and setting `interpolation ∈ [0, 1)`)*
   - `SULFUR_RUNTIME_UPDATE` *(variable `delta_ns`, `elapsed_ns`)*
   - `SULFUR_RUNTIME_PREPARE` -> `SULFUR_RUNTIME_RENDER` -> `SULFUR_RUNTIME_PRESENT` *(skipped when `render_on_demand == true` and no render was requested)*
   - `SULFUR_RUNTIME_END_TICK`
3. **Teardown** (`sulfur_runtime_shutdown` or exit of `sulfur_runtime_run`):
   - `SULFUR_RUNTIME_SHUTDOWN` -> `SULFUR_RUNTIME_CLEANUP`

### Runtime Operations
```c
sulfur_runtime_configuration cfg = {
    .mode = SULFUR_RUNTIME_EVENT_DRIVEN,
    .fixed_delta_ns = 16666667ULL, /* ~60 Hz fixed update */
    .max_elapsed_ns = 100000000ULL,
    .max_fixed_updates = 4,
    .render_on_demand = true,
};
sulfur_runtime *rt = NULL;
sulfur_runtime_create(&cfg, &rt);
sulfur_runtime_hook_add(rt, SULFUR_RUNTIME_RENDER, 0, on_render, app, &hook_id);
sulfur_runtime_on(rt, &sulfur_window_event_type, 0, on_window, app, &sub_id);
sulfur_runtime_run(rt);
sulfur_runtime_destroy(rt);
```
- **Hooks & Custom Phases**: `sulfur_runtime_hook_add` (higher `int priority` runs first), `hook_enable`, `hook_remove`. Insert custom DAG phases with cycle rejection via `sulfur_runtime_add_phase(rt, after, before, &custom_phase)`.
- **On-Demand Rendering**: Calling `sulfur_runtime_request_render(rt)` during `POLL`/`DISPATCH`/`FIXED_UPDATE`/`UPDATE` renders in the same tick when the frame is eligible. Calling it during `RENDER` schedules the next eligible tick.
- **Live Frame-Rate Limit**: On the Runtime owner thread, use `sulfur_runtime_set_frame_rate_limit(rt, fps)` and `sulfur_runtime_get_frame_rate_limit(rt, &fps)`. Zero removes the cap. Positive rates are converted to a minimum interval rounded up to a whole nanosecond. The getter reports the rate represented by that interval, including a configured `frame_interval_ns`. The cap gates Prepare, Render, and Present. Event-driven Runtime keeps deferred redraws pending and wakes at the frame deadline. For per-window VSync and presentation preferences, use the Window APIs in [graphics.md](graphics.md).
- **State & Stopping**: Inspect with `sulfur_runtime_get_state(rt)` (`CREATED`, `INITIALIZING`, `RUNNING`, `STOPPING`, `CLEANING_UP`, `STOPPED`). `sulfur_runtime_request_stop(rt)` is atomic and cross-thread safe.

## 2. Shared Monotonic & Stream Clocks

Sulfur aligns timing across all subsystems on a single timebase: **unsigned nanoseconds of `CLOCK_MONOTONIC`** (Linux):
- **Event Loop & Runtime Clock**: `sulfur_event_loop_now_nanoseconds(loop)` reads the active clock. Supply `sulfur_event_loop_configuration.clock` / `sulfur_runtime_configuration.clock` (`uint64_t (*)(void *)`) for deterministic unit tests without sleeping.
- **Input & UI Timestamps**: `sulfur_input_event.monotonic_ns`, `sulfur_input_clipboard_event.monotonic_ns`, and `sulfur_ui_*_event.monotonic_ns` use this same monotonic clock.
- **Audio & Video Stream Clocks**: Audio streams expose `sulfur_audio_clock` (`sulfur_audio_stream_get_clock`, `sulfur_audio_clock_frame_at`, `sulfur_audio_clock_time_at`), pairing device audio frames with `CLOCK_MONOTONIC` nanoseconds. Video playback (`sulfur_video_playback_update`) and `sulfur_audio_video_sync` correlate presentation timestamps against the same monotonic clock (see [audio.md](audio.md) and [video.md](video.md)).

## 3. Low-Level API: Event Bus & Linux Event Loop (`<sulfur/event.h>`)

### Typed Pub/Sub (`sulfur_event_context`)
```c
static const sulfur_event_type my_event_type = {
    .size = sizeof(my_payload),
    .copy = NULL,          /* Optional deep-copy callback */
    .destroy = NULL,       /* Optional payload destructor */
    .retained_size = NULL, /* Optional extra heap-byte accounting for endpoint graphs */
};
```
- **Type Identity**: Matched strictly by the **pointer address** of `const sulfur_event_type` (e.g., `&sulfur_window_event_type`, `&sulfur_input_event_type`, `&sulfur_ui_event_type`). Keep descriptors alive until all pending payloads are destroyed.
- **Subscriptions**: `sulfur_event_on`, `sulfur_event_once`, `sulfur_event_off`. Higher `int priority` runs first (ties preserve registration order). Returning `SULFUR_EVENT_STOP` halts propagation to lower-priority handlers; `SULFUR_EVENT_CONTINUE` continues. Safe to mutate subscriptions or enqueue inside handlers.
- **Immediate vs Queued Delivery**:
  - `sulfur_event_emit(events, &type, &payload)` — Synchronous delivery on the calling thread, bypassing the queue.
  - `sulfur_event_enqueue(events, &type, &payload)` — Thread-safe FIFO enqueue into bounded capacity (`queue_capacity`; returns `SULFUR_STATUS_RESOURCE_BUSY` when full).
  - `sulfur_event_dispatch(events, limit, &dispatched)` — Drains up to `limit` queued events (`0` drains `dispatch_limit` or current snapshot so re-enqueued events cannot loop forever). Check occupancy with `sulfur_event_pending(events, &pending, &capacity)`.
  - `sulfur_event_drain(events, entries, capacity, payload_buf, payload_cap, &drained, &bytes)` — Single-call contiguous batch drain into caller-owned storage without invoking per-event callbacks (stops before connected endpoint events or when buffer space runs out; release drained managed payloads with `sulfur_event_drain_release(entries, drained)`).
  - *UI Dispatch Note*: Because UI handlers enqueue semantic `sulfur_ui_*_event`s while processing `sulfur_input_event`s, run a second `sulfur_event_dispatch` (or next loop tick) to deliver semantic UI events immediately.

### Typed Endpoint Connections (Dataflow / Route Graphs)
- Register addressable endpoints (`SULFUR_EVENT_INPUT`, `SULFUR_EVENT_OUTPUT`) with `sulfur_event_endpoint_{add,remove}` and wire them with `sulfur_event_connect` / `connect_new` / `disconnect` / `get_connection`.
- Deliver timestamped payloads via `sulfur_event_publish` (fan-out from source) or `sulfur_event_send` (direct to destination). Follow-up publishes inside receivers inherit the originating `double timestamp`.
- Configure limits (`endpoint_limit`, `connection_limit`, `connected_payload_bytes`, `cascade_limit`), `ordered_connected`, and `once_per_timestamp` (for cyclic graphs) in `sulfur_event_configuration`. Capture/replay cascades across async hops with `sulfur_event_capture[_pending]_cascade`, `sulfur_event_in_cascade`, and `sulfur_event_release_cascade`.

### Linux `epoll` / `timerfd` Event Loop (`sulfur_event_loop`)
- **Lifecycle**: `sulfur_event_loop_create(borrowed_events, &cfg, &loop)` / `sulfur_event_loop_destroy(loop)`. Borrow its event bus with `sulfur_event_loop_get_events`.
- **FD Sources**: `sulfur_event_loop_add_source(loop, fd, SULFUR_EVENT_{READABLE|WRITABLE|ERROR}, prepare_fn, ready_fn, cancel_fn, user, &source)`, `update_source`, `remove_source`.
- **Timers (nanoseconds)**: `sulfur_event_loop_after(loop, delay_nanoseconds, cb, user, &timer)` (one-shot), `sulfur_event_loop_every(loop, interval_nanoseconds, cb, user, &timer)` (repeating), `reschedule_timer`, `cancel_timer`.
- **Polling & Dispatch**: `sulfur_event_loop_poll` (non-blocking), `sulfur_event_loop_wait` (blocks until FD/timer/wake/stop), `sulfur_event_loop_wait_timeout(loop, timeout_nanoseconds)`, `sulfur_event_loop_dispatch(loop, limit, &dispatched)`.
- **Cross-Thread Control**: `sulfur_event_loop_wake(loop)` (writes `eventfd`) and `sulfur_event_loop_stop(loop)` (`sulfur_event_loop_stopped`).

## 4. Resource Lifetime & Thread-Safety Rules

- **Thread Affinity**:
  - `sulfur_event_context`: `sulfur_event_enqueue` is **thread-safe** from any thread; `emit`/`dispatch`/`on`/`off` serialize internally; endpoint connection receivers run on the creating thread.
  - `sulfur_event_loop`: Bound to its creating **owner thread** (`sulfur_event_loop_is_owner_thread`). **Only** `sulfur_event_loop_wake` and `sulfur_event_loop_stop` may be called from other threads.
  - `sulfur_runtime`: Run and mutate on the owner thread; **only** `sulfur_runtime_request_stop` (and waking its loop) is cross-thread safe.
- **Strict Destruction Order**:
  1. Remove all endpoint registrations (`sulfur_event_endpoint_remove`) and detach attached subsystems (`sulfur_window_detach_event_loop`, `sulfur_input_detach_event_loop`, UI contexts) before destroying the loop or runtime.
  2. If created standalone: `sulfur_event_loop_destroy(loop)` **before** `sulfur_event_context_destroy(events)` (the loop borrows `events`).
  3. If owned by Runtime: `sulfur_runtime_destroy(rt)` destroys both its loop and event context; never destroy borrowed pointers returned by `sulfur_runtime_get_{events,event_loop}`.

## SXI

Use the Sulfur Extensible Interface (SXI) when a script needs the latest field value each tick or needs to await host work. Link `//:sulfur_embed_runtime` and the chosen language adapter. SDK consumers use `sulfur-embed`, `sulfur-core` and the adapter companion. Include `<sulfur/embed/runtime.h>`. A manual Runtime is enough for headless tests.

### Connect the host

Open and initialize the Embed context **before** evaluating the script. On its Runtime owner thread, create one scope per origin and context. The host chooses the origin and resolves each DEF, UI control or other source once. Keep the immutable endpoint table, names, user data and Runtime alive through scope destruction.

This helper accepts a host async provider named `load` with both `start` and `cancel` set. Keep the two-entry array in host-owned storage. For signals alone omit the second endpoint and use a count of one.

```c
#include <string.h>
#include <sulfur/embed/runtime.h>

static bool allow_scene(const char *origin, const char *name, void *user)
{
    (void)user;
    return strcmp(origin, "local-scene") == 0 &&
        (strcmp(name, "slider") == 0 || strcmp(name, "load") == 0);
}

static sulfur_status connect_scene(sulfur_runtime *runtime, sulfur_embed_context *context,
    sulfur_sxi_endpoint endpoints[2], sulfur_sxi_endpoint load, size_t capacity,
    uint64_t timeout_nanoseconds, sulfur_sxi_scope **scope)
{
    endpoints[0] = (sulfur_sxi_endpoint){.name = "slider"};
    endpoints[1] = load;
    const sulfur_sxi_configuration config = {
        .context = context, .origin = "local-scene", .authorize = allow_scene,
        .endpoints = endpoints, .endpoint_count = 2, .capacity = capacity,
        .timeout_nanoseconds = timeout_nanoseconds,
    };
    return sulfur_sxi_scope_create(runtime, &config, scope);
}

static sulfur_status slider_changed(sulfur_sxi_scope *scope, double position)
{
    const sulfur_embed_value value = {.kind = SULFUR_EMBED_F64, .as.f64 = position};
    return sulfur_sxi_publish(scope, 0, &value);
}
```

- Call `slider_changed` from the existing event or field handler. The index is the host table position. The subscription token belongs to the observer. Successful publishes snapshot portable data and advance the generation. Each observer receives the last write after subscribing, at most once per tick.
- For QuickJS, register `sulfur_embed_jobs_add(context, runtime, SULFUR_RUNTIME_END_TICK, -1, job_budget, &jobs)` with a positive job budget and check the returned status. Priority −1 runs after SXI at priority 0. Keep the registration for removal. In Python, resolve an `asyncio.Future` on its owning loop and schedule the loop separately.
- A provider's `start(scope, token, argument, user)` runs at `END_TICK`. Validate resource permissions and copy any borrowed input needed later. Start nonblocking work and return success. A failing start rejects with its status. Complete exactly once with `sulfur_sxi_complete(scope, token, SULFUR_SXI_FULFILLED, &value)` or `SULFUR_SXI_REJECTED`. Marshal background results through `sulfur_event_enqueue` to an owner-thread handler. The provider's `cancel(token, user)` must prevent later callbacks before returning.
- The C operations are `sulfur_sxi_subscribe`, `sulfur_sxi_request`, `sulfur_sxi_cancel`, `sulfur_sxi_poll` and `sulfur_sxi_release`. Start poll output with a zeroed value and call `sulfur_embed_value_release` on the owned result. A zero timeout disables deadlines.

### Map commands to a Promise

Evaluate the following in QuickJS after creating the scope. Each accepted command returns a positive token. A negative result identifies a failed command. Check each result because earlier commands in the same batch can succeed.

```js
let position, resolveLoad, rejectLoad
const [watch, task] = sxi([["subscribe", "slider"], ["request", "load", 40]])
const ready = new Promise((resolve, reject) => {
    resolveLoad = resolve
    rejectLoad = reject
})
if (task < 0) rejectLoad(Error("load request failed " + task))

function release(token) {
    const [result] = sxi([["release", token]])
    if (result < 0) throw Error("release failed " + result)
}

function sxi_receive(batch) {
    for (const {token, state, value} of batch) {
        if (token === watch && state === 5) position = value
        if (token === task) {
            if (state === 1) resolveLoad(value)
            else rejectLoad(Error("load state " + state + " " + (value ?? "")))
            release(token)
        }
    }
}
```

Handle a negative `watch` before using the subscription. Await `ready` inside an async function with error handling. Call `release(watch)` to unsubscribe. To cancel a pending request, submit `sxi([["cancel", task]])`, check the result and release on terminal delivery. States are pending (0), fulfilled (1), rejected (2), cancelled (3), timed out (4) and changed (5). Each record also has a `generation`. A callback can enqueue work for the next batch. Never suspend or recursively enter host, render or audio stacks to await a result.

### Size, secure and retire a scope

- Choose a positive `capacity` from peak live subscriptions plus outstanding requests and peak script commands per tick, including releases. It limits both counts independently. A full scope or over-budget batch can return `SULFUR_STATUS_RESOURCE_BUSY`. Defer work, release unused tokens or recreate the scope at a larger capacity at a safe boundary. Rebind using fresh tokens. SXI has no in-place resize. A policy memory budget also caps each payload at `memory_bytes / capacity` so check both dimensions.
- For untrusted Linux scripts, supply the worker's `sandbox_policy` and a nonblocking `submit` callback instead of a local context. Use the same policy for worker, scope and broker. Grant `sxi` and each allowed endpoint as `SULFUR_EXECUTION_BINDING`. Register the result of `sulfur_sxi_sandbox_binding` with the broker (one array in, one array out), then export it through `SULFUR_EMBED_REGISTER_BINDINGS`. Submit batches via `sulfur_embed_sandbox_submit_request` and consume replies from the attached worker's ready handler. A busy worker defers delivery.
- Configure `diagnose` for per-tick and teardown counts, including dropped and coalesced updates, denials, timeouts, unacknowledged rejections and leaked listeners. On unload stop producers, remove host event handlers and the worker broker binding, then destroy the scope before its Runtime. A local context also detaches its scope on destruction. Recreate the scope to change grants and use a fresh context for a new origin.
- Verify with `bazel test //tests/integration/embed:runtime_test //tests/integration/embed:adapters_test` and the Linux `//tests/integration/embed:sandbox_test`. Check that burst writes coalesce, callback writes arrive next tick, stale tokens fail and teardown prevents late callbacks.

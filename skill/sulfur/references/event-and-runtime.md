# Event and Runtime Subsystems

**Headers**: `<sulfur/event.h>` (`//:sulfur_event`), `<sulfur/runtime.h>` (`//:sulfur_runtime`)

Event and Runtime are **separate, optional** subsystems with **zero** dependencies on Vulkan, Graphics, Math, Windowing, or UI:
- Use **`sulfur_event_context`** alone for in-memory typed pub/sub and thread-safe event queues.
- Add **`sulfur_event_loop`** when multiplexing Linux file descriptors (`epoll`), Wayland sockets, cross-thread wakeups (`eventfd`), or monotonic timers (`timerfd`).
- Add **`sulfur_runtime`** only when you want structured lifecycle phases, fixed/variable timestep accumulation, frame pacing, or on-demand rendering coordination—never treat `sulfur_runtime` as a mandatory central application object!

## 1. Typed Event Bus (`sulfur_event_context`, `<sulfur/event.h>`)

```c
static const sulfur_event_type my_event_type = {
    .size = sizeof(my_payload),
    .copy = NULL,    /* Optional deep-copy hook for heap fields */
    .destroy = NULL, /* Optional cleanup hook for copied payloads */
};

sulfur_event_context *events = NULL;
sulfur_event_context_create(NULL, &events); /* Optional queue_capacity & dispatch_limit */
```
- **Type Identity**: Event types are identified by the **address** of their `const sulfur_event_type` descriptor (`&my_event_type`, `&sulfur_window_event_type`, `&sulfur_input_event_type`, `&sulfur_ui_event_type`, `&sulfur_ui_checkbox_event_type`, `&sulfur_ui_slider_event_type`).
- **Subscriptions & Priorities**:
  - `sulfur_event_on(events, &type, priority, handler_fn, user, &sub_id)`
  - `sulfur_event_once(events, &type, priority, handler_fn, user, &sub_id)` (auto-unsubscribes on first delivery)
  - `sulfur_event_off(events, sub_id)`
  - **Higher `int priority` values run first** (ties preserve registration order). Safe to subscribe, unsubscribe, emit, or enqueue inside a running handler!
- **Event Consumption**: Returning `SULFUR_EVENT_STOP` from `sulfur_event_handler_fn` halts delivery to remaining lower-priority subscribers; `SULFUR_EVENT_CONTINUE` continues propagation.
- **Immediate vs Queued Delivery**:
  - `sulfur_event_emit(events, &type, &payload)` — Synchronous immediate dispatch on the calling thread without touching the queue.
  - `sulfur_event_enqueue(events, &type, &payload)` — **Thread-safe** FIFO copy into the bounded queue (returns `SULFUR_STATUS_RESOURCE_BUSY` if at `queue_capacity`).
  - `sulfur_event_dispatch(events, limit, &dispatched_count)` — Drains up to `limit` queued events (`0` uses configured `dispatch_limit` or current pending snapshot so handlers that re-enqueue events cannot cause unbounded infinite loops!). Query queue occupancy with `sulfur_event_pending(events, &pending, &capacity)`.
  - Note: When UI (`sulfur_ui_context`) handles queued `sulfur_input_event`s during a dispatch pass, UI enqueues semantic `sulfur_ui_*_event`s—call `sulfur_event_dispatch` a second time (or let the next loop cycle drain) to deliver those semantic UI events immediately.

### Typed endpoint connections

Use `sulfur_event_endpoint_add`, `sulfur_event_connect`, and
`sulfur_event_publish` for individually addressable, typed connections. The
same Event queue dispatches connected receivers, on the context's creating
thread. Payload types match by descriptor identity. Variable-length payloads
use copy/destroy hooks and report additional bytes with `retained_size`.
Delivery inherits its originating double-precision timestamp when a receiver
publishes a follow-up. Enable `once_per_timestamp` for cyclic graphs whose
root timestamps arrive in increasing order. Remove endpoints before releasing
owners, and keep type descriptors alive until pending payloads are released.
The context bounds endpoints, connections, memory, and deliveries per cascade.

## 2. Linux Event Loop and Timers (`sulfur_event_loop`, `<sulfur/event.h>`)

`sulfur_event_loop` wraps Linux `epoll`, `eventfd`, and `timerfd` without busy-polling:

- **Creation & Owner Thread**: `sulfur_event_loop_create(borrowed_events, &loop_cfg, &loop)` (optional custom `clock` callback for deterministic unit tests; defaults to `CLOCK_MONOTONIC`). Bound to the creating thread (`sulfur_event_loop_is_owner_thread(loop)`). Retrieve its borrowed event bus via `sulfur_event_loop_get_events(loop, &events)`.
- **Native FD Sources**: `sulfur_event_loop_add_source(loop, fd, SULFUR_EVENT_{READABLE|WRITABLE|ERROR}, prepare_fn, ready_fn, cancel_fn, user, &src_id)`, `update_source`, `remove_source`.
- **Timers (nanoseconds)**:
  - One-shot: `sulfur_event_loop_after(loop, delay_ns, timer_cb, user, &timer_id)`
  - Repeating: `sulfur_event_loop_every(loop, interval_ns, timer_cb, user, &timer_id)`
  - Manage: `sulfur_event_loop_reschedule_timer`, `sulfur_event_loop_cancel_timer`
- **Waiting, Dispatching, and Cross-Thread Wakeup**:
  - Wait/collect sources & timers: `sulfur_event_loop_poll(loop)` (0 timeout), `sulfur_event_loop_wait(loop)` (blocks until activity/wakeup), or `sulfur_event_loop_wait_timeout(loop, timeout_ns)`.
  - Deliver queued events: `sulfur_event_loop_dispatch(loop, limit, &dispatched)`.
  - **Thread-safe** cross-thread control: `sulfur_event_loop_wake(loop)` and `sulfur_event_loop_stop(loop)` may be called from any thread!

## 3. Optional Application Runtime (`sulfur_runtime`, `<sulfur/runtime.h>`)

`sulfur_runtime` owns an internal `sulfur_event_context` and `sulfur_event_loop` (borrow them via `sulfur_runtime_get_events` and `sulfur_runtime_get_event_loop`) and coordinates prioritized phase hooks (`sulfur_runtime_hook_add`, `hook_enable`, `hook_remove`).

### The 13 Standard Phases (in execution order)
1. Startup sequence (`sulfur_runtime_initialize`, or automatic at start of `sulfur_runtime_run`):
   - `SULFUR_RUNTIME_INITIALIZE` -> `SULFUR_RUNTIME_STARTUP` *(if `INITIALIZE` or `STARTUP` fails, Runtime automatically runs `CLEANUP`!)*
2. Per-tick sequence (`sulfur_runtime_tick` or each iteration of `sulfur_runtime_run`):
   - `SULFUR_RUNTIME_BEGIN_TICK`
   - `SULFUR_RUNTIME_POLL` *(collects `sulfur_event_loop` sources & timers)*
   - `SULFUR_RUNTIME_DISPATCH` *(dispatches queued events)*
   - `SULFUR_RUNTIME_FIXED_UPDATE` *(runs `0..max_fixed_updates` times when `fixed_delta_ns > 0`, advancing `simulation_time_ns` and computing `interpolation ∈ [0, 1)`)*
   - `SULFUR_RUNTIME_UPDATE` *(variable `delta_ns`, `elapsed_ns`)*
   - `SULFUR_RUNTIME_PREPARE` -> `SULFUR_RUNTIME_RENDER` -> `SULFUR_RUNTIME_PRESENT` *(executed when rendering is eligible this tick)*
   - `SULFUR_RUNTIME_END_TICK`
3. Shutdown sequence (`sulfur_runtime_shutdown`, or automatic at exit of `sulfur_runtime_run`):
   - `SULFUR_RUNTIME_SHUTDOWN` -> `SULFUR_RUNTIME_CLEANUP`

Custom phases can be inserted into the DAG with cycle rejection via `sulfur_runtime_add_phase(rt, after_phase, before_phase, &custom_phase)`.

### Execution Modes, Pacing, and On-Demand Rendering (`sulfur_runtime_config`)
- **Modes (`sulfur_runtime_mode`)**:
  - `SULFUR_RUNTIME_CONTINUOUS` — ticks continuously (optionally paced by `tick_interval_ns`, `frame_interval_ns`, or custom `external_pace` callback).
  - `SULFUR_RUNTIME_FIXED_RATE` — paces ticks to `tick_interval_ns` (or `fixed_delta_ns`).
  - `SULFUR_RUNTIME_EVENT_DRIVEN` — sleeps in `sulfur_event_loop_wait` with **zero idle CPU burn** until an input/window/FD event, timer, `sulfur_runtime_request_render`, or `sulfur_runtime_request_stop` wakes it!
  - `SULFUR_RUNTIME_MANUAL` — caller drives individual ticks explicitly via `sulfur_runtime_tick(rt)`.
- **On-Demand Rendering (`render_on_demand = true`)**:
  - Skips `PREPARE`, `RENDER`, and `PRESENT` unless `sulfur_runtime_request_render(rt)` was called!
  - Calling `sulfur_runtime_request_render` during `POLL`, `DISPATCH`, `FIXED_UPDATE`, or `UPDATE` triggers `PREPARE`/`RENDER`/`PRESENT` **in that same tick**; calling it during `RENDER` schedules the next tick.
- **Stopping**: `sulfur_runtime_request_stop(rt)` is atomic/thread-safe and cleanly exits `sulfur_runtime_run` into `SHUTDOWN` -> `CLEANUP`.

See `examples/event/dispatcher.c`, `examples/event/timers.c`, `examples/runtime/headless.c`, and `examples/ui/runtime.c`.

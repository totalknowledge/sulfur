# Input Subsystem

**Header**: `<sulfur/input.h>`
**Bazel Target**: `//:sulfur_input` (depends **only** on `//:sulfur_event`—runs headlessly with zero Vulkan, Windowing, or Runtime linkage).

## 1. Backends: Implemented vs Declared

Always check `sulfur_input_backend_available(backend, &available)` or note the actual implementation in `src/input/input.c`:

| `sulfur_input_backend` | Available? | Purpose & How to Initialize |
| --- | --- | --- |
| `SULFUR_INPUT_BACKEND_APPLICATION` | **Yes** | Synthetic, headless, replay, or custom remote/gamepad input sources registered by the application (`sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION)`) |
| `SULFUR_INPUT_BACKEND_WAYLAND` | **Yes** | Native Wayland seat keyboard (`libxkbcommon`), pointer, and touch input; initialized automatically when calling `sulfur_window_attach_input(win_ctx, input)` (or explicitly via `sulfur_input_backend_initialize`) |
| `SULFUR_INPUT_BACKEND_EVDEV` | **No** (`*available = false`, `initialize` returns `SULFUR_STATUS_UNSUPPORTED`) | Declared in `enum sulfur_input_backend` only—do **not** initialize `EVDEV` in application code |

## 2. Device Discovery, Registration, and Controls

- **Monotonic Device IDs**: `sulfur_input_device_id` (`uint64_t`) starts at `1` and strictly increments for the lifetime of the `sulfur_input_context`—removed IDs are never reused for new devices.
- **Enumeration & Inspection**:
  - `sulfur_input_device_count(input, &count)`
  - `sulfur_input_device_at(input, idx, &info)` / `sulfur_input_device_get(input, device_id, &info)`
  - `sulfur_input_control_get(input, device_id, control_idx, &ctrl)`
  - Borrowed strings (`info.name`, `info.manufacturer`, `info.persistent_id`) remain valid until `sulfur_input_device_remove(input, device_id)` or `sulfur_input_context_destroy(input)`.
- **Device Classifications (`sulfur_input_classification`)**: `KEYBOARD`, `POINTER`, `TOUCH`, `TABLET`, `CONTROLLER`, `ACCESSIBILITY`, `OTHER`, `UNKNOWN`.
  - **Native Wayland coverage**: `src/window/wayland.c` registers `KEYBOARD` (Linux `KEY_*` codes `0..KEY_MAX` + `libxkbcommon` modifiers & key repeat), `POINTER` (`BTN_MOUSE..BTN_JOYSTICK-1` + 2 relative scroll/motion axes, logical window coordinates), and `TOUCH` (multi-touch `CONTACT` slots in logical window coordinates).
  - **Application-provided devices**: `sulfur_input_device_register(input, &info, controls, control_count, &device_id)` supports **all** classifications (including `CONTROLLER` gamepads and `TABLET` styluses) and all `sulfur_input_control_kind`s (`KEY`, `BUTTON`, `ABSOLUTE_AXIS`, `RELATIVE_AXIS`, `TRIGGER`, `SWITCH`, `HAT`, `CONTACT`, `PRESSURE`, `TILT`, `ROTATION`, `DISTANCE`, `PROXIMITY`, `NATIVE`), publishing events via `sulfur_input_publish(input, &ev)`. (`info.physical_device` and `info.virtual_device` cannot both be `true`.)

## 3. Input State vs Input Events and Consumption

### Polling Current State
State updates **immediately** upon event publication (before queued `sulfur_event_context` subscribers run!):
- `sulfur_input_state_get(input, device_id, control_index, &value)`:
  - Keys and buttons report `0.0` or `1.0` after their first observed event.
  - Controls with **no observed state yet** return `SULFUR_STATUS_RESOURCE_BUSY`.
  - `SULFUR_INPUT_CONTROL_RELATIVE_AXIS` is transient delta data only and returns `SULFUR_STATUS_UNSUPPORTED` from `sulfur_input_state_get`.
- `sulfur_input_focus_get(input, device_id, &focused)`: returns `SULFUR_STATUS_RESOURCE_BUSY` before initial focus observation.
- Active touch contacts: `sulfur_input_contact_count(input, device_id, &count)` and `sulfur_input_contact_at(input, device_id, idx, &contact)`.

### Subscribing to Queued Events (`sulfur_input_event_type`)
Subscribe on the shared `sulfur_event_context` (or `sulfur_runtime_on`) using `&sulfur_input_event_type`:
- Payload is `const sulfur_input_event *`: contains value-copied IDs (`device_id`, `window_id`, `contact_id`, `control_index`), `sequence`, `monotonic_ns` (`CLOCK_MONOTONIC`), `native_timestamp`, `value`, logical `(x, y)`, `focused`, `modifiers` (`SULFUR_INPUT_MOD_{SHIFT,CONTROL,ALT,SUPER,CAPS_LOCK,NUM_LOCK}`), `lost_count`, and deep-copied `text` / `native_data` freed automatically after dispatch.
- **Event Consumption**: Returning `SULFUR_EVENT_STOP` from a higher-priority subscriber (such as a `sulfur_ui_context`) stops lower-priority subscribers from receiving that event, **without** rolling back `sulfur_input_state_get`.
- **Pointer / Touch Capture**: `input.h` does not expose a global OS pointer-grab function; interactive press/drag capture is managed per window/UI context (e.g., `sulfur_ui_context` captures a pressed button or slider by pointer/contact ID until release or cancellation, and Windowing cancels capture on window close or focus loss).

### Text sessions and clipboard

Use `sulfur_input_text_session_start`, `sulfur_input_text_session_update` and
`sulfur_input_text_session_stop` or `sulfur_input_text_session_cancel` to manage
per-window text sessions. Handle `SULFUR_INPUT_TEXT_PREEDIT` and
`SULFUR_INPUT_TEXT_COMMITTED` as text events alongside keyboard controls.
Surrounding text is opt-in and caret and selection offsets are UTF-8 byte
boundaries. Password and PIN sessions reject surrounding text. Use
`sulfur_input_text_inject` for application-provided transactions. The Wayland
keyboard path currently emits committed UTF-8 from xkb keysyms.

`<sulfur/clipboard.h>` provides an Input-context clipboard. Publish copied
MIME data with `sulfur_input_clipboard_offer`, query available formats with
`sulfur_input_clipboard_query`, and request a format with
`sulfur_input_clipboard_request`. Match completion to the returned request ID
in `sulfur_input_clipboard_event_type`. Copy event payloads you need to keep.
The implementation stores offers in Input and serves them through the Event
Loop. Desktop clipboard exchange and compositor IME integration remain
outside the current Wayland implementation.

## 4. Queue Saturation, Lost Events, and Synchronization

When the attached `sulfur_event_context` queue fills up (`SULFUR_STATUS_RESOURCE_BUSY`):
1. `sulfur_input_context` **still updates internal device/control/focus/contact state**, increments `dropped_events`, marks affected devices `unsynchronized`, and schedules an exponential-backoff retry timer (`1 ms` up to `128 ms`) on its attached `sulfur_event_loop`.
2. Once queue space frees up, Input enqueues `SULFUR_INPUT_EVENTS_LOST` (with `lost_count`), any pending `DEVICE_CONNECTED`/`DISCONNECTED`, and finally `SULFUR_INPUT_STATE_SYNCHRONIZED`.
3. Subscribers seeing `SULFUR_INPUT_STATE_SYNCHRONIZED` should re-query current held keys/buttons/contacts/focus via `sulfur_input_state_get` / `sulfur_input_focus_get` / `sulfur_input_contact_*` (transient relative motion, gestures, and committed text lost during saturation cannot be reconstructed).
4. Inspect loss/retry health anytime with `sulfur_input_get_diagnostics(input, &diag)`.

## 5. Thread Affinity and Attachment Lifetimes

- **Strict Thread Affinity**: Every `sulfur_input_context` belongs to the thread that called `sulfur_input_context_create`. All calls—including `attach_event_loop`, `detach_event_loop`, `device_register`, `publish`, `state_get`, and `sulfur_input_context_destroy`—**must** execute on that same owner thread (and the attached `sulfur_event_loop` must share the same owner thread!).
- **Borrowed Relationships & Teardown Order**:
  1. If attached to Windowing: call `sulfur_window_detach_input(win_ctx)` (or destroy `win_ctx`) **first**.
  2. Call `sulfur_input_detach_event_loop(input)` (or `sulfur_input_context_destroy(input)`, which detaches automatically if on the owner thread).
  3. Destroy the borrowed `sulfur_event_loop` and `sulfur_event_context` (or `sulfur_runtime`) **last**.

See `examples/input/discovery.c`, `examples/graphics/fbx.c`, and `examples/ui/runtime.c`.

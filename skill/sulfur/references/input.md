# Input, Text Sessions, and Clipboard

Sulfur Input is a headless, platform-neutral subsystem depending **only** on `//:sulfur_event` (zero Vulkan, Graphics, Windowing, or Runtime dependency). Applications either attach Input to Wayland Windowing for native seat devices or register synthetic/custom devices through the application backend.

## Targets, Packages, and Headers

| Capability | Bazel Target | SDK Package | Public Headers |
| --- | --- | --- | --- |
| Device Discovery, Events, State, Text Sessions & Clipboard | `//:sulfur_input` | `sulfur-core` | `<sulfur/input.h>`, `<sulfur/clipboard.h>` |
| Native Wayland Seat Integration (optional) | `//:sulfur_window` | `sulfur-window` | `<sulfur/window.h>` |

## 1. High-Level API: Context Setup, Backends & Event Subscription

### Context & Backend Availability
```c
sulfur_input_context *input = NULL;
sulfur_input_context_create(&input);
sulfur_input_attach_event_loop(input, loop); /* Uses loop's event bus and retry timers */

/* For native Wayland desktop apps (from <sulfur/window.h>): */
sulfur_window_attach_input(win_ctx, input);  /* Auto-initializes SULFUR_INPUT_BACKEND_WAYLAND */

/* For headless/testing/custom controllers: */
sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION);
```

| `sulfur_input_backend` | Implemented? | Usage |
| --- | --- | --- |
| `SULFUR_INPUT_BACKEND_APPLICATION` | **Yes** | Headless tests, replay, synthetic/virtual keyboards, pointers, tablets, and controllers |
| `SULFUR_INPUT_BACKEND_WAYLAND` | **Yes** | Wayland seat keyboard (`libxkbcommon`), pointer, and touch via `sulfur_window_attach_input` |
| `SULFUR_INPUT_BACKEND_EVDEV` | **No** (`available = false`, returns `UNSUPPORTED`) | Enum declared only; check `sulfur_input_backend_available` before initializing |

### Subscribing to Queued Events (`sulfur_input_event_type`)
Subscribe on the shared `sulfur_event_context` (or `sulfur_runtime_on`) using `&sulfur_input_event_type` (see [events-loop-time.md](events-loop-time.md)):
- **Event Kinds (`sulfur_input_event_kind`)**:
  - Lifecycle: `DEVICE_CONNECTED`, `DEVICE_DISCONNECTED`, `CAPABILITIES_CHANGED`, `FOCUS_CHANGED`, `STATE_SYNCHRONIZED`, `EVENTS_LOST`.
  - Keyboard & Modifiers: `KEY_PRESSED`, `KEY_RELEASED`, `KEY_REPEATED`, `MODIFIERS_CHANGED` (`SULFUR_INPUT_MOD_{SHIFT,CONTROL,ALT,SUPER,CAPS_LOCK,NUM_LOCK}`).
  - Pointer & Touch: `POINTER_ENTERED`, `POINTER_LEFT`, `POINTER_MOVED`, `BUTTON_PRESSED`, `BUTTON_RELEASED`, `SCROLLED`, `CONTACT_{BEGAN,MOVED,ENDED,CANCELLED}`, `GESTURE_{BEGAN,UPDATED,ENDED}`.
  - Axes / Switches / Feedback / Native: `ABSOLUTE_CHANGED`, `RELATIVE_CHANGED`, `SWITCH_CHANGED`, `FEEDBACK_STATUS`, `NATIVE`.
  - Text: `TEXT_PREEDIT`, `TEXT_COMMITTED`.
- **Payload Fields (`sulfur_input_event`)**: `device_id`, `sequence`, `monotonic_ns` (`CLOCK_MONOTONIC`), `native_timestamp`, `window_id` (logical window ID from `sulfur_window_information.id`), `contact_id`, `control_index`, `value`, logical `(x, y)`, `focused`, `modifiers`, `lost_count`, text session fields (`text_session_id`, `text`, `preedit_caret`, `preedit_selection_{start,end}`, `delete_{before,after}`, `text_transaction`), and `native_data`/`native_size`.
- **Consumption**: Returning `SULFUR_EVENT_STOP` from a higher-priority subscriber (e.g., `sulfur_ui_context`) stops lower-priority handlers without rolling back polled state.

### Polling Immediate State & Device Discovery
State updates **immediately** on event publication (before queued subscribers run):
- **Device Enumeration**: `sulfur_input_device_count`, `sulfur_input_device_at`, `sulfur_input_device_get`, `sulfur_input_control_get`. Device IDs (`uint64_t`) start at `1` and are never reused. Classifications (`sulfur_input_classification`): `KEYBOARD`, `POINTER`, `TOUCH`, `TABLET`, `CONTROLLER`, `ACCESSIBILITY`, `OTHER`, `UNKNOWN`.
- **State Queries**:
  - `sulfur_input_state_get(input, device_id, control_index, &value)` — keys/buttons report `0.0`/`1.0`. Returns `SULFUR_STATUS_RESOURCE_BUSY` if no event has been observed yet, and `SULFUR_STATUS_UNSUPPORTED` for transient `SULFUR_INPUT_CONTROL_RELATIVE_AXIS`.
  - `sulfur_input_focus_get(input, device_id, &focused)` — returns `RESOURCE_BUSY` before initial focus.
  - Active touch contacts: `sulfur_input_contact_count`, `sulfur_input_contact_at` (`sulfur_input_contact { id, x, y }`).
- **Key-to-Text Helpers**: `sulfur_input_key_text_event` and `sulfur_input_edit_text` help map held keys and edit UTF-8 buffers.

## 2. Text Sessions & Clipboard

### Per-Window Text Sessions (`<sulfur/input.h>`)
- Manage IME / text editing sessions per `window_id` with `sulfur_input_text_session_{start,update,stop,cancel,get_active,get_configuration,available}`.
- `sulfur_input_text_configuration` specifies `purpose` (`GENERAL`, `MULTILINE`, `NUMBER`, `DECIMAL`, `TELEPHONE`, `EMAIL`, `URL`, `PASSWORD`, `PIN`, `SEARCH`), `hints` (`AUTOCORRECT`, `SPELLCHECK`, `CAPITALIZATION`, `COMPLETION`, `SENSITIVE`, `HIDDEN_TEXT`), opt-in `surrounding_text` (rejected for `PASSWORD`/`PIN`), UTF-8 byte offsets (`caret_offset`, `selection_anchor_offset`), and `caret_rect`.
- Handle `SULFUR_INPUT_TEXT_PREEDIT` and `SULFUR_INPUT_TEXT_COMMITTED` on `sulfur_input_event_type`. Wayland keyboard input currently emits committed UTF-8 from `libxkbcommon` keysyms; full compositor IME protocol integration is not yet implemented.

### Clipboard (`<sulfur/clipboard.h>`)
- `sulfur_input_clipboard_set_limits(input, payload_limit, simultaneous_limit, retained_memory_limit, timeout_nanoseconds)`
- `sulfur_input_clipboard_offer(input, window_id, formats, count, mime_type, data, size)` / `clear`
- `sulfur_input_clipboard_query(input, window_id, &available, mime_types, cap, &count)`
- `sulfur_input_clipboard_request(input, window_id, mime_type, &request_id)` / `cancel` / `get_status`
- Subscribe to `&sulfur_input_clipboard_event_type` (`AVAILABILITY_CHANGED`, `SELECTION_CHANGED`, `OWNERSHIP_LOST`, `DATA_COMPLETE`, `TRANSFER_FAILED`, `TRANSFER_CANCELLED`) and match by `request_id`. Copy event payload bytes you need to retain.
- After `sulfur_window_attach_input`, these calls use the system clipboard on Wayland and Windows. Without a window, offers stay inside the application.
- `request` is asynchronous for other applications' data: wait for `DATA_COMPLETE` / `TRANSFER_FAILED`. The limits and timeout apply, and text must be valid UTF-8.
- `offer` returns `RESOURCE_BUSY` before the first input event on Wayland, or while another application holds the Windows clipboard. Wayland reads need keyboard focus.
- Windows exchanges only `text/plain;charset=utf-8` and `text/plain` (CRLF outside, LF inside). Wayland exchanges any MIME type.
- `clear` removes only the application's own content. System-originated events carry `window_id` 0.

## 3. Low-Level Escape Hatch: Application Virtual Devices & Diagnostics

Use `SULFUR_INPUT_BACKEND_APPLICATION` to inject custom hardware (gamepads, VR/6-DOF trackers, remote input) or deterministic test events:
- `sulfur_input_device_register(input, &info, controls, control_count, &device_id)` — supports all classifications and all `sulfur_input_control_kind`s (`KEY`, `BUTTON`, `ABSOLUTE_AXIS`, `RELATIVE_AXIS`, `TRIGGER`, `SWITCH`, `HAT`, `CONTACT`, `PRESSURE`, `TILT`, `ROTATION`, `DISTANCE`, `PROXIMITY`, `NATIVE`). `info.physical_device` and `info.virtual_device` cannot both be `true`.
- Publish events with `sulfur_input_publish(input, &event)` or text transactions with `sulfur_input_text_inject(...)`. Remove with `sulfur_input_device_remove(input, device_id)`.
- **Queue Saturation & Resynchronization**: If the attached `sulfur_event_context` queue fills (`RESOURCE_BUSY`), Input still updates internal state, tracks `dropped_events`, schedules exponential-backoff retry timers (`1 ms..128 ms`) on the Event Loop, and later emits `SULFUR_INPUT_EVENTS_LOST` followed by `SULFUR_INPUT_STATE_SYNCHRONIZED`. On `STATE_SYNCHRONIZED`, re-poll held keys/buttons/contacts/focus. Inspect health via `sulfur_input_get_diagnostics(input, &diag)`.

## 4. Resource Lifetime & Thread-Safety Rules

- **Strict Owner-Thread Affinity**: **Every** call on `sulfur_input_context` — including `attach_event_loop`, `publish`, `state_get`, clipboard calls, and `sulfur_input_context_destroy` — **must** run on the thread that created `input`, and the attached `sulfur_event_loop` must share that exact owner thread. Calling `destroy` from another thread silently no-ops and leaks!
- **Borrowed Strings**: `info.name`, `info.manufacturer`, `info.persistent_id` stay valid until `sulfur_input_device_remove` or `sulfur_input_context_destroy`; `event.text` and `event.native_data` are freed after event dispatch.
- **Strict Destruction Order**:
  1. Destroy UI contexts using `input` (see [ui.md](ui.md)).
  2. Call `sulfur_window_detach_input(win_ctx)` before destroying `input` or `win_ctx`.
  3. Call `sulfur_input_detach_event_loop(input)` -> `sulfur_input_context_destroy(input)` (on the owner thread).
  4. Destroy the borrowed `sulfur_event_loop` / `sulfur_runtime` **last**.

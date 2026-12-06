# User Interface Subsystem

**Umbrella Header**: `<sulfur/ui.h>`
**Component Headers** — `<sulfur/ui/{control,style,theme,button,checkbox,slider,modal,dropdown,pane_decorations}.h>`
**Build** — `//:sulfur_ui` or SDK `sulfur-ui`. Add Window for native presentation.

Never introduce GTK, Qt, Dear ImGui, Nuklear, or HTML/CSS webviews when Sulfur UI controls satisfy the requirement.

UI provides buttons, checkboxes, sliders, and pane-based modals. Controls share
`sulfur_ui_control` for bounds, hit testing, focus, content and accessibility.
Panes provide row and column layout and scroll viewports.

## Use generic control artwork

Load `sulfur_visual` with `sulfur_visual_load` or `sulfur_visual_load_memory` from `<sulfur/format.h>`. Use `<sulfur/ui/control.h>` and `//:sulfur_ui` or SDK `sulfur-ui`. UI can render into existing targets and virtual panes. Add native Window only when presenting a native window.

- `sulfur_ui_control_set_icon(control, visual, width, height)` accepts raster or SVG artwork. Passing zero for both dimensions requests intrinsic size, and a null visual with zero dimensions clears the icon.
- `sulfur_ui_control_set_skin(control, &artwork, visual)` selects a layer and appearance on controls supporting that layer. Use `sulfur_ui_control_set_skin_file` for an owned skin loaded directly from a location and `sulfur_ui_control_set_skin_memory` for self-contained bytes. These operations accept raster and SVG. Element IDs require SVG, which also supports vector hit testing where the control provides it.
- Keep a visual passed into the borrowed icon or skin setters alive until replacement or control destruction. For a skin the simplest owned pattern is `sulfur_ui_control_set_skin_file(control, &artwork, "theme://controls/toggle.svg")` once the `theme` provider is registered. Use the ordinary SVG-specific operations when working directly with an SVG document or its elements.

```c
#include <sulfur/ui/control.h>

sulfur_status set_control_artwork(sulfur_ui_control *control,
    const sulfur_ui_artwork *appearance, const char *location)
{
    return sulfur_ui_control_set_skin_file(control, appearance, location);
}
```

The [UI rendering test](../../../../tests/integration/ui/selection_render_test.c) exercises raster icons, raster and SVG skins, intrinsic sizing and provider-backed artwork.

## 1. UI Contexts, Input Routing, and Rendering (`<sulfur/ui.h>`)

```c
sulfur_ui_config cfg = {
    .events = events,           /* Required borrowed sulfur_event_context */
    .input = input,             /* Optional borrowed sulfur_input_context (auto-subscribes) */
    .loop = loop,               /* Optional borrowed sulfur_event_loop (needed for button repeat) */
    .graphics = gfx,            /* Optional borrowed sulfur_graphics_context (needed to render/SVG alpha hit) */
    .context_id = 1U,           /* Nonzero application-chosen ID */
    .window_id = win_info.id,   /* Filters multi-window input events (0 matches headless/zero window_id) */
    .input_priority = 100,      /* Higher priority UI contexts intercept overlapping panes first */
    .origin_x = 0.0, .origin_y = 0.0,
    .width = win_info.logical_width, .height = win_info.logical_height,
    .invalidate = on_ui_dirty,  /* Optional callback (e.g., sulfur_runtime_request_render) */
    .invalidate_user = app_state,
};
sulfur_ui_context *ui = NULL;
sulfur_ui_context_create(&cfg, &ui);
```
- **Region & Pane Integration**: One window can host multiple `sulfur_ui_context`s (e.g., one per direct, buffered, or virtual pane!). Update region/window mapping on resize via `sulfur_ui_set_region(ui, window_id, x, y, w, h)`. For virtual panes composited into a window, map coordinates or feed events explicitly with `sulfur_ui_handle_input(ui, &input_event, &handled)`.
- **Rendering**: Inside an active Graphics frame, set a logical-pixel orthographic projection (`sulfur_graphics_set_orthographic(target, 0, logical_w, 0, logical_h)`) and call `sulfur_ui_render(ui, target, info.display_scale)`. `sulfur_ui_render` preserves and restores caller Graphics mapping/clip state. Check dirty state with `sulfur_ui_is_dirty(ui)` and clear it after drawing with `sulfur_ui_clear_dirty(ui)`.
- **Semantic Event Dispatch**: UI subscribes to `sulfur_input_event_type` and **enqueues** semantic events containing numeric `{ context_id, control_id }` (never raw pointers!). Always run `sulfur_event_dispatch` (or `sulfur_event_loop_dispatch`) **after** input dispatch so semantic UI events are delivered cleanly after control state transitions finish.

## 2. Shared Control Operations, Hit Testing, Focus, Styles, and Themes

Obtain the base `sulfur_ui_control *` via `sulfur_ui_button_control(btn)`, `sulfur_ui_checkbox_control(cb)`, or `sulfur_ui_slider_control(sl)`:

- **Bounds & Sizing (`control.h`)**: `sulfur_ui_control_id`, `sulfur_ui_control_set_bounds` / `get_bounds`, `sulfur_ui_control_set_size_limits`, `set_padding`, `set_margin`, `set_stacking` (higher `int32_t` draws/hits on top), `set_visible`, `set_enabled`, `set_focusable`, `set_user_data` / `user_data`.
  - Passing `width == 0` or `height == 0` in `sulfur_ui_button_set_bounds` (or querying `sulfur_ui_{button,checkbox,slider}_measure`) uses measured preferred size!
- **Hit Shapes**: `sulfur_ui_control_set_hit_shape(ctrl, SULFUR_UI_HIT_{RECTANGLE,ROUNDED,ELLIPSE,SVG_ALPHA,CALLBACK}, radius)`, `sulfur_ui_control_set_hit_callback`, or GPU-rasterized `sulfur_ui_control_set_hit_svg(ctrl, borrowed_svg, element_id, alpha_threshold)`. Context-level query: `sulfur_ui_hit_test(ui, x, y, &ctrl)`.
- **Keyboard & Controller Focus**: `Tab` / `Shift+Tab` (or custom `sulfur_ui_input_bindings` including controller codes) traverse focusable visible enabled controls; programmatic control via `sulfur_ui_focus_next(ui, reverse)`, `sulfur_ui_focus_control(ui, ctrl, focus_visible)`, `sulfur_ui_get_focus(ui, &ctrl)`.
- **Accessibility Metadata**: `sulfur_ui_control_set_accessibility(ctrl, name, desc)` / `get_accessibility` populates `sulfur_ui_accessibility` (`role`, `name`, `bounds`, `focused`, `selected`, `mixed`, numeric slider values). *(Note: OS D-Bus/AT-SPI screen-reader integration is not implemented.)*
- **Themes & Styles (`theme.h`, `style.h`)**:
  - Switch context theme via `sulfur_ui_set_theme(ui, SULFUR_UI_THEME_{LIGHT,DARK})`.
  - Initialize per-control styles via `sulfur_ui_style_init(&style, SULFUR_UI_STYLE_{STANDARD,SUGGESTED,DESTRUCTIVE,FLAT,PILL,CIRCULAR})` and override specific `SULFUR_UI_STYLE_*` bitmask fields per `sulfur_ui_visual_state` (`NORMAL`, `SELECTED`, `HOVERED`, `PRESSED`, `DISABLED`, `SELECTED_HOVERED`, `SELECTED_PRESSED`, `FOCUS`).

### Controls in pane layouts

Insert controls with `sulfur_pane_insert_control` to share a pane's fixed, content, percentage, and weighted fill sizing. Use one UI context for a window's nested layout when controls share window coordinates. Control membership borrows the control. The UI context retains ownership, and destroying the control or its pane detaches it. Resolve pending geometry with `sulfur_pane_resolve_layout` when needed between API calls.

UI input and rendering honor ancestor visibility and clipping. Controls handle wheel and keyboard input first, and layout can scroll eligible ancestors with unhandled input. Use `sulfur_ui_modal_get_pane` for the modal-owned layout root and `sulfur_ui_modal_set_content_size` to size the modal from its contents. The modal keeps its own presentation boundary.

## 3. Control Types and SVG Skinning

### Labels (`<sulfur/ui/control.h>`)

Create a static label with `sulfur_ui_label_create`. The returned control uses shared text and image content, sizing, alignment, styles, and pane layout. Labels use `SULFUR_UI_ROLE_LABEL` and default their accessible name to their text. They skip focus and hit testing by default. Use `sulfur_ui_label_destroy` for early removal or destroy the owning UI context.

### Buttons (`<sulfur/ui/button.h>`)
- `sulfur_ui_button_create` / `destroy`, `set_text`, `set_image` (borrowed `sulfur_graphics_texture *`), `set_image_data` (borrowed `const sulfur_image *`), `set_svg_icon` (borrowed `const sulfur_svg *`), `set_content_layout` (`TEXT_ONLY`, `IMAGE_ONLY`, `IMAGE_{BEFORE,AFTER,ABOVE,BELOW}_TEXT`), `set_alignment`, `set_style`, `set_toggle`, `set_selected`, `set_default`, `set_repeat(btn, delay_ns, interval_ns)` *(requires `cfg.loop != NULL`)*, `activate`, `get_state`.
- **SVG Skins & Overlays**: `sulfur_ui_button_set_{skin,overlay}_{svg,memory,file}` with `SULFUR_UI_SKIN_{STRETCH,CONTAIN,COVER,NATURAL,NINE_SLICE}`. (`_svg` borrows `const sulfur_svg *` and auto-refreshes when `sulfur_svg_revision` changes; `_memory` and `_file` parse an internally owned document!)
- **Events**: Emits `sulfur_ui_event_type` (`POINTER_ENTER/LEAVE`, `PRESSED`, `RELEASED`, `CANCELLED`, `ACTIVATED`, `FOCUS_GAINED/LOST`, `SELECTED_CHANGED`).

### Checkboxes (`<sulfur/ui/checkbox.h>`)
- `sulfur_ui_checkbox_create` / `destroy`, `get_value` / `set_value(cb, SULFUR_UI_CHECKBOX_{UNCHECKED,CHECKED,INDETERMINATE}, notify)`, `toggle`, `set_three_state`, `set_text`, `set_image[_data]`, `set_svg_icon`, `set_content_layout`, `set_alignment`, `set_placement` (`LEADING`, `TRAILING`, `ABOVE`, `BELOW`), `set_indicator_geometry`, `set_style`, `measure`.
- **Layered SVG Skins**: `sulfur_ui_checkbox_set_skin_{svg,memory,file}` across `INDICATOR`, `MARK`, `BACKGROUND`, and `OVERLAY` layers keyed by `(value, appearance)`.
- **Events**: Emits both generic `sulfur_ui_event_type` and `sulfur_ui_checkbox_event_type` (`previous`, `value`, `source`).

### Sliders (`<sulfur/ui/slider.h>`)
- `sulfur_ui_slider_create` / `destroy`, `set_range(sl, min, max)` (default `0..100`), `set_step` (`0.0` = continuous; `> 0.0` snaps from `min` with `max` always reachable), `get_value` / `get_preview` / `set_value(sl, val, notify)`, `set_orientation` (`HORIZONTAL`, `VERTICAL`), `set_reversed`, `set_keyboard_increment`, `set_page_increment`, `set_wheel_increment` *(wheel disabled until nonzero increment set)*, `set_update_mode` (`LIVE` vs `COMMIT_ON_RELEASE`), `set_track_click` (`TRACK_JUMP` vs `TRACK_PAGE`), `set_geometry`, `set_ticks(sl, count, show_labels)`, `set_value_display`, `set_style`, `measure`.
- **Layered SVG Skins**: `sulfur_ui_slider_set_skin_{svg,memory,file}` across `BACKGROUND`, `TRACK`, `FILLED_TRACK` (cached full SVG clipped dynamically to handle position!), `HANDLE`, `TICK`, `FOREGROUND`, `FOCUS_INDICATOR`.
- **Events**: Emits `sulfur_ui_slider_event_type` (`DRAG_STARTED`, `PREVIEW_CHANGED`, `VALUE_CHANGED`, `DRAG_COMPLETED`, `DRAG_CANCELLED`, `VALUE_COMMITTED`).

### Pane-based modals (`<sulfur/ui/modal.h>`)

Create a modal with `sulfur_ui_modal_create` and populate its borrowed root
via `sulfur_ui_modal_get_pane`. Use explicit, anchored, pointer or centered
positioning with fixed or content sizing. Configure blocking or passive
behavior, initial focus and dismissal before calling `sulfur_ui_modal_open`.
Subscribe to `sulfur_ui_modal_event_type` for lifecycle and geometry changes.
See `examples/ui/modals.c` and `examples/ui/layout.c`.

### Dropdown menus, selects, and typeahead (`<sulfur/ui/dropdown.h>`)

Use `sulfur_ui_dropdown_create` with menu, select, or typeahead mode. The
trigger and each borrowed item control share pane sizing, style, and SVG
artwork. Popups use modal-owned scroll panes and restore trigger focus.
List submenu parents before children and use stable nonzero item IDs.
Menus queue action events. Selects keep a committed ID and application value,
with optional empty selection. Typeahead keeps the Input edit buffer and
highlight separate from the committed choice, supports custom filtering and
values, and uses native Input text sessions and clipboard events. For async
providers, listen for request events and return matching request IDs through
`sulfur_ui_dropdown_supply` on the owner thread. Copy event labels if needed
after dispatch and retain borrowed SVG documents for the lifetime of their
use. See `//examples/ui:dropdowns`, `//tests/unit/ui:dropdown_test`, and
`//tests/integration/ui:dropdown_render_test`.

### Pane decorations (`<sulfur/ui/pane_decorations.h>`)

Use the existing UI context for each host. Attach tabs to a pane with
`sulfur_ui_tabs_create`. The group borrows each tab's content pane, and
the active pane fills the available application region. Removing a tab or
destroying its decoration detaches the pane. The application destroys the pane.
Handle `SULFUR_UI_TAB_CLOSE_REQUESTED` with `sulfur_ui_tabs_remove` to approve
the request.

Use `sulfur_ui_splitter_create` for adjacent panes in an unwrapped row or
column. It updates existing layout sizes and keeps proportional Fill weights
by default. Scrollbars visualize and modify the host's pane scroll state.
Reserve space or overlay the content and choose automatic, always-visible,
or hidden bars. Obtain the borrowed decoration controls to configure style,
images and SVG artwork. The UI context or host pane destroys its decorations.
Observe changes through `sulfur_ui_pane_event_type`, which carries pane IDs.

See `//examples/ui:pane_decorations`, `//tests/unit/ui:pane_decorations_test`,
and `//tests/integration/ui:pane_decorations_render_test`.

### Text fields, modal variations, collections, and progress

Use `sulfur_ui_text_field_create` with `<sulfur/ui/control.h>` for single-line
or multiline editing. The typeahead uses the same native Input sessions and
editor. Content height follows the wrapped line count within configured line
limits. Pane scrollbars handle overflow. Text byte offsets are grapheme
boundaries. Existing line breaks survive mode changes and display as spaces
in single-line mode.

Use `sulfur_ui_modal_configure` and the existing modal setters for tooltips,
dialogs, floating cards, popovers, and notifications. Get borrowed layout
regions with `sulfur_ui_modal_get_regions`. Arrange ordinary card panes with
`sulfur_ui_card_configure`. An Event Loop drives delays, timeouts and animations.
Dialog actions and notification actions use `sulfur_ui_modal_result_event_type`.

Use `<sulfur/ui/collection.h>` for a virtualized list or tree. Insert parents
before children. The collection copies text and borrows artwork and any
optional detached content pane. Filter and sort the view without replacing
item IDs. Use `<sulfur/ui/progress.h>` for determinate bars, animated bars
and spinners. See `//examples/ui:showcase`, `//examples/ui:modal_variations`,
`//examples/ui:collections` and `//examples/ui:progress`.

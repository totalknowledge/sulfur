# UI Controls, Pane Layout, Decorations, and Scrolling

Prefer Sulfur's declarative pane layout (`sulfur_pane`) and built-in Vulkan UI controls (`<sulfur/ui.h>`) before drawing manual 2D quads or custom hit testing. Never introduce GTK, Qt, Dear ImGui, Nuklear, or HTML/CSS webviews when Sulfur UI meets the need.

## Targets, Packages, and Headers

| Capability | Bazel Target | SDK Package | Public Headers |
| --- | --- | --- | --- |
| UI Context, Controls, Modals, Collections, Decorations | `//:sulfur_ui` | `sulfur-ui` | `<sulfur/ui.h>`, `<sulfur/ui/{control,style,theme,button,checkbox,selection_group,radio_button,switch,slider,dropdown,modal,pane_decorations,collection,progress,animation}.h>` |
| Virtual Panes, Row/Column Layout & Scrolling (no Wayland) | `//:sulfur_pane` | `sulfur-pane` | `<sulfur/window.h>` *(pane APIs live in `<sulfur/window.h>`; there is no separate `<sulfur/pane.h>` header)* |
| Native Wayland Window Presentation (optional) | `//:sulfur_window` | `sulfur-window` | `<sulfur/window.h>` |

UI can render into any offscreen target or virtual pane without initializing Wayland windowing. Add `//:sulfur_window` only when presenting a native desktop window (see [graphics.md](graphics.md)).

## 1. High-Level API: UI Context & Pane Layout

### UI Context Setup (`<sulfur/ui.h>`)
```c
sulfur_ui_configuration cfg = {
    .events = events,           /* Required borrowed sulfur_event_context */
    .input = input,             /* Optional borrowed sulfur_input_context (auto-subscribes) */
    .loop = loop,               /* Optional borrowed sulfur_event_loop (button repeat, modal timers, animations) */
    .graphics = gfx,            /* Optional borrowed sulfur_graphics_context (rendering, SVG alpha hit test) */
    .context_id = 1U,           /* Nonzero caller-chosen ID */
    .window_id = win_info.id,   /* Filters multi-window input (0 for headless/virtual) */
    .input_priority = 100,      /* Higher priority intercepts overlapping regions first */
    .origin_x = 0.0, .origin_y = 0.0,
    .width = win_info.logical_width, .height = win_info.logical_height,
    .invalidate = on_ui_dirty,  /* e.g. sulfur_runtime_request_render */
    .invalidate_user = app,
};
sulfur_ui_context *ui = NULL;
sulfur_ui_context_create(&cfg, &ui);
```
- **Resize & Multiple Contexts**: Update bounds on window configure with `sulfur_ui_set_region(ui, window_id, x, y, w, h)`. One window can host multiple `sulfur_ui_context`s (e.g., per pane); for virtual panes composited into a window, route mapped events via `sulfur_ui_handle_input(ui, &ev, &handled)`.
- **Rendering (default)**: Call `sulfur_ui_render_pane(ui, pane, draw, user, &redrawn)` once per frame, inside the window frame for window panes. It opens and closes the pane frame, draws the interface, and reuses the pane's last frame while nothing has changed, so **do not write dirty flags or a reuse branch around it**. `draw`, `user` and `redrawn` may be `NULL`.
  ```c
  /* Set the window color once: the pane's own background is part of the frame. */
  sulfur_pane_set_appearance(pane, &(sulfur_pane_appearance){.background = backdrop, .opacity = 1});
  /* Each frame: */
  sulfur_window_frame_begin(window, &target);
  sulfur_ui_render_pane(ui, pane, NULL, NULL, NULL);
  sulfur_window_frame_end(window);
  ```
  - A redraw records, back to front: the pane's background; the backgrounds of layout panes inside it and of the detached trees holding the context's controls; `draw`; the controls; and the modals. Panes that have been given frames of their own are left out. Use one context per pane.
  - Noticed automatically: control, modal, tab, splitter, scrollbar, theme and region changes, plus `sulfur_pane_set_{visible,scroll,layout,appearance,size,bounds,stacking_order}`, `sulfur_pane_arrange`, and inserting, moving or removing children. Setting the same value again costs nothing.
  - Not noticed: application state that `draw`, or a custom modal or collection renderer, reads. Call `sulfur_pane_invalidate(pane)` when it would draw something else.
  - `draw` gets the interface's logical coordinates, and its clip and mapping changes are undone. Do not call `sulfur_graphics_clear` in it, because that covers the backgrounds.
  - Render a virtual pane before the window frame that samples it; panes showing its texture are then redrawn by themselves. Hidden panes and empty interfaces are fine.
  - To sleep between frames, wake on `cfg.invalidate` or check `sulfur_ui_is_dirty`, which cover the same changes.
- **Rendering (manual)**: Drop down when drawing to a target without a pane, sharing one pane between contexts, or replacing the reuse policy. The harness is built from public calls: reuse with `sulfur_pane_frame_reuse(pane)` when `!sulfur_ui_is_dirty(ui)`; on `SULFUR_STATUS_RESOURCE_BUSY` or a dirty interface call `sulfur_pane_frame_begin`, draw, call `sulfur_ui_render(ui, target, (float)info.display_scale)`, then `sulfur_pane_frame_end`. `sulfur_ui_render` draws only controls and modals, in the region's coordinates, so draw pane backgrounds with `sulfur_pane_draw_background`. It preserves the mapping and clip and clears the dirty state. Both styles mix freely between panes. Check `sulfur_ui_last_error` either way.
- **Resolution-Independent Scaling**: `sulfur_ui_set_scaling(ui, &(sulfur_ui_scaling){ref_w, ref_h, SULFUR_UI_SCALE_FIT})` lays out in logical units (modes FIXED, STRETCH, FIT, FILL, WIDTH, HEIGHT; NULL clears). Keep the window projection for the region; UI composes its logical mapping, converts input, raster scale and clips. Read `sulfur_ui_get_presentation`, convert with `sulfur_ui_to_logical`; `sulfur_ui_hit_test` takes logical coordinates. Clip in mapped space with `sulfur_graphics_set_clip_mapped`.
- **Multilingual Text & RTL**: Set ordered fallback fonts and paragraph direction via `sulfur_ui_set_text_preferences(ui, fonts, count, rtl)` (host retains font ownership; shared via the graphics context) and load fonts with `sulfur_graphics_font_load`. Override built-in control labels with `sulfur_ui_configuration.widget_label` (return `NULL` to keep the default). Set `sulfur_pane_layout.rtl = true` to mirror row/menu layout. Use `sulfur_graphics_font_positions` when aligning carets or hit testing against shaped bidirectional text.
- **Semantic Events**: Controls enqueue semantic events carrying numeric `{ context_id, control_id }` (never raw pointers) onto `events`. Run `sulfur_event_dispatch` after input dispatch so semantic events deliver cleanly (see [events-loop-time.md](events-loop-time.md)).

### Row/Column Pane Layout & Scrolling (`<sulfur/window.h>`)
Build responsive layouts with `sulfur_pane_set_layout` instead of manual coordinate math:
- **Roots**: Native windows provide a default root (`sulfur_window_get_default_pane`); virtual panes size via `sulfur_pane_set_size`; detached layout roots use `sulfur_pane_create_detached` + `sulfur_pane_arrange(root, bounds)` (`sulfur_ui_render_pane` draws their backgrounds; draw them yourself with `sulfur_pane_draw_background` when rendering manually).
- **Layout Modes (`sulfur_pane_layout`)**: `SULFUR_PANE_LAYOUT_{ABSOLUTE,ROW,COLUMN}`, `horizontal` (`LEFT`, `CENTER`, `RIGHT`, `STRETCH_X`), `vertical` (`TOP`, `MIDDLE`, `BOTTOM`, `STRETCH_Y`), `overflow` (`CLIP`, `SCROLL`, `VISIBLE`), `wrap`, `gap`, `line_gap`, `padding`/`border`/`margin` (`sulfur_layout_insets_{uniform,axes}`), min/max/preferred dimensions.
- **Children & Sizing (`sulfur_layout_item`)**: Insert child panes (`sulfur_pane_insert_pane`) or controls (`sulfur_pane_insert_control`) with `SULFUR_LAYOUT_SIZE_{CONTENT,FIXED,PERCENT,FILL}` (`value` = fill weight for `FILL`), opt-in `shrink`, `absolute` positioning, and per-item alignment.
  - Width/height include padding and borders; margins and gaps are additional.
  - Query resolved bounds with `sulfur_pane_resolve_layout` and `sulfur_pane_get_layout_bounds(pane, &outer, &content)`.
- **Scrolling & Custom Pane Input**: Scrollable panes expose `sulfur_pane_get_scroll` / `sulfur_pane_set_scroll` and handle unhandled scroll wheel events via `sulfur_pane_scroll_at`. Attach custom pane input handlers with `sulfur_pane_set_input_handler`, `sulfur_pane_focus_input`, and `sulfur_pane_route_input`.

### Pane Decorations (`<sulfur/ui/pane_decorations.h>`)
Attach chrome directly to layout panes; events publish on `sulfur_ui_pane_event_type` (`TAB_SELECTED`, `TAB_CLOSE_REQUESTED`, `TAB_REORDERED`, `SPLITTER_RESIZED`, `PANE_SCROLLED`):
- **Tabs**: `sulfur_ui_tabs_create(ui, host_pane, &cfg, &tabs)` (`TOP`/`BOTTOM`/`LEFT`/`RIGHT`, optional `drag_reorder`; `tab_length` 0 = content-sized, positive = fixed, `SULFUR_UI_TAB_FILL` = equal share of the strip), `insert` / `remove` / `move` / `select` / `selected` / `count` / `control`. `sulfur_ui_tabs_get_tab(tabs, position, &info)` enumerates tabs in their current order with pane ID, pane, control, selection, disabled and closable state. Handle `SULFUR_UI_TAB_CLOSE_REQUESTED` by calling `sulfur_ui_tabs_remove`.
- **Splitters**: `sulfur_ui_splitter_create(ui, first, second, &cfg, &splitter)` for adjacent panes in an unwrapped row/column (`resize`, `collapse`, `restore`, `reset`, `control`). `sulfur_ui_splitter_get_state` reports the divider position, both pane sizes and ratio, whether and which pane is collapsed, and the retained restore position.
- **Scrollbars**: `sulfur_ui_scrollbar_create(ui, host_pane, vertical, &cfg, &sb)` (`AUTO`/`ALWAYS`/`HIDDEN`, `overlay`, optional step `buttons`, `configure`, `get_geometry`, `control`).
- **Collapsible Areas**: `sulfur_ui_collapsible_create` takes a host, a direct header pane, and a direct content pane. Arrange the host along the reveal axis. The header can contain other interactive controls. Configure SVG disclosure icons and `transition_ns`, and use `sulfur_ui_collapsible_set_expanded` for programmatic changes. `SULFUR_UI_PANE_EXPANDED` and `SULFUR_UI_PANE_COLLAPSED` are pane events. Collapsed content preserves authored layout and control state while excluded from layout, drawing, and input.
- **Accordions**: `sulfur_ui_accordion_create` configures the direction and independent, multiple, exclusive, or required-exclusive policy. Add disclosures whose hosts are direct children. Nest groups inside content panes. Extend inline cards with `sulfur_ui_card_make_collapsible`. Pass the footer to tie it to the body, or attach it to a second disclosure for independent control. Use `sulfur_ui_card_set_skin_svg` with a borrowed SVG for the card background; it replaces the default fill, border, and shadow, and `NULL` restores them.

## 2. Built-In Controls, Artwork, Themes, and Accessibility

All controls expose a base `sulfur_ui_control *` (`sulfur_ui_<kind>_control(c)`), sharing bounds, sizing (`measure`, `set_size_limits`, `set_padding`, `set_margin`), visibility/enabled/focus/stacking/navigation order, `sulfur_ui_control_set_style`, accessibility (`sulfur_ui_control_{set,get}_accessibility`), and generic artwork:
- **Visual animation (`<sulfur/ui/animation.h>`)**: Create tracks with `sulfur_ui_animation_track_create_control` or `sulfur_ui_animation_track_create_pane`. Animate offset, scale, rotation, pivot, opacity, tint, and clip insets without changing layout. Play, reverse, pause, seek, stop, and reset tracks or groups. Advance with the UI event loop or `sulfur_ui_animation_advance`. Hit-testing follows the accumulated pose.
- **Themes & Styles (`<sulfur/ui/theme.h>`, `<sulfur/ui/style.h>`)**: `sulfur_ui_set_theme(ui, SULFUR_UI_THEME_{LIGHT,DARK})`, `sulfur_ui_set_animations_enabled`. Per-control overrides via `sulfur_ui_style_init(&style, SULFUR_UI_STYLE_{STANDARD,SUGGESTED,DESTRUCTIVE,FLAT,PILL,CIRCULAR})` + `SULFUR_UI_STYLE_*` field bitmasks per `sulfur_ui_visual_state`. Without focus artwork, focus rings follow the resolved corner radius inside the control bounds (square where connected buttons join, white on Suggested/Destructive); variant modals follow the current theme's background until you set their appearance.
- **Authoring previews**: `sulfur_ui_control_set_visual_state_override(ctrl, enabled, state)` forces the rendered visual state without changing semantic state or live input (`_get_` reads it). `sulfur_ui_set_preview_options(ui, &(sulfur_ui_preview_options){.show_hidden, .hit_test_disabled, .hidden_opacity})` lays out, draws (opacity 0 = 0.35) and lets `sulfur_ui_hit_test` return hidden controls, and optionally disabled ones; `NULL` clears.
- **Text shadows**: Set `SULFUR_UI_STYLE_TEXT_SHADOW` with `values.text_shadow` (`sulfur_graphics_text_shadow`: straight-alpha color, logical offsets and Gaussian blur radius). Labels, buttons, text fields and slider labels draw it behind their text with the control opacity, and it follows alignment, clipping and the UI scale mode.
- **Generic Raster & SVG Artwork (`<sulfur/ui/control.h>`)**:
  - Icons: `sulfur_ui_control_set_icon(ctrl, visual, w, h)` (`0, 0` = intrinsic size; `NULL` clears).
  - Skins: `sulfur_ui_control_set_skin(ctrl, &artwork, visual)` (borrows `visual`), or owned location/byte loaders `sulfur_ui_control_set_skin_{file,memory}` (supports registered resource providers, `STRETCH`/`CONTAIN`/`COVER`/`NATURAL`/`NINE_SLICE`; SVG element IDs require SVG).

### Control Catalog
- **Labels (`<sulfur/ui/control.h>`)**: `sulfur_ui_label_create` / `destroy` (non-focusable/non-hit-testable by default; uses shared text/image/style/layout setters, plus `SULFUR_UI_ARTWORK_BACKGROUND` skins).
- **Buttons (`<sulfur/ui/button.h>`)**: `sulfur_ui_button_create`, text/image/SVG icons, `set_toggle`, `set_selected`, `set_default`, `set_repeat` (needs `cfg.loop`), `set_group`, connected button bars (`sulfur_ui_pane_set_buttons_connected`). Emits `sulfur_ui_event_type`.
- **Checkboxes (`<sulfur/ui/checkbox.h>`)**: 2-state or 3-state (`UNCHECKED`, `CHECKED`, `INDETERMINATE`), `set_three_state`, `set_placement`, layered skins. Emits `sulfur_ui_event_type` + `sulfur_ui_checkbox_event_type`.
- **Selection Groups & Radio Buttons (`<sulfur/ui/selection_group.h>`, `<sulfur/ui/radio_button.h>`)**: `sulfur_ui_selection_group_create` (`REQUIRED`/`OPTIONAL` policy, arrow-key navigation + wrap), `sulfur_ui_radio_button_create` / `set_group`. Emits `sulfur_ui_selection_event_type`.
- **Switches (`<sulfur/ui/switch.h>`)**: `sulfur_ui_switch_create`, `set_value` / `toggle`, `set_track_text`, `set_transition_duration`. Emits `sulfur_ui_switch_event_type`.
- **Sliders (`<sulfur/ui/slider.h>`)**: Horizontal/vertical, `set_range`, `set_step`, `LIVE` vs `COMMIT_ON_RELEASE`, `TRACK_JUMP` vs `TRACK_PAGE`, keyboard/page/wheel increments (wheel off until nonzero), ticks & value labels, layered skins. Emits `sulfur_ui_slider_event_type`.
  - **Range mode**: `sulfur_ui_slider_set_range_mode(s, true)` adds a second thumb (starts at current value and the maximum). Set/read endpoints with `set_selection(s, lower, upper, notify)` / `get_selection` / `get_selection_preview` (distinct from `set_range` limits; reversed pairs invalid). Events carry `thumb` (`SINGLE`/`LOWER`/`UPPER`_THUMB) plus `lower`/`upper`; scalar `get_value`/preview address the lower endpoint. Tab moves between thumbs; per-thumb accessibility via `get_thumb_accessibility`.
  - **Thumb outline**: built-in handles draw a one-unit theme outline; `sulfur_ui_slider_set_handle_outline(s, width, &rgba_or_NULL)` (width 0 hides; SVG handles supply their own).
- **Text Fields (`<sulfur/ui/control.h>`)**: `sulfur_ui_text_field_create` / `configure` (single-line or multiline, wrapping, `max_characters`, `placeholder`, `validate` callback, grapheme-boundary UTF-8 selection, native Input text sessions & clipboard; viewport pane via `sulfur_ui_text_field_viewport`; colored byte ranges for syntax highlighting via `sulfur_ui_text_field_set_ranges`, shifted on edit). Emits `TEXT_CHANGED` / `TEXT_SELECTION_CHANGED` on `sulfur_ui_event_type`.
  - **Numeric steppers**: set `config.numeric` to a `sulfur_ui_numeric_configuration` (`minimum`, `maximum`, positive `step`, `value`, `decimal_places` 0–9, `minimum_digits` zero padding; copied). Up/Down step, Page Up/Down ×10, hold to repeat (needs `cfg.loop`); Enter/step/focus loss commit with rounding and clamping, Escape restores. Read with `sulfur_ui_text_field_get_value` on `SULFUR_UI_NUMERIC_VALUE_CHANGED`; write in-range values with `set_value`. Stepper buttons use `SULFUR_UI_ROLE_SPIN_BUTTON`.
  - **Passwords & digit formats** (single-line, one mode per field): `password = true` shows one bullet per grapheme; `digit_format` uses `#` visible digit, `*` masked digit, punctuation separators (e.g. `"(###) ###-####"`, `"***-**-####"`). `sulfur_ui_text_field_text` returns the raw value (digits only for formats); `sulfur_ui_text_field_display_text` returns the formatted/masked display. Hidden-character fields disable copy, cut, and undo; never log the raw value.
- **Dropdowns (`<sulfur/ui/dropdown.h>`)**: Accessibility rows report `checkable` and `checked`. `MENU`, `SELECT`, or `TYPEAHEAD` modes (`sulfur_ui_dropdown_create`); hierarchical submenus (list parents before children, stable nonzero item IDs), custom filter/values, async item loading (`set_async` + `REQUEST_ITEMS` -> `sulfur_ui_dropdown_supply` on owner thread). Emits `sulfur_ui_dropdown_event_type`.
- **Virtualized Collections (`<sulfur/ui/collection.h>`)**: Inspect with `sulfur_ui_collection_get_order(c, MODEL|PRESENTATION, ids, capacity, &count)` (presentation order applies expansion, filter and sort; pass `NULL, 0` to count), `get_children(c, parent_id or 0, ...)` and `get_item(c, id, &item)` for parent, checked, expanded and selected flags. List or tree (`tree = true`), model callback (`set_model`) or incremental `insert`/`update`/`remove`/`move`, view filter/sort (`set_view`), multi-select, checkboxes, lazy branch loading (`REQUEST_CHILDREN`), drag reorder, custom `render_item`. Emits `sulfur_ui_collection_event_type`.
- **Tables (`<sulfur/ui/collection.h>`)**: Insert the control from `sulfur_ui_table_create` into a pane. Rows and columns share `sulfur_ui_table_track_definition`. Insert parents first and address tracks and cells by stable IDs. Each axis supports content, fixed, percentage and fill extents, expansion, filtering, lazy child requests and leading or trailing frozen tracks. Pass `SULFUR_UI_TABLE_TRACK_SUMMARY_ONLY` for an aggregate track whose descendants replace its body cells when expanded. The application supplies summary values and comparators.
  - Populate sparse cells with `sulfur_ui_table_set_text` or `sulfur_ui_table_set_cell`. Explicit span arrays include the anchor IDs. A cell may mount a detached pane or control, including a nested table. Configure table, column, row and cell styles in increasing precedence. SVG documents and controls are borrowed.
  - Bulk metadata uses `sulfur_ui_table_set_track_model`. Visible cell materialization uses `sulfur_ui_table_set_cell_model`. Supply a release callback for provider-owned controls and panes. The table copies model text. Give content-sized virtual tracks their `preferred` extent in the metadata callback.
  - Observe `sulfur_ui_table_event_type` for selection, activation, editing, hierarchy and heading actions. Use `sulfur_ui_table_get_accessibility` for stable-ID inspection. Applications can validate edit transitions with the table edit callback and use existing controls to edit values. Run `//examples/ui:tables` and `//examples/ui:collapsible` for native demonstrations. Both also accept `--headless` and `--frames N`.
- **Progress Indicators (`<sulfur/ui/progress.h>`)**: `DETERMINATE`, `INDETERMINATE`, or `SPINNER`; states (`NORMAL`, `ACTIVE`, `PAUSED`, `COMPLETED`, `WARNING`, `ERROR`); label format (`TEXT`, `PERCENT`, `NUMBER`). Emits `sulfur_ui_progress_event_type`.
- **Modals, Dialogs, Popovers, Tooltips, Notifications & Cards (`<sulfur/ui/modal.h>`)**:
  - `sulfur_ui_modal_create` + `sulfur_ui_modal_configure` (variants: `TOOLTIP`, `DIALOG`, `CARD`, `POPOVER`, `NOTIFICATION`; tones: `INFORMATION`, `SUCCESS`, `WARNING`, `ERROR`, `CONFIRMATION`).
  - Layout regions: `sulfur_ui_modal_get_pane` (root) and `sulfur_ui_modal_get_regions(modal, &header, &body, &footer)`. Add footer buttons with `sulfur_ui_modal_add_action` (emits `sulfur_ui_modal_result_event_type`).
  - Positioning: `EXPLICIT`, `ANCHORED` (`set_anchor` / `set_anchor_pane` / `set_anchor_rect` with flip/shift boundary behavior), `POINTER`, `CENTERED`; dismissal policies (`outside_press`, `escape`, `controller_cancel`, `timeout_ns`).
  - Inline non-modal cards: `sulfur_ui_card_configure(pane, header, body, footer, &appearance)`.
- **File & Directory Selector (`<sulfur/ui/modal.h>`)**: `sulfur_ui_file_selector_create(ui, &(sulfur_ui_file_selector_configuration){.mode = SULFUR_UI_SELECT_FILE /* or _DIRECTORY */, .initial_directory, .title, .show_hidden, .accept_file, .user}, &modal)` (strings copied, `user` borrowed; the basename predicate never hides directories; NULL directory = working directory). Open with `sulfur_ui_modal_open`; on `SULFUR_UI_MODAL_CLOSED` for that modal ID, `sulfur_ui_file_selector_path(modal)` returns the absolute path or NULL on cancel (borrowed until next open/destroy, so copy it). Large listings load in batches when `cfg.loop` is set.
- **Color Selector (`<sulfur/ui/modal.h>`)**: `sulfur_ui_color_selector_create(ui, &(sulfur_ui_color_selector_configuration){.title, .initial_color}, &modal)` (finite RGBA 0–1). Saturation/brightness area, hue and opacity sliders, hex (`RRGGBB`/`RRGGBBAA`) and 0–255 RGBA entry. On `SULFUR_UI_MODAL_CLOSED`, `sulfur_ui_color_selector_get_color(modal, &color)` returns the last confirmed color; Cancel/Escape leaves it unchanged.
- **Date & Time Selectors (`<sulfur/ui/modal.h>`)**: `sulfur_ui_datetime_selector_create(ui, empty_row_pane, &(sulfur_ui_datetime_configuration){.kind = SULFUR_UI_SELECT_DATE /* _TIME, _DATE_TIME */, .initial = {y, mo, d, h, mi}, .time_dropdown}, &sel)` fills a caller-owned pane (Gregorian years 1–9999, 24-hour, minute precision, no time zone; unused components read as zero). Typed `YYYY-MM-DD` entry, calendar popup (`open_calendar`; arrows by day/week, Page Up/Down by month), hour/minute numeric steppers, optional half-hour shortcuts. Match `SULFUR_UI_DATETIME_CHANGED` against `sulfur_ui_datetime_selector_control(sel)`, then `get_value`; `set_value` for programmatic changes. Destroy with `sulfur_ui_datetime_selector_destroy` or let the UI context release it.
- **Demos**: `bazel run //examples/ui:showcase` (tabs Basics, Inputs and Menus, Collections, Progress, Modals, Controls); `//examples/ui:numeric_stepper`, `:file_selector`, `:color_selector`, `:datetime_selector` open on the matching tab.

## 3. Low-Level Escape Hatches

- **Custom Hit Shapes**: `sulfur_ui_control_set_hit_shape` (`RECTANGLE`, `ROUNDED`, `ELLIPSE`, `SVG_ALPHA`, `CALLBACK`), `sulfur_ui_control_set_hit_callback`, `sulfur_ui_control_set_hit_svg`, and context-level `sulfur_ui_hit_test`.
- **Custom Modal / Collection Drawing**: Supply `sulfur_ui_modal_set_render` or `sulfur_ui_collection_configuration.render_item` callbacks to record direct `<sulfur/graphics.h>` draws inside managed layout bounds (see [graphics.md](graphics.md)).
- **Manual Focus & Bindings**: Customize keyboard/controller codes in `sulfur_ui_configuration.bindings`; drive focus programmatically via `sulfur_ui_focus_{next,control}` and `sulfur_ui_get_focus`.

## 4. Resource Lifetime & Thread-Safety Rules

- **Thread Affinity**: Single owner thread matching its borrowed `sulfur_input_context` and `sulfur_event_loop` (see [input.md](input.md) and [events-loop-time.md](events-loop-time.md)).
- **Ownership & Borrowing**:
  - `sulfur_ui_context` owns all controls, modals, groups, and decorations created on it; `sulfur_ui_context_destroy` destroys remaining children and releases GPU skin textures.
  - Pane hierarchy membership **borrows** child panes and controls; removing a child or destroying a parent detaches without freeing the child.
  - Borrowed visuals (`set_icon`, `set_skin`, `set_skin_svg`, `set_image`, `set_image_data`) and `sulfur_graphics_font *` in styles must outlive their use; `*_set_skin_{file,memory}` parse internally owned artwork.
  - Event strings (e.g., dropdown query/labels) are valid only during dispatch; copy if retaining.
- **Strict Destruction Order**:
  1. End active Graphics frames and invalidate retained panes.
  2. Destroy `sulfur_ui_context_destroy(ui)` **before** destroying borrowed `sulfur_graphics_context`, `sulfur_window_context`, `sulfur_input_context`, `sulfur_event_loop`, `sulfur_event_context`, or borrowed `sulfur_visual` / `sulfur_svg` / `sulfur_image` assets.

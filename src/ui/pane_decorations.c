#include "ui/ui_internal.h"

#include <limits.h>
#include "input/input_codes.h"
#include <math.h>
#include <stdlib.h>

typedef struct sulfur_ui_pane_decorations decorations;

typedef struct pane_tab {
    sulfur_ui_binary binary;
    sulfur_ui_tabs *tabs;
    sulfur_pane *child;
    uint64_t pane_id;
    double press_position;
    bool closable;
    bool close_pressed;
    bool reordering;
} pane_tab;

struct sulfur_ui_tabs {
    decorations *owner;
    sulfur_pane *strip;
    sulfur_ui_selection_group *group;
    sulfur_ui_tabs_configuration config;
};

struct sulfur_ui_splitter {
    sulfur_ui_binary binary;
    decorations *owner;
    sulfur_ui_splitter *next;
    sulfur_pane *first;
    sulfur_pane *second;
    sulfur_ui_splitter_configuration config;
    double initial_ratio;
    double restore_ratio;
    double origin, start, pending;
    bool horizontal;
    bool dragging;
    bool collapsed;
    bool collapsed_first;
};

struct sulfur_ui_scrollbar {
    sulfur_ui_binary binary;
    decorations *owner;
    sulfur_ui_scrollbar_configuration config;
    double grab;
    bool vertical;
    bool dragging;
};

struct sulfur_ui_collapsible {
    sulfur_ui_binary binary;
    decorations *owner;
    sulfur_ui_collapsible *next;
    sulfur_ui_accordion *accordion;
    sulfur_ui_collapsible *group_next;
    sulfur_pane *header, *content, *footer;
    sulfur_ui_transition transition;
    double content_extent, footer_extent;
    uint64_t duration;
    bool horizontal, expanded, hide_indicator;
};

struct sulfur_ui_accordion {
    decorations *owner;
    sulfur_ui_collapsible *members;
    sulfur_ui_selection_group *selection;
    sulfur_ui_accordion_policy policy;
};

struct sulfur_ui_pane_decorations {
    decorations *next;
    sulfur_ui_context *context;
    sulfur_pane *pane;
    sulfur_ui_tabs *tabs;
    sulfur_ui_splitter *splitters;
    sulfur_ui_scrollbar *bars[2];
    sulfur_ui_collapsible *areas;
    sulfur_ui_accordion *accordion;
    const sulfur_svg *card_skin;
    double last_x, last_y;
    sulfur_ui_activation_source scroll_source;
    uint64_t scroll_time;
};

const sulfur_event_type sulfur_ui_pane_event_type = {.size = sizeof(sulfur_ui_pane_event)};

static const sulfur_pane_decoration_ops decoration_ops;
static const sulfur_ui_control_ops tab_ops, splitter_ops, scrollbar_ops;

static sulfur_status enqueue(decorations *owner, sulfur_ui_pane_event event)
{
    event.context_id = owner->context->config.context_id;
    event.pane_id = sulfur_pane_id(owner->pane);
    if (event.monotonic_ns == 0U) {
        event.monotonic_ns = sulfur_ui_monotonic_ns();
    }
    sulfur_status status = sulfur_event_enqueue(owner->context->config.events, &sulfur_ui_pane_event_type, &event);
    if (status != SULFUR_STATUS_SUCCESS) {
        owner->context->last_error = status;
    }
    return status;
}

static sulfur_status get_decorations(sulfur_ui_context *context, sulfur_pane *pane, decorations **output)
{
    if (context == NULL || pane == NULL || pane->destroy_pending || pane->decoration_child) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_ui_modal *modal = sulfur_ui_pane_modal(pane);
    if (modal != NULL && modal->context != context) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pane->window != NULL && context->config.window_id != 0U &&
        context->config.window_id != pane->window->confirmed.id) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pane->decoration != NULL) {
        decorations *owner = pane->decoration;
        if (owner->context != context) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        *output = owner;
        return SULFUR_STATUS_SUCCESS;
    }
    decorations *owner = calloc(1U, sizeof(*owner));
    if (owner == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    owner->context = context;
    owner->pane = pane;
    owner->last_x = pane->scroll.x;
    owner->last_y = pane->scroll.y;
    owner->scroll_source = SULFUR_UI_SOURCE_PROGRAMMATIC;
    owner->next = context->pane_decorations;
    context->pane_decorations = owner;
    sulfur_pane_attach_decoration(pane, &decoration_ops, owner);
    *output = owner;
    return SULFUR_STATUS_SUCCESS;
}

static void dirty(decorations *owner)
{
    sulfur_pane_layout_dirty(owner->pane);
    sulfur_ui_mark_dirty(owner->context);
}

sulfur_status sulfur_ui_card_set_skin_svg(sulfur_ui_context *context, sulfur_pane *pane, const sulfur_svg *document)
{
    decorations *owner;
    sulfur_status status = get_decorations(context, pane, &owner);
    if (status == SULFUR_STATUS_SUCCESS) {
        owner->card_skin = document;
        dirty(owner);
        sulfur_ui_notify_dirty(context);
    }
    return status;
}

static sulfur_status finish(sulfur_ui_context *context, sulfur_status status)
{
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

static bool valid_size(double size)
{
    return isfinite(size) && size >= 0.0 && size <= INT32_MAX;
}

static bool vertical_tabs(const sulfur_ui_tabs *tabs)
{
    return tabs->config.edge == SULFUR_UI_PANE_LEFT || tabs->config.edge == SULFUR_UI_PANE_RIGHT;
}

static sulfur_layout_rect take_strip(const sulfur_ui_tabs *tabs, sulfur_layout_rect *inner)
{
    sulfur_layout_rect strip = *inner;
    double size = tabs->config.strip_size;
    switch (tabs->config.edge) {
    case SULFUR_UI_PANE_TOP:
        strip.height = fmin(inner->height, size);
        inner->y += strip.height;
        inner->height -= strip.height;
        break;
    case SULFUR_UI_PANE_BOTTOM:
        strip.height = fmin(inner->height, size);
        inner->height -= strip.height;
        strip.y += inner->height;
        break;
    case SULFUR_UI_PANE_LEFT:
        strip.width = fmin(inner->width, size);
        inner->x += strip.width;
        inner->width -= strip.width;
        break;
    case SULFUR_UI_PANE_RIGHT:
        strip.width = fmin(inner->width, size);
        inner->width -= strip.width;
        strip.x += inner->width;
        break;
    }
    return strip;
}

static sulfur_layout_insets occupied_insets(void *data, sulfur_layout_rect inner, unsigned *state)
{
    decorations *owner = data;
    sulfur_layout_rect body = inner;
    if (owner->tabs != NULL && owner->tabs->strip->child_count != 0U) {
        (void)take_strip(owner->tabs, &body);
    }
    bool first = *state == UINT_MAX;
    if (first) {
        *state = 0U;
    }
    for (unsigned axis = 0U; axis < 2U; ++axis) {
        sulfur_ui_scrollbar *bar = owner->bars[axis];
        if (bar == NULL || bar->config.visibility == SULFUR_UI_SCROLLBAR_HIDDEN) {
            continue;
        }
        double maximum = axis == 0U ? owner->pane->scroll.max_x : owner->pane->scroll.max_y;
        if (bar->config.visibility == SULFUR_UI_SCROLLBAR_ALWAYS || (!first && maximum > 1e-8)) {
            *state |= 1U << axis;
        }
        if ((*state & (1U << axis)) != 0U && !bar->config.overlay) {
            if (axis == 0U) {
                body.height -= fmin(body.height, bar->config.thickness);
            } else {
                body.width -= fmin(body.width, bar->config.thickness);
            }
        }
    }
    return (sulfur_layout_insets){body.x - inner.x, body.y - inner.y,
        inner.x + inner.width - body.x - body.width, inner.y + inner.height - body.y - body.height};
}

static void set_bar_bounds(sulfur_ui_scrollbar *bar, bool visible, sulfur_layout_rect bounds)
{
    sulfur_ui_control *control = &bar->binary.control;
    control->bounds = (sulfur_ui_rect){bounds.x, bounds.y, bounds.width, bounds.height};
    bool was_visible = control->visible;
    bool was_enabled = control->enabled;
    control->visible = visible && bounds.width > 0.0 && bounds.height > 0.0;
    control->enabled = (bar->vertical ? bar->owner->pane->scroll.max_y : bar->owner->pane->scroll.max_x) > 1e-8;
    if (!control->visible || !control->enabled) {
        if (was_visible && was_enabled) {
            (void)sulfur_ui_control_cancel(control, 0U);
            if (control->context->focused == control) {
                ++control->context->operation_depth;
                (void)sulfur_ui_focus_control(control->context, NULL, false);
                --control->context->operation_depth;
            }
        }
    }
}

static sulfur_status arrange_decorations(void *data, sulfur_layout_rect inner, unsigned state)
{
    decorations *owner = data;
    owner->pane->decoration_clips_content = owner->tabs != NULL && owner->tabs->strip->child_count != 0U;
    if (owner->pane->decoration_clips_content) {
        sulfur_layout_rect strip = take_strip(owner->tabs, &inner);
        sulfur_status status = sulfur_pane_arrange_decoration_child(owner->tabs->strip, strip);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    double horizontal = (state & 1U) == 0U ? 0.0 : fmin(inner.height, owner->bars[0]->config.thickness);
    double vertical = (state & 2U) == 0U ? 0.0 : fmin(inner.width, owner->bars[1]->config.thickness);
    if (owner->bars[0] != NULL) {
        set_bar_bounds(owner->bars[0], (state & 1U) != 0U, (sulfur_layout_rect){
            inner.x, inner.y + inner.height - horizontal, inner.width - vertical, horizontal});
    }
    if (owner->bars[1] != NULL) {
        set_bar_bounds(owner->bars[1], (state & 2U) != 0U, (sulfur_layout_rect){
            inner.x + inner.width - vertical, inner.y, vertical, inner.height - horizontal});
    }
    sulfur_pane_scroll scroll = owner->pane->scroll;
    if (scroll.x != owner->last_x || scroll.y != owner->last_y) {
        owner->last_x = scroll.x;
        owner->last_y = scroll.y;
        sulfur_ui_mark_dirty(owner->context);
        (void)enqueue(owner, (sulfur_ui_pane_event){
            .kind = SULFUR_UI_PANE_SCROLLED, .scroll_x = scroll.x, .scroll_y = scroll.y,
            .source = owner->scroll_source, .monotonic_ns = owner->scroll_time,
        });
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_part(sulfur_ui_binary *binary, sulfur_ui_artwork_layer layer,
    const sulfur_ui_visual *visual, sulfur_ui_rect bounds, const sulfur_ui_style_values *values,
    sulfur_graphics_target *target, double scale, double border)
{
    if (bounds.width <= 0.0 || bounds.height <= 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    bool drawn;
    sulfur_status status = sulfur_ui_artwork_draw(binary, layer, visual, bounds, target, scale, values->opacity, &drawn);
    return status != SULFUR_STATUS_SUCCESS || drawn ? status
        : sulfur_ui_indicator_draw_surface(bounds, values->radius, border, values, target);
}

static sulfur_status draw_focus(sulfur_ui_binary *binary, const sulfur_ui_visual *visual,
    const sulfur_ui_style_values *values, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_rect bounds = binary->control.bounds;
    sulfur_status status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_OVERLAY,
        visual, bounds, target, scale, values->opacity, NULL);
    if (status == SULFUR_STATUS_SUCCESS && visual->focus_visible) {
        bool drawn;
        status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_FOCUS,
            visual, bounds, target, scale, values->opacity, &drawn);
        if (status == SULFUR_STATUS_SUCCESS && !drawn && values->focus_width > 0.0 &&
            bounds.width > 2.0 && bounds.height > 2.0) {
            status = sulfur_ui_draw_focus_ring(target, bounds, values->radius,
                values->focus_width, SULFUR_UI_CORNERS_ALL, values->focus);
        }
    }
    return status;
}

static pane_tab *tab_at(const sulfur_ui_tabs *tabs, size_t index)
{
    return (pane_tab *)tabs->strip->children[index].child.control->binary;
}

static size_t tab_index(const sulfur_ui_tabs *tabs, uint64_t id)
{
    for (size_t i = 0U; i < tabs->strip->child_count; ++i) {
        if (tab_at(tabs, i)->pane_id == id) {
            return i;
        }
    }
    return tabs->strip->child_count;
}

static sulfur_status tab_selection(void *data, sulfur_ui_control *previous, sulfur_ui_control *selected,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_tabs *tabs = data;
    pane_tab *old = previous == NULL ? NULL : (pane_tab *)previous->binary;
    pane_tab *next = selected == NULL ? NULL : (pane_tab *)selected->binary;
    sulfur_ui_context *context = tabs->owner->context;
    ++context->operation_depth;
    if (old != NULL && old->child != NULL) {
        sulfur_pane_set_tab_inactive(old->child, true);
    }
    if (next != NULL && next->child != NULL) {
        sulfur_pane_set_tab_inactive(next->child, false);
    }
    if (context->capture != NULL && !sulfur_pane_layout_visible(context->capture->layout_parent)) {
        (void)sulfur_ui_control_cancel(context->capture, timestamp);
    }
    if (context->focused != NULL && !sulfur_pane_layout_visible(context->focused->layout_parent)) {
        (void)sulfur_ui_focus_control(context, selected, true);
    }
    --context->operation_depth;
    dirty(tabs->owner);
    return enqueue(tabs->owner, (sulfur_ui_pane_event){
        .kind = SULFUR_UI_TAB_SELECTED, .source = source, .monotonic_ns = timestamp,
        .control_id = sulfur_ui_control_id(selected), .previous_pane_id = old == NULL ? 0U : old->pane_id,
        .first_pane_id = next == NULL ? 0U : next->pane_id,
    });
}

sulfur_status sulfur_ui_tabs_create(sulfur_ui_context *context, sulfur_pane *pane,
    const sulfur_ui_tabs_configuration *config, sulfur_ui_tabs **tabs)
{
    if (tabs == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *tabs = NULL;
    sulfur_ui_tabs_configuration values = config == NULL
        ? (sulfur_ui_tabs_configuration){.edge = SULFUR_UI_PANE_TOP, .strip_size = 38.0} : *config;
    if (values.edge < SULFUR_UI_PANE_TOP || values.edge > SULFUR_UI_PANE_RIGHT ||
        values.alignment < SULFUR_UI_ALIGN_START || values.alignment > SULFUR_UI_ALIGN_END ||
        !valid_size(values.strip_size) || values.strip_size <= 0.0 ||
        (values.tab_length != SULFUR_UI_TAB_FILL && !valid_size(values.tab_length))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    decorations *owner;
    sulfur_status status = get_decorations(context, pane, &owner);
    if (status != SULFUR_STATUS_SUCCESS || owner->tabs != NULL) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INVALID_ARGUMENT : status;
    }
    sulfur_ui_tabs *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->owner = owner;
    created->config = values;
    ++context->operation_depth;
    status = sulfur_pane_create_detached(&created->strip);
    if (status == SULFUR_STATUS_SUCCESS) {
        bool vertical = vertical_tabs(created);
        sulfur_pane_layout layout = {
            .mode = vertical ? SULFUR_PANE_LAYOUT_COLUMN : SULFUR_PANE_LAYOUT_ROW,
            .horizontal = vertical ? SULFUR_LAYOUT_STRETCH_X : (sulfur_layout_horizontal)values.alignment,
            .vertical = vertical ? (sulfur_layout_vertical)values.alignment : SULFUR_LAYOUT_STRETCH_Y,
            .overflow = SULFUR_LAYOUT_SCROLL, .gap = 2.0,
        };
        status = sulfur_pane_set_layout(created->strip, &layout);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_selection_group_create(context, &created->group);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_pane_destroy(created->strip);
        free(created);
        return finish(context, status);
    }
    created->strip->parent = pane;
    created->strip->decoration_child = true;
    sulfur_ui_selection_set_callback(created->group, tab_selection, created);
    (void)sulfur_ui_selection_group_set_navigation(created->group,
        vertical_tabs(created) ? SULFUR_UI_SELECTION_ARROWS_VERTICAL : SULFUR_UI_SELECTION_ARROWS_HORIZONTAL, true);
    owner->tabs = created;
    *tabs = created;
    dirty(owner);
    return finish(context, SULFUR_STATUS_SUCCESS);
}

static void detach_pane(sulfur_pane *parent, sulfur_pane *pane)
{
    for (size_t i = 0U; i < parent->child_count; ++i) {
        if (parent->children[i].child.pane == pane) {
            (void)sulfur_pane_remove_child(parent, i);
            return;
        }
    }
}

static sulfur_status remove_tab(sulfur_ui_tabs *tabs, pane_tab *tab, bool detach)
{
    sulfur_pane *child = tab->child;
    tab->child = NULL;
    if (child != NULL) {
        sulfur_pane_set_tab_inactive(child, false);
    }
    sulfur_status status = sulfur_ui_selection_group_remove(tabs->group, tab->binary.control.id);
    if (detach && child != NULL) {
        detach_pane(tabs->owner->pane, child);
    }
    sulfur_ui_control_destroy(&tab->binary.control);
    dirty(tabs->owner);
    return status;
}

void sulfur_ui_tabs_destroy(sulfur_ui_tabs *tabs)
{
    if (tabs == NULL) {
        return;
    }
    decorations *owner = tabs->owner;
    sulfur_ui_context *context = owner->context;
    ++context->operation_depth;
    owner->tabs = NULL;
    sulfur_ui_selection_set_callback(tabs->group, NULL, NULL);
    sulfur_ui_selection_group_destroy(tabs->group);
    while (tabs->strip->child_count != 0U) {
        pane_tab *tab = tab_at(tabs, tabs->strip->child_count - 1U);
        if (tab->child != NULL) {
            sulfur_pane_set_tab_inactive(tab->child, false);
            detach_pane(owner->pane, tab->child);
        }
        sulfur_ui_control_destroy(&tab->binary.control);
    }
    tabs->strip->parent = NULL;
    sulfur_pane_destroy(tabs->strip);
    dirty(owner);
    free(tabs);
    (void)finish(context, SULFUR_STATUS_SUCCESS);
}

static sulfur_layout_item tab_item(const sulfur_ui_tabs *tabs)
{
    sulfur_layout_size length = tabs->config.tab_length > 0.0
        ? (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, tabs->config.tab_length}
        : (sulfur_layout_size){SULFUR_LAYOUT_SIZE_CONTENT, 0.0};
    if (tabs->config.tab_length == SULFUR_UI_TAB_FILL) {
        length = (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FILL, 1};
    }
    return vertical_tabs(tabs) ? (sulfur_layout_item){.height = length, .width = {SULFUR_LAYOUT_SIZE_FILL, 1}}
        : (sulfur_layout_item){.width = length, .height = {SULFUR_LAYOUT_SIZE_FILL, 1}};
}

sulfur_status sulfur_ui_tabs_insert(sulfur_ui_tabs *tabs, sulfur_pane *child, size_t position,
    const sulfur_ui_tab_configuration *config)
{
    if (tabs == NULL || child == NULL || config == NULL || position > tabs->strip->child_count ||
        child->tab_inactive || tab_index(tabs, sulfur_pane_id(child)) != tabs->strip->child_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    pane_tab *tab = calloc(1U, sizeof(*tab));
    if (tab == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    decorations *owner = tabs->owner;
    sulfur_ui_context *context = owner->context;
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_binary_init(context, &tab->binary, &tab_ops, SULFUR_UI_ROLE_TAB,
        (sulfur_ui_indicator){.width = config->closable ? 14.0 : 0.0, .height = 14.0, .gap = 6.0}, 0U);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(tab);
        return finish(context, status);
    }
    tab->tabs = tabs;
    tab->pane_id = sulfur_pane_id(child);
    tab->closable = config->closable;
    sulfur_ui_control *control = &tab->binary.control;
    control->enabled = !config->disabled;
    control->touch_scrolls_on_drag = !tabs->config.drag_reorder;
    control->stacking = 100;
    sulfur_ui_resort(context);
    tab->binary.content.content_layout = SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT;
    status = sulfur_ui_control_set_text(control, config->label);
    if (status == SULFUR_STATUS_SUCCESS && config->icon != NULL) {
        status = sulfur_ui_control_set_svg_icon(control, config->icon, 16, 16);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_layout_item item = tab_item(tabs);
        status = sulfur_pane_insert_control(tabs->strip, control, position, &item);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_pane(owner->pane, child, owner->pane->child_count, &(sulfur_layout_item){
            .absolute = true, .width = {SULFUR_LAYOUT_SIZE_FILL, 1}, .height = {SULFUR_LAYOUT_SIZE_FILL, 1},
        });
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        tab->child = child;
        sulfur_pane_set_tab_inactive(child, true);
        control->decoration_host = owner->pane;
        status = sulfur_ui_selection_group_add(tabs->group, control);
        if (control->selection_group != NULL) {
            sulfur_ui_selection_move(tabs->group, control->id, position);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS && control->selection_group == NULL) {
        if (tab->child != NULL) {
            tab->child = NULL;
            sulfur_pane_set_tab_inactive(child, false);
            detach_pane(owner->pane, child);
        }
        sulfur_ui_control_destroy(control);
    }
    dirty(owner);
    return finish(context, status);
}

sulfur_status sulfur_ui_tabs_remove(sulfur_ui_tabs *tabs, uint64_t pane_id)
{
    if (tabs == NULL || tab_index(tabs, pane_id) == tabs->strip->child_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = tabs->owner->context;
    ++context->operation_depth;
    return finish(context, remove_tab(tabs, tab_at(tabs, tab_index(tabs, pane_id)), true));
}

static sulfur_status move_tab(sulfur_ui_tabs *tabs, size_t index, size_t position,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    if (index >= tabs->strip->child_count || position >= tabs->strip->child_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index == position) {
        return SULFUR_STATUS_SUCCESS;
    }
    pane_tab *tab = tab_at(tabs, index);
    sulfur_ui_control *control = &tab->binary.control;
    sulfur_layout_item item = tab_item(tabs);
    sulfur_status status = sulfur_pane_insert_control(tabs->strip, control, position, &item);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_selection_move(tabs->group, control->id, position);
        status = enqueue(tabs->owner, (sulfur_ui_pane_event){
            .kind = SULFUR_UI_TAB_REORDERED, .source = source, .monotonic_ns = timestamp,
            .first_pane_id = tab->pane_id, .control_id = control->id, .position = position,
        });
    }
    return status;
}

sulfur_status sulfur_ui_tabs_move(sulfur_ui_tabs *tabs, uint64_t pane_id, size_t position)
{
    if (tabs == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = tabs->owner->context;
    ++context->operation_depth;
    return finish(context, move_tab(tabs, tab_index(tabs, pane_id), position,
        SULFUR_UI_SOURCE_PROGRAMMATIC, 0U));
}

sulfur_ui_control *sulfur_ui_tabs_control(const sulfur_ui_tabs *tabs, uint64_t pane_id)
{
    if (tabs == NULL) {
        return NULL;
    }
    size_t index = tab_index(tabs, pane_id);
    return index == tabs->strip->child_count ? NULL : &tab_at(tabs, index)->binary.control;
}

sulfur_status sulfur_ui_tabs_get_tab(const sulfur_ui_tabs *tabs, size_t position, sulfur_ui_tab_information *info)
{
    if (tabs == NULL || info == NULL || position >= tabs->strip->child_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    pane_tab *tab = tab_at(tabs, position);
    sulfur_ui_control *control = &tab->binary.control;
    *info = (sulfur_ui_tab_information){
        .pane_id = tab->pane_id, .pane = tab->child, .control = control, .position = position,
        .selected = sulfur_ui_selection_contains(control), .disabled = !control->enabled, .closable = tab->closable,
    };
    return SULFUR_STATUS_SUCCESS;
}

size_t sulfur_ui_tabs_count(const sulfur_ui_tabs *tabs)
{
    return tabs == NULL ? 0U : tabs->strip->child_count;
}

uint64_t sulfur_ui_tabs_selected(const sulfur_ui_tabs *tabs)
{
    if (tabs != NULL) {
        uint64_t id = sulfur_ui_selection_group_selected(tabs->group);
        for (size_t i = 0U; i < tabs->strip->child_count; ++i) {
            pane_tab *tab = tab_at(tabs, i);
            if (tab->binary.control.id == id) {
                return tab->pane_id;
            }
        }
    }
    return 0U;
}

sulfur_status sulfur_ui_tabs_select(sulfur_ui_tabs *tabs, uint64_t pane_id)
{
    sulfur_ui_control *control = sulfur_ui_tabs_control(tabs, pane_id);
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = control->context;
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_selection_group_select(tabs->group, control->id, true);
    if (status == SULFUR_STATUS_SUCCESS && sulfur_pane_resolve_layout(tabs->owner->pane) == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_scroll_control_into_view(control);
    }
    return finish(context, status);
}

static bool close_area(const pane_tab *tab, double x, double y)
{
    sulfur_ui_rect bounds = tab->binary.control.bounds;
    return tab->closable && x >= bounds.x + fmax(0.0, bounds.width - 22.0) &&
        x < bounds.x + bounds.width && y >= bounds.y && y < bounds.y + bounds.height;
}

static sulfur_status request_close(pane_tab *tab, sulfur_ui_activation_source source, uint64_t timestamp)
{
    return enqueue(tab->tabs->owner, (sulfur_ui_pane_event){
        .kind = SULFUR_UI_TAB_CLOSE_REQUESTED, .source = source, .monotonic_ns = timestamp,
        .control_id = tab->binary.control.id, .first_pane_id = tab->pane_id,
    });
}

static sulfur_status activate_tab(sulfur_ui_control *control, sulfur_ui_activation_source source, uint64_t timestamp)
{
    pane_tab *tab = (pane_tab *)control->binary;
    return tab->close_pressed ? request_close(tab, source, timestamp)
        : sulfur_ui_selection_activate(control, source, timestamp, true);
}

static sulfur_status input_tab(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    pane_tab *tab = (pane_tab *)control->binary;
    if (event->kind == SULFUR_INPUT_SCROLLED && isfinite(event->value)) {
        sulfur_pane_scroll scroll;
        sulfur_status status = sulfur_pane_get_scroll(tab->tabs->strip, &scroll);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        double delta = event->value * 28.0;
        bool vertical = vertical_tabs(tab->tabs);
        status = sulfur_pane_set_scroll(tab->tabs->strip, vertical ? scroll.x : scroll.x + delta,
            vertical ? scroll.y + delta : scroll.y);
        *handled = status == SULFUR_STATUS_SUCCESS &&
            (scroll.x != tab->tabs->strip->scroll.x || scroll.y != tab->tabs->strip->scroll.y);
        if (*handled) {
            sulfur_ui_control_redraw(control);
        }
        return status;
    }
    if (source == SULFUR_UI_SOURCE_KEYBOARD && event->kind == SULFUR_INPUT_KEY_PRESSED &&
        code == KEY_DELETE && tab->closable) {
        *handled = true;
        return request_close(tab, source, event->monotonic_ns);
    }
    return sulfur_ui_press_input(control, event, source, code, handled);
}

static sulfur_status interact_tab(sulfur_ui_control *control,
    const sulfur_ui_interaction *interaction, bool *handled)
{
    pane_tab *tab = (pane_tab *)control->binary;
    bool direct = interaction->source == SULFUR_UI_SOURCE_POINTER || interaction->source == SULFUR_UI_SOURCE_TOUCH;
    double coordinate = vertical_tabs(tab->tabs) ? interaction->y : interaction->x;
    if (interaction->kind == SULFUR_UI_INTERACTION_BEGIN) {
        tab->close_pressed = direct && close_area(tab, interaction->x, interaction->y);
        tab->reordering = false;
        tab->press_position = coordinate;
    } else if (interaction->kind == SULFUR_UI_INTERACTION_MOVE && direct && !tab->close_pressed &&
        tab->tabs->config.drag_reorder && fabs(coordinate - tab->press_position) >= 6.0) {
        size_t index = tab_index(tab->tabs, tab->pane_id);
        size_t position = index;
        for (size_t i = 0U; i < tab->tabs->strip->child_count; ++i) {
            sulfur_ui_rect bounds = tab_at(tab->tabs, i)->binary.control.bounds;
            double middle = vertical_tabs(tab->tabs) ? bounds.y + bounds.height * 0.5 : bounds.x + bounds.width * 0.5;
            if ((i > index && coordinate > middle) || (i < index && coordinate < middle)) {
                position = i < index && position < index ? position : i;
            }
        }
        if (position != index) {
            tab->reordering = true;
            *handled = true;
            return move_tab(tab->tabs, index, position, interaction->source, interaction->timestamp);
        }
    }
    bool suppress = tab->reordering || (tab->close_pressed && interaction->kind == SULFUR_UI_INTERACTION_RELEASE &&
        !close_area(tab, interaction->x, interaction->y));
    sulfur_status status = sulfur_ui_press_interact(control, &tab->binary.press, interaction, suppress, handled);
    if (interaction->kind != SULFUR_UI_INTERACTION_BEGIN && interaction->kind != SULFUR_UI_INTERACTION_MOVE) {
        tab->close_pressed = false;
        tab->reordering = false;
    }
    return status;
}

static sulfur_status render_tab(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    pane_tab *tab = (pane_tab *)control->binary;
    sulfur_ui_visual visual = sulfur_ui_control_visual(control, tab->binary.press.pressed,
        sulfur_ui_selection_contains(control));
    sulfur_ui_style_values values;
    sulfur_ui_style_resolve(control->context->theme, control->style, &visual, &values);
    sulfur_ui_rect bounds = control->bounds;
    sulfur_status status = draw_part(&tab->binary, SULFUR_UI_ARTWORK_BACKGROUND, &visual,
        bounds, &values, target, scale, 1.0);
    sulfur_ui_rect label = bounds;
    if (tab->closable && label.width >= 28.0) {
        label.width -= 19.0;
        float x = (float)(bounds.x + bounds.width - 12.0);
        float y = (float)(bounds.y + bounds.height * 0.5);
        sulfur_graphics_color color = values.text;
        color.alpha *= (float)values.opacity;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_stroke_line(target, x - 3, y - 3, x + 3, y + 3, 1.5f, color);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_stroke_line(target, x - 3, y + 3, x + 3, y - 3, 1.5f, color);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_content_draw(control, control->content, label, sulfur_ui_control_padding(control),
            target, scale, &values);
    }
    return status == SULFUR_STATUS_SUCCESS ? draw_focus(&tab->binary, &visual, &values, target, scale) : status;
}

static void tab_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    info->name = info->name == NULL ? control->content->text : info->name;
    info->selected = sulfur_ui_selection_contains(control);
    const pane_tab *tab = (const pane_tab *)control->binary;
    info->group_id = sulfur_ui_selection_group_id(tab->tabs->group);
    info->position_in_group = sulfur_ui_selection_position(control);
    info->group_size = sulfur_ui_selection_group_count(tab->tabs->group);
}

static const sulfur_ui_control_ops tab_ops = {
    .destroy = sulfur_ui_binary_destroy, .release_graphics = sulfur_ui_binary_release_graphics,
    .measure = sulfur_ui_binary_measure, .render = render_tab, .accessibility = tab_accessibility,
    .interact = interact_tab, .input = input_tab, .activate = activate_tab,
};

static bool adjacent(sulfur_ui_splitter *splitter, bool present, size_t *position)
{
    sulfur_pane *parent = splitter->owner->pane;
    if (parent->layout.wrap || parent->layout.mode !=
        (splitter->horizontal ? SULFUR_PANE_LAYOUT_ROW : SULFUR_PANE_LAYOUT_COLUMN)) {
        return false;
    }
    for (size_t i = 0U; i + (present ? 2U : 1U) < parent->child_count; ++i) {
        size_t last = i + (present ? 2U : 1U);
        const sulfur_pane_child *first = &parent->children[i].child;
        const sulfur_pane_child *second = &parent->children[last].child;
        if (first->pane == splitter->first && second->pane == splitter->second &&
            !first->item.absolute && !second->item.absolute &&
            (!present || parent->children[i + 1U].child.control == &splitter->binary.control)) {
            if (position != NULL) {
                *position = i + 1U;
            }
            return true;
        }
    }
    return false;
}

static double pane_extent(const sulfur_pane *pane, bool horizontal)
{
    return horizontal ? pane->layout_outer.width : pane->layout_outer.height;
}

static bool splitter_eligible(sulfur_ui_splitter *splitter)
{
    return adjacent(splitter, true, NULL) && sulfur_pane_layout_visible(splitter->first) &&
        sulfur_pane_layout_visible(splitter->second);
}

static double pair_size(const sulfur_ui_splitter *splitter)
{
    return pane_extent(splitter->first, splitter->horizontal) + pane_extent(splitter->second, splitter->horizontal);
}

static double constrain_split(const sulfur_ui_splitter *splitter, double value, double total)
{
    sulfur_pane_layout a = splitter->first->layout, b = splitter->second->layout;
    double minimum_a = splitter->horizontal ? a.min_width : a.min_height;
    double minimum_b = splitter->horizontal ? b.min_width : b.min_height;
    double maximum_a = splitter->horizontal ? a.max_width : a.max_height;
    double maximum_b = splitter->horizontal ? b.max_width : b.max_height;
    double lower = fmax(minimum_a, maximum_b > 0.0 ? total - maximum_b : 0.0);
    double upper = fmin(total - minimum_b, maximum_a > 0.0 ? maximum_a : total);
    return lower > upper ? pane_extent(splitter->first, splitter->horizontal)
        : fmax(lower, fmin(upper, value));
}

static sulfur_status resize_split(sulfur_ui_splitter *splitter, double first_size,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    decorations *owner = splitter->owner;
    sulfur_status status = sulfur_pane_resolve_layout(owner->pane);
    if (status != SULFUR_STATUS_SUCCESS || !splitter_eligible(splitter)) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INVALID_ARGUMENT : status;
    }
    double before = pane_extent(splitter->first, splitter->horizontal);
    double total = pair_size(splitter);
    double size = constrain_split(splitter, first_size, total);
    if (fabs(before - size) < 1e-8) {
        return SULFUR_STATUS_SUCCESS;
    }
    status = sulfur_pane_resize_pair(owner->pane, splitter->first, splitter->second, size, total - size,
        splitter->config.fixed);
    if (status == SULFUR_STATUS_SUCCESS &&
        fabs(pane_extent(splitter->first, splitter->horizontal) - before) >= 1e-8) {
        sulfur_ui_mark_dirty(owner->context);
        status = enqueue(owner, (sulfur_ui_pane_event){
            .kind = SULFUR_UI_SPLITTER_RESIZED, .source = source, .monotonic_ns = timestamp,
            .control_id = splitter->binary.control.id, .first_pane_id = sulfur_pane_id(splitter->first),
            .second_pane_id = sulfur_pane_id(splitter->second), .first_bounds = splitter->first->layout_outer,
            .second_bounds = splitter->second->layout_outer,
        });
    }
    return status;
}

sulfur_status sulfur_ui_splitter_create(sulfur_ui_context *context, sulfur_pane *first, sulfur_pane *second,
    const sulfur_ui_splitter_configuration *config, sulfur_ui_splitter **splitter)
{
    if (splitter == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *splitter = NULL;
    const sulfur_ui_splitter_configuration values = config == NULL
        ? (sulfur_ui_splitter_configuration){.thickness = 6.0, .hit_size = 12.0, .keyboard_step = 12.0} : *config;
    if (first == NULL || second == NULL || first == second || first->parent == NULL ||
        first->parent != second->parent || !valid_size(values.thickness) || values.thickness <= 0.0 ||
        !valid_size(values.hit_size) || values.hit_size < values.thickness ||
        !valid_size(values.keyboard_step) || values.keyboard_step <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    decorations *owner;
    sulfur_status status = get_decorations(context, first->parent, &owner);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_splitter *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->owner = owner;
    created->first = first;
    created->second = second;
    created->config = values;
    created->horizontal = owner->pane->layout.mode == SULFUR_PANE_LAYOUT_ROW;
    size_t position;
    if (!adjacent(created, false, &position)) {
        free(created);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_layout_item a = owner->pane->children[position - 1U].child.item;
    sulfur_layout_item b = owner->pane->children[position].child.item;
    ++context->operation_depth;
    status = sulfur_ui_binary_init(context, &created->binary, &splitter_ops, SULFUR_UI_ROLE_SPLITTER,
        (sulfur_ui_indicator){0}, 1U << SULFUR_UI_ARTWORK_INDICATOR);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return finish(context, status);
    }
    sulfur_ui_control *control = &created->binary.control;
    status = sulfur_pane_insert_control(owner->pane, control, position, &(sulfur_layout_item){
        .width = created->horizontal ? (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, values.thickness}
            : (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FILL, 1},
        .height = created->horizontal ? (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FILL, 1}
            : (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, values.thickness},
    });
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_resolve_layout(owner->pane);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_ui_control_destroy(control);
        return finish(context, status);
    }
    double slop = (values.hit_size - values.thickness) * 0.5;
    control->hit_slop_x = created->horizontal ? slop : 0.0;
    control->hit_slop_y = created->horizontal ? 0.0 : slop;
    control->decoration_host = owner->pane;
    control->stacking = 110;
    sulfur_ui_resort(context);
    double first_extent = pane_extent(first, created->horizontal);
    double second_extent = pane_extent(second, created->horizontal);
    if (first_extent + second_extent == 0.0) {
        sulfur_layout_size x = created->horizontal ? a.width : a.height;
        sulfur_layout_size y = created->horizontal ? b.width : b.height;
        if (x.mode == y.mode) {
            first_extent = x.value;
            second_extent = y.value;
        }
    }
    double total = first_extent + second_extent;
    created->initial_ratio = total > 0.0 ? first_extent / total : 0.5;
    created->next = owner->splitters;
    owner->splitters = created;
    *splitter = created;
    dirty(owner);
    return finish(context, SULFUR_STATUS_SUCCESS);
}

void sulfur_ui_splitter_destroy(sulfur_ui_splitter *splitter)
{
    if (splitter == NULL || splitter->binary.control.destroying) {
        return;
    }
    decorations *owner = splitter->owner;
    sulfur_ui_splitter **position = &owner->splitters;
    while (*position != splitter) {
        position = &(*position)->next;
    }
    *position = splitter->next;
    if (owner->context->hovered == &splitter->binary.control) {
        sulfur_window_pane_cursor(owner->pane, splitter->horizontal, false);
    }
    sulfur_ui_control_destroy(&splitter->binary.control);
}

sulfur_ui_control *sulfur_ui_splitter_control(sulfur_ui_splitter *splitter)
{
    return splitter == NULL ? NULL : &splitter->binary.control;
}

sulfur_status sulfur_ui_splitter_resize(sulfur_ui_splitter *splitter, double first_size)
{
    if (splitter == NULL || !valid_size(first_size)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = splitter->owner->context;
    ++context->operation_depth;
    sulfur_status status = resize_split(splitter, first_size, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
    if (status == SULFUR_STATUS_SUCCESS) {
        splitter->collapsed = false;
    }
    return finish(context, status);
}

static sulfur_status collapse_split(sulfur_ui_splitter *splitter, bool first,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_status status = sulfur_pane_resolve_layout(splitter->owner->pane);
    if (status != SULFUR_STATUS_SUCCESS || !splitter_eligible(splitter)) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INVALID_ARGUMENT : status;
    }
    double total = pair_size(splitter);
    if (!splitter->collapsed && total > 0.0) {
        splitter->restore_ratio = pane_extent(splitter->first, splitter->horizontal) / total;
    }
    status = resize_split(splitter, first ? 0.0 : total, source, timestamp);
    if (status == SULFUR_STATUS_SUCCESS) {
        splitter->collapsed = true;
        splitter->collapsed_first = first;
    }
    return status;
}

sulfur_status sulfur_ui_splitter_collapse(sulfur_ui_splitter *splitter, bool first)
{
    if (splitter == NULL || !splitter->config.collapsible) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = splitter->owner->context;
    ++context->operation_depth;
    return finish(context, collapse_split(splitter, first, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U));
}

static sulfur_status ratio_split(sulfur_ui_splitter *splitter, double ratio,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_status status = sulfur_pane_resolve_layout(splitter->owner->pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = resize_split(splitter, pair_size(splitter) * ratio, source, timestamp);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        splitter->collapsed = false;
    }
    return status;
}

sulfur_status sulfur_ui_splitter_restore(sulfur_ui_splitter *splitter)
{
    if (splitter == NULL || !splitter->config.collapsible || !splitter->collapsed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = splitter->owner->context;
    ++context->operation_depth;
    return finish(context, ratio_split(splitter, splitter->restore_ratio, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U));
}

sulfur_status sulfur_ui_splitter_get_state(sulfur_ui_splitter *splitter, sulfur_ui_splitter_state *state)
{
    if (splitter == NULL || state == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_pane_resolve_layout(splitter->owner->pane);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const double first = pane_extent(splitter->first, splitter->horizontal);
    const double second = pane_extent(splitter->second, splitter->horizontal);
    const double total = first + second;
    const double ratio = total > 0.0 ? first / total : 0.0;
    *state = (sulfur_ui_splitter_state){
        .horizontal = splitter->horizontal, .position = first, .first_size = first, .second_size = second,
        .ratio = ratio, .collapsed = splitter->collapsed,
        .first_collapsed = splitter->collapsed && splitter->collapsed_first,
        .second_collapsed = splitter->collapsed && !splitter->collapsed_first,
        .restore_ratio = splitter->collapsed ? splitter->restore_ratio : ratio,
    };
    state->restore_position = state->restore_ratio * total;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_splitter_reset(sulfur_ui_splitter *splitter)
{
    if (splitter == NULL || !splitter->config.resettable) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = splitter->owner->context;
    ++context->operation_depth;
    return finish(context, ratio_split(splitter, splitter->initial_ratio, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U));
}

static sulfur_status interact_splitter(sulfur_ui_control *control,
    const sulfur_ui_interaction *interaction, bool *handled)
{
    sulfur_ui_splitter *splitter = (sulfur_ui_splitter *)control->binary;
    double coordinate = splitter->horizontal ? interaction->x : interaction->y;
    if (interaction->kind == SULFUR_UI_INTERACTION_BEGIN) {
        if (!splitter_eligible(splitter)) {
            return SULFUR_STATUS_SUCCESS;
        }
        splitter->origin = coordinate;
        splitter->start = pane_extent(splitter->first, splitter->horizontal);
        splitter->pending = splitter->start;
        splitter->dragging = true;
        *handled = true;
        sulfur_ui_control_redraw(control);
        return SULFUR_STATUS_SUCCESS;
    }
    if (!splitter->dragging) {
        return SULFUR_STATUS_SUCCESS;
    }
    *handled = true;
    bool move = interaction->kind == SULFUR_UI_INTERACTION_MOVE;
    bool release = interaction->kind == SULFUR_UI_INTERACTION_RELEASE;
    if (!move) {
        splitter->dragging = false;
        sulfur_ui_control_redraw(control);
    }
    if (!splitter_eligible(splitter)) {
        splitter->dragging = false;
        return SULFUR_STATUS_SUCCESS;
    }
    if (move || release) {
        splitter->pending = constrain_split(splitter, splitter->start + coordinate - splitter->origin, pair_size(splitter));
        if (!splitter->config.preview || release) {
            splitter->collapsed = false;
            return resize_split(splitter, splitter->pending, interaction->source, interaction->timestamp);
        }
    }
    sulfur_ui_control_redraw(control);
    return SULFUR_STATUS_SUCCESS;
}

static int adjustment_direction(const sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool vertical)
{
    const sulfur_ui_input_bindings *keys = &control->context->config.bindings;
    if (source == SULFUR_UI_SOURCE_CONTROLLER && event->kind == SULFUR_INPUT_BUTTON_PRESSED) {
        if (code != 0U && (code == keys->controller_selection_previous || code == (vertical ? BTN_DPAD_UP : BTN_DPAD_LEFT))) {
            return -1;
        }
        return code != 0U && (code == keys->controller_selection_next || code == (vertical ? BTN_DPAD_DOWN : BTN_DPAD_RIGHT));
    }
    if (source == SULFUR_UI_SOURCE_KEYBOARD &&
        (event->kind == SULFUR_INPUT_KEY_PRESSED || event->kind == SULFUR_INPUT_KEY_REPEATED)) {
        if (code == (vertical ? keys->up : keys->left)) {
            return -1;
        }
        return code == (vertical ? keys->down : keys->right);
    }
    return 0;
}

static sulfur_status input_splitter(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    sulfur_ui_splitter *splitter = (sulfur_ui_splitter *)control->binary;
    if (!splitter_eligible(splitter)) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_ui_input_bindings *keys = &control->context->config.bindings;
    int direction = adjustment_direction(control, event, source, code, !splitter->horizontal);
    if (direction != 0) {
        *handled = true;
        splitter->collapsed = false;
        return resize_split(splitter, pane_extent(splitter->first, splitter->horizontal) +
            direction * splitter->config.keyboard_step, source, event->monotonic_ns);
    }
    if (source == SULFUR_UI_SOURCE_KEYBOARD && event->kind == SULFUR_INPUT_KEY_PRESSED) {
        if (splitter->config.collapsible && (code == keys->home || code == keys->end)) {
            *handled = true;
            return collapse_split(splitter, code == keys->home, source, event->monotonic_ns);
        }
        if (code == keys->space && (splitter->collapsed || splitter->config.resettable)) {
            *handled = true;
            return ratio_split(splitter, splitter->collapsed ? splitter->restore_ratio : splitter->initial_ratio,
                source, event->monotonic_ns);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void splitter_enter(sulfur_ui_control *control)
{
    sulfur_ui_splitter *splitter = (sulfur_ui_splitter *)control->binary;
    if (splitter_eligible(splitter)) {
        sulfur_window_pane_cursor(splitter->owner->pane, splitter->horizontal, true);
    }
}

static void splitter_left(sulfur_ui_control *control)
{
    sulfur_ui_splitter *splitter = (sulfur_ui_splitter *)control->binary;
    sulfur_window_pane_cursor(splitter->owner->pane, splitter->horizontal, false);
}

static sulfur_status render_splitter(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_splitter *splitter = (sulfur_ui_splitter *)control->binary;
    if (!splitter_eligible(splitter)) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_rect bounds = control->bounds;
    sulfur_ui_visual visual = sulfur_ui_control_visual(control, splitter->dragging, false);
    sulfur_ui_style_values values;
    sulfur_ui_style_resolve(control->context->theme, control->style, &visual, &values);
    sulfur_status status = draw_part(&splitter->binary, SULFUR_UI_ARTWORK_BACKGROUND, &visual,
        bounds, &values, target, scale, 1.0);
    bool drawn;
    sulfur_ui_rect handle = bounds;
    if (splitter->horizontal) {
        handle.y += fmax(0.0, handle.height - 24.0) * 0.5;
        handle.height = fmin(handle.height, 24.0);
    } else {
        handle.x += fmax(0.0, handle.width - 24.0) * 0.5;
        handle.width = fmin(handle.width, 24.0);
    }
    if (status == SULFUR_STATUS_SUCCESS && handle.width > 0.0 && handle.height > 0.0) {
        status = sulfur_ui_artwork_draw(&splitter->binary, SULFUR_UI_ARTWORK_INDICATOR,
            &visual, handle, target, scale, values.opacity, &drawn);
        if (status == SULFUR_STATUS_SUCCESS && !drawn) {
            sulfur_graphics_color color = values.text;
            color.alpha *= (float)(values.opacity * 0.5);
            status = sulfur_graphics_fill_rounded_rect(target, (float)handle.x, (float)handle.y,
                (float)handle.width, (float)handle.height, 2.0f, color);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && splitter->dragging && splitter->config.preview) {
        double delta = splitter->pending - splitter->start;
        sulfur_ui_rect preview = bounds;
        if (splitter->horizontal) {
            preview.x += delta;
        } else {
            preview.y += delta;
        }
        status = sulfur_graphics_fill_rect(target, (float)preview.x, (float)preview.y,
            (float)preview.width, (float)preview.height, values.focus);
    }
    return status == SULFUR_STATUS_SUCCESS ? draw_focus(&splitter->binary, &visual, &values, target, scale) : status;
}

static void splitter_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    const sulfur_ui_splitter *splitter = (const sulfur_ui_splitter *)control->binary;
    info->name = info->name == NULL ? "Pane splitter" : info->name;
    info->vertical = !splitter->horizontal;
    info->has_numeric_value = true;
    info->current_value = pane_extent(splitter->first, splitter->horizontal);
    info->minimum_value = constrain_split(splitter, 0.0, pair_size(splitter));
    info->maximum_value = constrain_split(splitter, pair_size(splitter), pair_size(splitter));
    info->step_size = splitter->config.keyboard_step;
}

static const sulfur_ui_control_ops splitter_ops = {
    .destroy = sulfur_ui_binary_destroy, .release_graphics = sulfur_ui_binary_release_graphics,
    .render = render_splitter, .accessibility = splitter_accessibility,
    .interact = interact_splitter, .input = input_splitter, .pointer_entered = splitter_enter, .pointer_left = splitter_left,
};

typedef struct scrollbar_geometry {
    sulfur_ui_rect track, thumb, decrement, increment;
    double maximum, value, viewport;
} scrollbar_geometry;

static double axis_start(sulfur_ui_rect bounds, bool vertical)
{
    return vertical ? bounds.y : bounds.x;
}

static double axis_length(sulfur_ui_rect bounds, bool vertical)
{
    return vertical ? bounds.height : bounds.width;
}

static sulfur_ui_rect axis_slice(sulfur_ui_rect bounds, bool vertical, double shift, double length)
{
    if (vertical) {
        bounds.y += shift;
        bounds.height = length;
    } else {
        bounds.x += shift;
        bounds.width = length;
    }
    return bounds;
}

static scrollbar_geometry bar_geometry(const sulfur_ui_scrollbar *bar)
{
    sulfur_ui_rect bounds = bar->binary.control.bounds;
    bool vertical = bar->vertical;
    const sulfur_pane *pane = bar->owner->pane;
    scrollbar_geometry g = {
        .maximum = vertical ? pane->scroll.max_y : pane->scroll.max_x,
        .value = vertical ? pane->scroll.y : pane->scroll.x,
        .viewport = vertical ? pane->layout_content.height : pane->layout_content.width,
    };
    double length = axis_length(bounds, vertical);
    double cross = axis_length(bounds, !vertical);
    double button = bar->config.buttons ? fmin(cross, length / 3.0) : 0.0;
    g.decrement = axis_slice(bounds, vertical, 0.0, button);
    g.increment = axis_slice(bounds, vertical, length - button, button);
    double track = fmax(0.0, length - 2.0 * button);
    g.track = axis_slice(bounds, vertical, button, track);
    double extent = vertical ? pane->scroll.content_height : pane->scroll.content_width;
    double thumb = g.maximum <= 0.0 || extent <= 0.0 ? track
        : fmin(track, fmax(bar->config.minimum_thumb, track * g.viewport / extent));
    double offset = g.maximum <= 0.0 ? 0.0 : (track - thumb) * g.value / g.maximum;
    g.thumb = axis_slice(g.track, vertical, offset, thumb);
    double inset = fmin(bar->config.thumb_inset, cross * 0.45);
    g.thumb = axis_slice(g.thumb, !vertical, inset, fmax(0.0, cross - 2.0 * inset));
    return g;
}

static bool valid_scrollbar(const sulfur_ui_scrollbar_configuration *config)
{
    return config != NULL && config->visibility >= SULFUR_UI_SCROLLBAR_AUTO &&
        config->visibility <= SULFUR_UI_SCROLLBAR_HIDDEN && valid_size(config->thickness) &&
        config->thickness > 0.0 && valid_size(config->minimum_thumb) && config->minimum_thumb > 0.0 &&
        valid_size(config->thumb_inset) && valid_size(config->step) && config->step > 0.0;
}

sulfur_status sulfur_ui_scrollbar_create(sulfur_ui_context *context, sulfur_pane *pane,
    bool vertical, const sulfur_ui_scrollbar_configuration *config, sulfur_ui_scrollbar **scrollbar)
{
    if (scrollbar == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *scrollbar = NULL;
    sulfur_ui_scrollbar_configuration values = config == NULL ? (sulfur_ui_scrollbar_configuration){
        .thickness = 13, .minimum_thumb = 20, .thumb_inset = 2, .step = 28,
    } : *config;
    if (!valid_scrollbar(&values)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool existing_layout = pane != NULL && pane->has_layout;
    decorations *owner;
    sulfur_status status = get_decorations(context, pane, &owner);
    if (status != SULFUR_STATUS_SUCCESS || owner->bars[vertical] != NULL) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INVALID_ARGUMENT : status;
    }
    sulfur_ui_scrollbar *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    ++context->operation_depth;
    status = sulfur_ui_binary_init(context, &created->binary, &scrollbar_ops, SULFUR_UI_ROLE_SCROLLBAR,
        (sulfur_ui_indicator){0},
        (1U << SULFUR_UI_ARTWORK_TRACK) | (1U << SULFUR_UI_ARTWORK_THUMB) |
        (1U << SULFUR_UI_ARTWORK_DECREMENT) | (1U << SULFUR_UI_ARTWORK_INCREMENT));
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return finish(context, status);
    }
    created->owner = owner;
    created->vertical = vertical;
    created->config = values;
    sulfur_ui_control *control = &created->binary.control;
    control->layout_parent = pane;
    ++context->layout_control_count;
    control->decoration_host = pane;
    control->decoration_outside_content = true;
    control->visible = false;
    control->stacking = 120;
    sulfur_ui_resort(context);
    sulfur_pane_layout layout = pane->layout;
    layout.overflow = SULFUR_LAYOUT_SCROLL;
    if (!existing_layout) {
        layout.preferred_width = 0.0;
        layout.preferred_height = 0.0;
    }
    status = sulfur_pane_set_layout(pane, &layout);
    if (status != SULFUR_STATUS_SUCCESS) {
        --context->layout_control_count;
        control->layout_parent = NULL;
        sulfur_ui_control_destroy(control);
        return finish(context, status);
    }
    owner->bars[vertical] = created;
    *scrollbar = created;
    dirty(owner);
    return finish(context, SULFUR_STATUS_SUCCESS);
}

void sulfur_ui_scrollbar_destroy(sulfur_ui_scrollbar *scrollbar)
{
    if (scrollbar == NULL || scrollbar->binary.control.destroying) {
        return;
    }
    decorations *owner = scrollbar->owner;
    sulfur_ui_context *context = owner->context;
    ++context->operation_depth;
    owner->bars[scrollbar->vertical] = NULL;
    sulfur_ui_control *control = &scrollbar->binary.control;
    control->layout_parent = NULL;
    --context->layout_control_count;
    dirty(owner);
    sulfur_ui_control_destroy(control);
    (void)finish(context, SULFUR_STATUS_SUCCESS);
}

sulfur_status sulfur_ui_scrollbar_configure(sulfur_ui_scrollbar *scrollbar,
    const sulfur_ui_scrollbar_configuration *config)
{
    if (scrollbar == NULL || !valid_scrollbar(config)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    scrollbar->config = *config;
    dirty(scrollbar->owner);
    sulfur_ui_notify_dirty(scrollbar->owner->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_ui_control *sulfur_ui_scrollbar_control(sulfur_ui_scrollbar *scrollbar)
{
    return scrollbar == NULL ? NULL : &scrollbar->binary.control;
}

sulfur_status sulfur_ui_scrollbar_get_geometry(const sulfur_ui_scrollbar *scrollbar,
    sulfur_ui_rect *track, sulfur_ui_rect *thumb)
{
    if (scrollbar == NULL || (track == NULL && thumb == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_pane_resolve_layout(scrollbar->owner->pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        scrollbar_geometry geometry = bar_geometry(scrollbar);
        if (track != NULL) {
            *track = geometry.track;
        }
        if (thumb != NULL) {
            *thumb = geometry.thumb;
        }
    }
    return status;
}

static sulfur_status scroll_bar(sulfur_ui_scrollbar *bar, double value,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    decorations *owner = bar->owner;
    sulfur_pane *pane = owner->pane;
    owner->scroll_source = source;
    owner->scroll_time = timestamp;
    sulfur_status status = sulfur_pane_set_scroll(pane, bar->vertical ? pane->scroll.x : value,
        bar->vertical ? value : pane->scroll.y);
    owner->scroll_source = SULFUR_UI_SOURCE_PROGRAMMATIC;
    owner->scroll_time = 0U;
    return status;
}

static sulfur_status interact_scrollbar(sulfur_ui_control *control,
    const sulfur_ui_interaction *interaction, bool *handled)
{
    sulfur_ui_scrollbar *bar = (sulfur_ui_scrollbar *)control->binary;
    scrollbar_geometry g = bar_geometry(bar);
    double coordinate = bar->vertical ? interaction->y : interaction->x;
    double start = axis_start(g.track, bar->vertical);
    double thumb = axis_start(g.thumb, bar->vertical);
    double thumb_length = axis_length(g.thumb, bar->vertical);
    double travel = axis_length(g.track, bar->vertical) - thumb_length;
    if (interaction->kind == SULFUR_UI_INTERACTION_BEGIN && g.maximum > 0.0) {
        *handled = true;
        sulfur_ui_control_redraw(control);
        if (coordinate < start) {
            return scroll_bar(bar, g.value - bar->config.step, interaction->source, interaction->timestamp);
        }
        if (coordinate >= start + axis_length(g.track, bar->vertical)) {
            return scroll_bar(bar, g.value + bar->config.step, interaction->source, interaction->timestamp);
        }
        if (coordinate < thumb || coordinate >= thumb + thumb_length) {
            double page = coordinate < thumb ? -g.viewport : g.viewport;
            return scroll_bar(bar, g.value + page, interaction->source, interaction->timestamp);
        }
        if (travel > 0.0) {
            bar->dragging = true;
            bar->grab = coordinate - thumb;
        }
    } else if (interaction->kind == SULFUR_UI_INTERACTION_MOVE && bar->dragging && travel > 0.0) {
        *handled = true;
        double fraction = sulfur_ui_axis_drag_fraction(coordinate, bar->grab, start, travel);
        return scroll_bar(bar, g.maximum * fraction, interaction->source, interaction->timestamp);
    } else if (interaction->kind != SULFUR_UI_INTERACTION_MOVE) {
        bar->dragging = false;
        sulfur_ui_control_redraw(control);
        *handled = true;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status input_scrollbar(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    sulfur_ui_scrollbar *bar = (sulfur_ui_scrollbar *)control->binary;
    scrollbar_geometry g = bar_geometry(bar);
    int direction = adjustment_direction(control, event, source, code, bar->vertical);
    const sulfur_ui_input_bindings *keys = &control->context->config.bindings;
    double value = g.value;
    if (direction != 0) {
        value += direction * bar->config.step;
    } else if (source == SULFUR_UI_SOURCE_KEYBOARD &&
        (event->kind == SULFUR_INPUT_KEY_PRESSED || event->kind == SULFUR_INPUT_KEY_REPEATED)) {
        if (code == keys->home || code == keys->end) {
            value = code == keys->home ? 0.0 : g.maximum;
        } else if (code == keys->page_up || code == keys->page_down) {
            value += code == keys->page_up ? -g.viewport : g.viewport;
        } else {
            return SULFUR_STATUS_SUCCESS;
        }
    } else {
        return SULFUR_STATUS_SUCCESS;
    }
    *handled = true;
    return scroll_bar(bar, value, source, event->monotonic_ns);
}

static sulfur_status draw_scroll_step(sulfur_ui_scrollbar *bar, sulfur_ui_rect button,
    bool forward, const sulfur_ui_visual *visual, const sulfur_ui_style_values *values,
    sulfur_graphics_target *target, double scale)
{
    if (button.width <= 0.0 || button.height <= 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    bool drawn;
    sulfur_status status = sulfur_ui_artwork_draw(&bar->binary,
        forward ? SULFUR_UI_ARTWORK_INCREMENT : SULFUR_UI_ARTWORK_DECREMENT,
        visual, button, target, scale, values->opacity, &drawn);
    if (status != SULFUR_STATUS_SUCCESS || drawn) {
        return status;
    }
    float center_x = (float)(button.x + button.width * 0.5);
    float center_y = (float)(button.y + button.height * 0.5);
    float half = (float)fmin(3.0, fmin(button.width, button.height) * 0.25);
    float direction = forward ? half : -half;
    float x = center_x + (bar->vertical ? 0.0f : direction);
    float y = center_y + (bar->vertical ? direction : 0.0f);
    sulfur_graphics_color color = values->text;
    color.alpha *= (float)values->opacity;
    status = sulfur_graphics_stroke_line(target, x, y,
        center_x + (bar->vertical ? -half : -direction), center_y + (bar->vertical ? -direction : -half), 1.0f, color);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_stroke_line(target, x, y,
            center_x + (bar->vertical ? half : -direction), center_y + (bar->vertical ? -direction : half), 1.0f, color);
    }
    return status;
}

static sulfur_status render_scrollbar(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_scrollbar *bar = (sulfur_ui_scrollbar *)control->binary;
    scrollbar_geometry geometry = bar_geometry(bar);
    sulfur_ui_visual visual = sulfur_ui_control_visual(control, bar->dragging, false);
    sulfur_ui_style_values track, thumb;
    sulfur_ui_style_resolve(control->context->theme, control->style, &visual, &track);
    sulfur_ui_visual selected = visual;
    selected.selected = true;
    sulfur_ui_style_resolve(control->context->theme, control->style, &selected, &thumb);
    if ((control->style->states[SULFUR_UI_VISUAL_SELECTED].fields & SULFUR_UI_STYLE_BACKGROUND) == 0U) {
        thumb.background = track.border;
    }
    sulfur_status status = draw_part(&bar->binary, SULFUR_UI_ARTWORK_BACKGROUND, &visual,
        control->bounds, &track, target, scale, 0.0);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_part(&bar->binary, SULFUR_UI_ARTWORK_TRACK, &visual, geometry.track, &track, target, scale, 0.0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_part(&bar->binary, SULFUR_UI_ARTWORK_THUMB, &visual, geometry.thumb, &thumb, target, scale, 0.0);
    }
    if (status == SULFUR_STATUS_SUCCESS && bar->config.buttons) {
        status = draw_scroll_step(bar, geometry.decrement, false, &visual, &track, target, scale);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_scroll_step(bar, geometry.increment, true, &visual, &track, target, scale);
        }
    }
    return status == SULFUR_STATUS_SUCCESS ? draw_focus(&bar->binary, &visual, &track, target, scale) : status;
}

static void scrollbar_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    const sulfur_ui_scrollbar *bar = (const sulfur_ui_scrollbar *)control->binary;
    scrollbar_geometry g = bar_geometry(bar);
    info->name = info->name == NULL ? (bar->vertical ? "Vertical scrollbar" : "Horizontal scrollbar") : info->name;
    info->vertical = bar->vertical;
    info->has_numeric_value = true;
    info->maximum_value = g.maximum;
    info->current_value = g.value;
    info->step_size = bar->config.step;
}

static const sulfur_ui_control_ops scrollbar_ops = {
    .destroy = sulfur_ui_binary_destroy, .release_graphics = sulfur_ui_binary_release_graphics,
    .render = render_scrollbar, .accessibility = scrollbar_accessibility,
    .interact = interact_scrollbar, .input = input_scrollbar,
};

static double region_extent(sulfur_pane *pane, bool horizontal)
{
    if (pane == NULL) {
        return 0.0;
    }
    if (pane->layout_outer.width > 0.0 && pane->layout_outer.height > 0.0) {
        return horizontal ? pane->layout_outer.width : pane->layout_outer.height;
    }
    double width = 0.0, height = 0.0;
    if (sulfur_pane_measure(pane, &width, &height) != SULFUR_STATUS_SUCCESS) {
        return 0.0;
    }
    double preferred = horizontal ? width : height;
    const sulfur_pane *parent = pane->parent;
    if (parent == NULL) return preferred;
    for (size_t i = 0U; i < parent->child_count; ++i) {
        const sulfur_pane_child *child = &parent->children[i].child;
        if (child->pane == pane) {
            return sulfur_pane_axis_extent((sulfur_pane_axis_dimension){
                .size = horizontal ? child->item.width : child->item.height, .preferred = preferred,
                .minimum = horizontal ? pane->layout.min_width : pane->layout.min_height,
                .maximum = horizontal ? pane->layout.max_width : pane->layout.max_height,
            }, horizontal ? parent->layout_content.width : parent->layout_content.height, true);
        }
    }
    return preferred;
}

static void reveal_regions(sulfur_ui_control *control, double progress)
{
    sulfur_ui_collapsible *area = (sulfur_ui_collapsible *)control->binary;
    sulfur_pane_set_reveal_extent(area->content, area->horizontal,
        progress >= 1.0 ? -1.0 : progress * area->content_extent);
    if (area->footer != NULL) {
        sulfur_pane_set_reveal_extent(area->footer, area->horizontal,
            progress >= 1.0 ? -1.0 : progress * area->footer_extent);
    }
    sulfur_ui_context *context = control->context;
    if (context->capture != NULL && !sulfur_ui_control_visible(context->capture)) {
        (void)sulfur_ui_control_cancel(context->capture, 0U);
    }
    if (context->focused != NULL && !sulfur_ui_control_visible(context->focused)) {
        (void)sulfur_ui_focus_control(context, sulfur_ui_control_visible(control) ? control : NULL, true);
    }
}

static sulfur_status set_area(sulfur_ui_collapsible *area, bool expanded,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    if (!sulfur_ui_expansion_set(&area->expanded, expanded)) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (area->transition.control == NULL && (area->transition.to > 0.0 || area->content_extent == 0.0)) {
        area->content_extent = region_extent(area->content, area->horizontal);
        area->footer_extent = region_extent(area->footer, area->horizontal);
    }
    sulfur_ui_control *control = &area->binary.control;
    sulfur_status status = sulfur_ui_transition_start(control, &area->transition, expanded ? 1.0 : 0.0, area->duration);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_ui_transition_stop(&area->transition);
    }
    reveal_regions(control, sulfur_ui_transition_value(&area->transition));
    dirty(area->owner);
    sulfur_status sent = enqueue(area->owner, (sulfur_ui_pane_event){
        .kind = expanded ? SULFUR_UI_PANE_EXPANDED : SULFUR_UI_PANE_COLLAPSED,
        .source = source, .monotonic_ns = timestamp, .control_id = control->id,
        .first_pane_id = sulfur_pane_id(area->content), .second_pane_id = sulfur_pane_id(area->footer),
    });
    return status == SULFUR_STATUS_SUCCESS ? sent : status;
}

static sulfur_status accordion_select(void *user, sulfur_ui_control *previous, sulfur_ui_control *selected,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_accordion *accordion = user;
    sulfur_ui_context *context = accordion->owner->context;
    ++context->operation_depth;
    sulfur_ui_collapsible *old = previous == NULL ? NULL : (sulfur_ui_collapsible *)previous->binary;
    sulfur_ui_collapsible *next = selected == NULL ? NULL : (sulfur_ui_collapsible *)selected->binary;
    sulfur_status status = old == NULL || previous->destroying || old->accordion != accordion
        ? SULFUR_STATUS_SUCCESS : set_area(old, false, source, timestamp);
    if (next != NULL) {
        sulfur_status opened = set_area(next, true, source, timestamp);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = opened;
        }
    }
    return finish(context, status);
}

static sulfur_status request_area(sulfur_ui_collapsible *area, bool expanded,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_accordion *accordion = area->accordion;
    if (accordion == NULL || accordion->selection == NULL || area->expanded == expanded) {
        return set_area(area, expanded, source, timestamp);
    }
    if (expanded) {
        return sulfur_ui_selection_activate(&area->binary.control, source, timestamp, true);
    }
    return sulfur_ui_selection_clear(accordion->selection, source, timestamp, true);
}

static sulfur_status activate_disclosure(sulfur_ui_control *control, sulfur_ui_activation_source source,
    uint64_t timestamp)
{
    sulfur_ui_collapsible *area = (sulfur_ui_collapsible *)control->binary;
    if (area->expanded && area->accordion != NULL &&
        area->accordion->policy == SULFUR_UI_ACCORDION_REQUIRED_EXCLUSIVE) {
        return SULFUR_STATUS_SUCCESS;
    }
    return request_area(area, !area->expanded, source, timestamp);
}

static sulfur_status draw_area_indicator(sulfur_ui_binary *binary, sulfur_ui_rect bounds,
    const sulfur_ui_visual *visual, const sulfur_ui_style_values *style, sulfur_graphics_target *target, double scale)
{
    const sulfur_ui_collapsible *area = (const sulfur_ui_collapsible *)binary;
    if (area->hide_indicator || bounds.width <= 0.0 || bounds.height <= 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    bool drawn;
    sulfur_status status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_INDICATOR, visual, bounds,
        target, scale, style->opacity, &drawn);
    if (status == SULFUR_STATUS_SUCCESS && !drawn) {
        sulfur_graphics_color color = style->text;
        color.alpha *= (float)style->opacity;
        status = sulfur_ui_draw_disclosure(target, bounds, sulfur_ui_transition_value(&area->transition), color);
    }
    return status;
}

static sulfur_status render_disclosure(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_collapsible *area = (sulfur_ui_collapsible *)control->binary;
    return sulfur_ui_binary_render(control, target, scale, area->expanded, draw_area_indicator);
}

static void disclosure_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    const sulfur_ui_collapsible *area = (const sulfur_ui_collapsible *)control->binary;
    info->name = info->name == NULL
        ? (control->content->text == NULL ? "Disclosure" : control->content->text) : info->name;
    info->description = info->description == NULL
        ? (area->expanded ? "Expanded" : "Collapsed") : info->description;
    info->selected = area->expanded;
}

static const sulfur_ui_control_ops disclosure_ops = {
    .destroy = sulfur_ui_binary_destroy, .release_graphics = sulfur_ui_binary_release_graphics,
    .measure = sulfur_ui_binary_measure, .render = render_disclosure, .accessibility = disclosure_accessibility,
    .interact = sulfur_ui_binary_interact, .input = sulfur_ui_press_input, .activate = activate_disclosure,
};

static sulfur_status create_collapsible(sulfur_ui_context *context, sulfur_pane *pane, sulfur_pane *header,
    sulfur_pane *content, sulfur_pane *footer, const sulfur_ui_collapsible_configuration *config, sulfur_ui_collapsible **area)
{
    if (area == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *area = NULL;
    if (pane == NULL || header == NULL || content == NULL || header == content || footer == header ||
        footer == content || header->parent != pane || content->parent != pane ||
        (footer != NULL && footer->parent != pane)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    decorations *owner;
    sulfur_status status = get_decorations(context, pane, &owner);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (sulfur_ui_collapsible *entry = owner->areas; entry != NULL; entry = entry->next) {
        if (entry->content == content || entry->footer == content ||
            (footer != NULL && (entry->content == footer || entry->footer == footer))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const sulfur_ui_collapsible_configuration options = config == NULL
        ? (sulfur_ui_collapsible_configuration){.expanded = true, .label = "Details"} : *config;
    sulfur_ui_collapsible *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    ++context->operation_depth;
    status = sulfur_ui_binary_init(context, &created->binary, &disclosure_ops, SULFUR_UI_ROLE_DISCLOSURE,
        options.hide_indicator ? (sulfur_ui_indicator){0} :
            (sulfur_ui_indicator){.width = 14.0, .height = 14.0, .gap = 6.0},
        1U << SULFUR_UI_ARTWORK_INDICATOR);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return finish(context, status);
    }
    sulfur_ui_control *control = &created->binary.control;
    status = sulfur_ui_control_set_text(control, options.label);
    const sulfur_svg *icons[] = {options.collapsed_icon, options.expanded_icon};
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < 2U; ++i) {
        if (icons[i] != NULL) {
            status = sulfur_ui_control_set_skin_svg(control, &(sulfur_ui_artwork){
                .layer = SULFUR_UI_ARTWORK_INDICATOR, .selected = i != 0U,
                .sizing = SULFUR_UI_SKIN_CONTAIN,
            }, icons[i]);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_control(header, control, 0U, &(sulfur_layout_item){0});
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_ui_control_destroy(control);
        return finish(context, status);
    }
    created->owner = owner;
    created->header = header;
    created->content = content;
    created->footer = footer;
    created->expanded = options.expanded;
    created->horizontal = options.horizontal;
    created->duration = options.transition_ns;
    created->hide_indicator = options.hide_indicator;
    created->transition.to = options.expanded ? 1.0 : 0.0;
    created->transition.update = reveal_regions;
    created->next = owner->areas;
    owner->areas = created;
    reveal_regions(control, created->transition.to);
    dirty(owner);
    *area = created;
    return finish(context, SULFUR_STATUS_SUCCESS);
}

sulfur_status sulfur_ui_collapsible_create(sulfur_ui_context *context, sulfur_pane *pane,
    sulfur_pane *header, sulfur_pane *content, const sulfur_ui_collapsible_configuration *config,
    sulfur_ui_collapsible **area)
{
    return create_collapsible(context, pane, header, content, NULL, config, area);
}

sulfur_status sulfur_ui_card_make_collapsible(sulfur_ui_context *context, sulfur_pane *card,
    sulfur_pane *header, sulfur_pane *body, sulfur_pane *footer, const sulfur_ui_collapsible_configuration *config,
    sulfur_ui_collapsible **area)
{
    sulfur_ui_collapsible_configuration options = config == NULL
        ? (sulfur_ui_collapsible_configuration){.expanded = true, .label = "Details"} : *config;
    options.horizontal = false;
    return create_collapsible(context, card, header, body, footer, &options, area);
}

void sulfur_ui_collapsible_destroy(sulfur_ui_collapsible *area)
{
    if (area == NULL || area->binary.control.destroying) {
        return;
    }
    decorations *owner = area->owner;
    sulfur_ui_context *context = owner->context;
    ++context->operation_depth;
    sulfur_ui_collapsible **slot = &owner->areas;
    while (*slot != area) {
        slot = &(*slot)->next;
    }
    *slot = area->next;
    if (area->accordion != NULL) {
        (void)sulfur_ui_accordion_remove(area->accordion, area);
    }
    sulfur_ui_transition_stop(&area->transition);
    sulfur_pane_set_reveal_extent(area->content, area->horizontal, -1.0);
    if (area->footer != NULL) {
        sulfur_pane_set_reveal_extent(area->footer, area->horizontal, -1.0);
    }
    sulfur_ui_control_destroy(&area->binary.control);
    dirty(owner);
    (void)finish(context, SULFUR_STATUS_SUCCESS);
}

bool sulfur_ui_collapsible_is_expanded(const sulfur_ui_collapsible *area)
{
    return area != NULL && area->expanded;
}

sulfur_status sulfur_ui_collapsible_set_expanded(sulfur_ui_collapsible *area, bool expanded)
{
    if (area == NULL || area->binary.control.destroying) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = area->owner->context;
    ++context->operation_depth;
    sulfur_status status = request_area(area, expanded, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
    return finish(context, status);
}

sulfur_ui_control *sulfur_ui_collapsible_control(sulfur_ui_collapsible *area)
{
    return area == NULL ? NULL : &area->binary.control;
}

sulfur_status sulfur_ui_accordion_create(sulfur_ui_context *context, sulfur_pane *pane, bool horizontal,
    sulfur_ui_accordion_policy policy, sulfur_ui_accordion **accordion)
{
    if (accordion == NULL || policy < SULFUR_UI_ACCORDION_INDEPENDENT ||
        policy > SULFUR_UI_ACCORDION_REQUIRED_EXCLUSIVE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *accordion = NULL;
    decorations *owner;
    sulfur_status status = get_decorations(context, pane, &owner);
    if (status != SULFUR_STATUS_SUCCESS || owner->accordion != NULL) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INVALID_ARGUMENT : status;
    }
    sulfur_ui_accordion *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->owner = owner;
    created->policy = policy;
    sulfur_pane_layout layout = pane->layout;
    layout.mode = horizontal ? SULFUR_PANE_LAYOUT_ROW : SULFUR_PANE_LAYOUT_COLUMN;
    if (policy >= SULFUR_UI_ACCORDION_EXCLUSIVE) {
        status = sulfur_ui_selection_group_create(context, &created->selection);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_ui_selection_set_callback(created->selection, accordion_select, created);
            status = sulfur_ui_selection_group_set_navigation(created->selection,
                horizontal ? SULFUR_UI_SELECTION_ARROWS_HORIZONTAL : SULFUR_UI_SELECTION_ARROWS_VERTICAL, true);
        }
        if (status == SULFUR_STATUS_SUCCESS && policy == SULFUR_UI_ACCORDION_EXCLUSIVE) {
            status = sulfur_ui_selection_group_set_policy(created->selection, SULFUR_UI_SELECTION_OPTIONAL);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_layout(pane, &layout);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_ui_selection_group_destroy(created->selection);
        free(created);
        return status;
    }
    owner->accordion = created;
    *accordion = created;
    dirty(owner);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_accordion_destroy(sulfur_ui_accordion *accordion)
{
    if (accordion == NULL) {
        return;
    }
    while (accordion->members != NULL) {
        sulfur_ui_collapsible *area = accordion->members;
        accordion->members = area->group_next;
        area->accordion = NULL;
        area->group_next = NULL;
    }
    accordion->owner->accordion = NULL;
    sulfur_ui_selection_group_destroy(accordion->selection);
    free(accordion);
}

sulfur_status sulfur_ui_accordion_add(sulfur_ui_accordion *accordion, sulfur_ui_collapsible *area)
{
    if (accordion == NULL || area == NULL || area->accordion != NULL ||
        accordion->owner->context != area->owner->context || area->owner->pane->parent != accordion->owner->pane) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = accordion->owner->context;
    ++context->operation_depth;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (accordion->selection != NULL) {
        status = sulfur_ui_selection_group_add(accordion->selection, &area->binary.control);
        if (!sulfur_ui_selection_contains(&area->binary.control) && area->binary.control.selection_group != NULL &&
            area->expanded) {
            sulfur_status changed = sulfur_ui_selection_group_selected(accordion->selection) == 0U
                ? sulfur_ui_selection_activate(&area->binary.control, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U, true)
                : set_area(area, false, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = changed;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS || area->binary.control.selection_group != NULL) {
        sulfur_ui_collapsible **slot = &accordion->members;
        while (*slot != NULL) {
            slot = &(*slot)->group_next;
        }
        *slot = area;
        area->accordion = accordion;
    }
    return finish(context, status);
}

sulfur_status sulfur_ui_accordion_remove(sulfur_ui_accordion *accordion, sulfur_ui_collapsible *area)
{
    if (accordion == NULL || area == NULL || area->accordion != accordion) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_collapsible **slot = &accordion->members;
    while (*slot != area) {
        slot = &(*slot)->group_next;
    }
    *slot = area->group_next;
    area->accordion = NULL;
    area->group_next = NULL;
    return accordion->selection == NULL ? SULFUR_STATUS_SUCCESS :
        sulfur_ui_selection_group_remove(accordion->selection, area->binary.control.id);
}

static void decoration_child_removed(void *data, const sulfur_pane_child *child)
{
    decorations *owner = data;
    sulfur_ui_context *context = owner->context;
    ++context->operation_depth;
    sulfur_ui_collapsible *area = owner->areas;
    while (area != NULL) {
        sulfur_ui_collapsible *next = area->next;
        if (child->pane != NULL && (child->pane == area->header || child->pane == area->content ||
            child->pane == area->footer)) {
            sulfur_ui_collapsible_destroy(area);
        }
        area = next;
    }
    if (child->pane != NULL && owner->accordion != NULL) {
        sulfur_ui_collapsible *member = owner->accordion->members;
        while (member != NULL) {
            sulfur_ui_collapsible *next = member->group_next;
            if (member->owner->pane == child->pane) {
                (void)sulfur_ui_accordion_remove(owner->accordion, member);
            }
            member = next;
        }
    }
    if (child->pane != NULL && owner->tabs != NULL) {
        sulfur_ui_tabs *tabs = owner->tabs;
        size_t index = tab_index(tabs, sulfur_pane_id(child->pane));
        if (index < tabs->strip->child_count) {
            (void)remove_tab(tabs, tab_at(tabs, index), false);
        }
    }
    sulfur_ui_splitter *splitter = owner->splitters;
    while (splitter != NULL) {
        sulfur_ui_splitter *next = splitter->next;
        if ((child->pane != NULL && (splitter->first == child->pane || splitter->second == child->pane)) ||
            child->control == &splitter->binary.control) {
            sulfur_ui_splitter_destroy(splitter);
        }
        splitter = next;
    }
    --context->operation_depth;
}

static bool decoration_allows_parent(void *data, const sulfur_pane *parent)
{
    const decorations *owner = data;
    const sulfur_ui_modal *modal = sulfur_ui_pane_modal(parent);
    return modal == NULL || modal->context == owner->context;
}

static void decoration_child_order_changed(void *data)
{
    decorations *owner = data;
    ++owner->context->operation_depth;
    sulfur_ui_splitter *splitter = owner->splitters;
    while (splitter != NULL) {
        sulfur_ui_splitter *next = splitter->next;
        if (!adjacent(splitter, true, NULL)) {
            sulfur_ui_splitter_destroy(splitter);
        }
        splitter = next;
    }
    --owner->context->operation_depth;
}

static void decoration_location_changed(void *data)
{
    decorations *owner = data;
    if (owner->tabs != NULL) {
        sulfur_ui_selection_rebase(owner->tabs->group, sulfur_ui_pane_modal(owner->pane));
    }
    sulfur_ui_mark_dirty(owner->context);
}

static void decoration_changed(void *data, bool notify)
{
    sulfur_ui_pane_changed(((decorations *)data)->context, notify);
}

static void destroy_decorations(void *data)
{
    decorations *owner = data;
    sulfur_ui_context *context = owner->context;
    ++context->operation_depth;
    sulfur_pane_attach_decoration(owner->pane, NULL, NULL);
    sulfur_ui_accordion_destroy(owner->accordion);
    while (owner->areas != NULL) {
        sulfur_ui_collapsible_destroy(owner->areas);
    }
    sulfur_ui_tabs_destroy(owner->tabs);
    while (owner->splitters != NULL) {
        sulfur_ui_splitter_destroy(owner->splitters);
    }
    sulfur_ui_scrollbar_destroy(owner->bars[0]);
    sulfur_ui_scrollbar_destroy(owner->bars[1]);
    decorations **slot = &context->pane_decorations;
    while (*slot != owner) {
        slot = &(*slot)->next;
    }
    *slot = owner->next;
    free(owner);
    --context->operation_depth;
}

void sulfur_ui_pane_decorations_destroy(sulfur_ui_context *context)
{
    while (context->pane_decorations != NULL) {
        destroy_decorations(context->pane_decorations);
    }
    sulfur_ui_notify_dirty(context);
}

static sulfur_status render_decorations(void *data, sulfur_graphics_target *target, double scale,
    double offset_x, double offset_y)
{
    decorations *owner = data;
    sulfur_ui_context *context = owner->context;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < context->control_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_control *control = context->controls[i];
        if (control->decoration_host == owner->pane) {
            status = sulfur_ui_render_control_offset(control, target, scale, offset_x, offset_y);
        }
    }
    return status;
}

static sulfur_status render_card_skin(void *data, sulfur_graphics_target *target, sulfur_layout_rect bounds)
{
    const decorations *owner = data;
    return owner->card_skin == NULL ? SULFUR_STATUS_SUCCESS : sulfur_graphics_draw_svg(target, owner->card_skin,
        NULL, (float)bounds.x, (float)bounds.y, (float)bounds.width, (float)bounds.height);
}

static bool card_skin_replaces_appearance(void *data)
{
    const decorations *owner = data;
    return owner->card_skin != NULL;
}

static const sulfur_pane_decoration_ops decoration_ops = {
    .insets = occupied_insets, .arrange = arrange_decorations,
    .child_removed = decoration_child_removed, .child_order_changed = decoration_child_order_changed,
    .allows_parent = decoration_allows_parent,
    .location_changed = decoration_location_changed, .changed = decoration_changed, .destroy = destroy_decorations,
    .replaces_appearance = card_skin_replaces_appearance,
    .render_background = render_card_skin, .render = render_decorations,
};

#include "ui/ui_internal.h"

#include <stdlib.h>
#include <string.h>

struct sulfur_ui_selection_group {
    sulfur_ui_context *context;
    sulfur_ui_selection_group *next;
    sulfur_ui_control **members;
    sulfur_ui_control *selected;
    size_t count;
    size_t capacity;
    uint64_t id;
    uint64_t modal_id;
    sulfur_ui_selection_policy policy;
    sulfur_ui_selection_arrows arrows;
    bool wrap;
    sulfur_ui_selection_changed_fn changed;
    void *changed_user;
};

const sulfur_event_type sulfur_ui_selection_event_type = {
    .size = sizeof(sulfur_ui_selection_event),
};

static size_t member_index(const sulfur_ui_selection_group *group, uint64_t id)
{
    for (size_t i = 0U; i < group->count; ++i) {
        if (group->members[i]->id == id) {
            return i;
        }
    }
    return group->count;
}

static sulfur_status commit(sulfur_ui_selection_group *group, sulfur_ui_control *selected,
    sulfur_ui_activation_source source, uint64_t timestamp, bool notify)
{
    sulfur_ui_control *previous = group->selected;
    if (previous == selected) {
        return SULFUR_STATUS_SUCCESS;
    }
    group->selected = selected;
    if (previous != NULL) {
        sulfur_ui_control_redraw(previous);
    }
    if (selected != NULL) {
        sulfur_ui_control_redraw(selected);
    }
    if (group->changed != NULL) {
        return group->changed(group->changed_user, previous, selected, source, timestamp);
    }
    if (!notify) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_ui_selection_event event = {
        .context_id = group->context->config.context_id,
        .group_id = group->id,
        .previous_member_id = sulfur_ui_control_id(previous),
        .selected_member_id = sulfur_ui_control_id(selected),
        .source = source,
        .monotonic_ns = timestamp == 0U ? sulfur_ui_monotonic_ns() : timestamp,
    };
    return sulfur_event_enqueue(group->context->config.events, &sulfur_ui_selection_event_type, &event);
}

static sulfur_ui_control *replacement(const sulfur_ui_selection_group *group, size_t start)
{
    if (group->count == 0U) {
        return NULL;
    }
    size_t index = start < group->count ? start : 0U;
    sulfur_ui_control *fallback = group->members[index];
    for (size_t i = 0U; i < group->count; ++i) {
        sulfur_ui_control *member = group->members[index];
        if (member->enabled && sulfur_ui_control_visible(member)) {
            return member;
        }
        if (++index == group->count) {
            index = 0U;
        }
    }
    return fallback;
}

static sulfur_status remove_member(sulfur_ui_selection_group *group, size_t index)
{
    sulfur_ui_control *member = group->members[index];
    --group->count;
    memmove(&group->members[index], &group->members[index + 1U],
        (group->count - index) * sizeof(*group->members));
    member->selection_group = NULL;
    if (member != group->selected) {
        return SULFUR_STATUS_SUCCESS;
    }
    return commit(group, group->policy == SULFUR_UI_SELECTION_REQUIRED
        ? replacement(group, index) : NULL, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U, true);
}

sulfur_status sulfur_ui_selection_group_create(sulfur_ui_context *context,
    sulfur_ui_selection_group **group)
{
    if (group == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *group = NULL;
    if (context == NULL || context->next_group_id == UINT64_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_selection_group *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->id = context->next_group_id++;
    created->arrows = SULFUR_UI_SELECTION_ARROWS_BOTH;
    created->wrap = true;
    created->next = context->selection_groups;
    context->selection_groups = created;
    *group = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_selection_group_destroy(sulfur_ui_selection_group *group)
{
    if (group == NULL) {
        return;
    }
    sulfur_ui_context *context = group->context;
    sulfur_ui_selection_group **link = &context->selection_groups;
    while (*link != group) {
        link = &(*link)->next;
    }
    *link = group->next;
    for (size_t i = 0U; i < group->count; ++i) {
        group->members[i]->selection_group = NULL;
    }
    if (group->selected != NULL) {
        sulfur_ui_control_redraw(group->selected);
    }
    free(group->members);
    free(group);
    sulfur_ui_notify_dirty(context);
}

void sulfur_ui_selection_context_destroy(sulfur_ui_context *context)
{
    while (context->selection_groups != NULL) {
        sulfur_ui_selection_group_destroy(context->selection_groups);
    }
}

uint64_t sulfur_ui_selection_group_id(const sulfur_ui_selection_group *group)
{
    return group == NULL ? 0U : group->id;
}

size_t sulfur_ui_selection_group_count(const sulfur_ui_selection_group *group)
{
    return group == NULL ? 0U : group->count;
}

sulfur_status sulfur_ui_selection_group_member(const sulfur_ui_selection_group *group,
    size_t index, uint64_t *member_id)
{
    if (group == NULL || index >= group->count || member_id == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *member_id = group->members[index]->id;
    return SULFUR_STATUS_SUCCESS;
}

uint64_t sulfur_ui_selection_group_selected(const sulfur_ui_selection_group *group)
{
    return group == NULL ? 0U : sulfur_ui_control_id(group->selected);
}

sulfur_status sulfur_ui_selection_group_select(sulfur_ui_selection_group *group,
    uint64_t member_id, bool notify)
{
    if (group == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t index = member_index(group, member_id);
    if (index == group->count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = commit(group, group->members[index], SULFUR_UI_SOURCE_PROGRAMMATIC, 0U, notify);
    sulfur_ui_notify_dirty(group->context);
    return status;
}

sulfur_status sulfur_ui_selection_group_clear(sulfur_ui_selection_group *group, bool notify)
{
    return sulfur_ui_selection_clear(group, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U, notify);
}

sulfur_status sulfur_ui_selection_clear(sulfur_ui_selection_group *group,
    sulfur_ui_activation_source source, uint64_t timestamp, bool notify)
{
    if (group == NULL || (group->policy == SULFUR_UI_SELECTION_REQUIRED && group->count != 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = commit(group, NULL, source, timestamp, notify);
    sulfur_ui_notify_dirty(group->context);
    return status;
}

sulfur_status sulfur_ui_selection_group_set_policy(sulfur_ui_selection_group *group,
    sulfur_ui_selection_policy policy)
{
    if (group == NULL || (policy != SULFUR_UI_SELECTION_REQUIRED && policy != SULFUR_UI_SELECTION_OPTIONAL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    group->policy = policy;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (policy == SULFUR_UI_SELECTION_REQUIRED && group->selected == NULL) {
        status = commit(group, replacement(group, 0U), SULFUR_UI_SOURCE_PROGRAMMATIC, 0U, true);
    }
    sulfur_ui_notify_dirty(group->context);
    return status;
}

sulfur_status sulfur_ui_selection_group_set_navigation(sulfur_ui_selection_group *group,
    sulfur_ui_selection_arrows arrows, bool wrap)
{
    if (group == NULL || arrows < SULFUR_UI_SELECTION_ARROWS_NONE ||
        arrows > SULFUR_UI_SELECTION_ARROWS_BOTH) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    group->arrows = arrows;
    group->wrap = wrap;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_ui_selection_scope_allows(const sulfur_ui_control *control, const sulfur_ui_modal *modal)
{
    const sulfur_ui_selection_group *group = control->selection_group;
    return (modal == NULL || modal->context == control->context) &&
        (group == NULL || group->count == 1U || group->modal_id == sulfur_ui_modal_id(modal));
}

void sulfur_ui_selection_unlink(sulfur_ui_control *control)
{
    sulfur_ui_selection_group *group = control->selection_group;
    if (group != NULL) {
        sulfur_status status = remove_member(group, member_index(group, control->id));
        if (status != SULFUR_STATUS_SUCCESS) {
            control->context->last_error = status;
        }
    }
}

void sulfur_ui_control_location_changed(sulfur_ui_control *control)
{
    sulfur_ui_selection_group *group = control->selection_group;
    if (group != NULL) {
        sulfur_ui_modal *modal = sulfur_ui_control_modal(control);
        if (!sulfur_ui_selection_scope_allows(control, modal)) {
            sulfur_ui_selection_unlink(control);
        } else {
            group->modal_id = sulfur_ui_modal_id(modal);
        }
    }
    sulfur_ui_context *context = control->context;
    if (control->ops->hidden != NULL && !sulfur_ui_control_visible(control)) {
        ++context->operation_depth;
        control->ops->hidden(control);
        --context->operation_depth;
    }
    sulfur_ui_mark_dirty(context);
}

sulfur_status sulfur_ui_selection_assign(sulfur_ui_control *control, sulfur_ui_selection_group *group)
{
    if (control == NULL || control->destroying ||
        (group != NULL && group->context != control->context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_selection_group *previous = control->selection_group;
    if (group == previous) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint64_t modal_id = sulfur_ui_modal_id(sulfur_ui_control_modal(control));
    if (group != NULL) {
        if (group->count != 0U && group->modal_id != modal_id) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (group->count == group->capacity) {
            size_t capacity = group->capacity == 0U ? 8U : group->capacity * 2U;
            if (capacity < group->capacity || capacity > SIZE_MAX / sizeof(*group->members)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            sulfur_ui_control **members = realloc(group->members, capacity * sizeof(*members));
            if (members == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            group->members = members;
            group->capacity = capacity;
        }
    }
    sulfur_status status = previous == NULL ? SULFUR_STATUS_SUCCESS
        : remove_member(previous, member_index(previous, control->id));
    if (group != NULL) {
        if (control->standalone_selected) {
            control->standalone_selected = false;
            sulfur_ui_control_redraw(control);
        }
        group->modal_id = modal_id;
        group->members[group->count++] = control;
        control->selection_group = group;
        if (group->policy == SULFUR_UI_SELECTION_REQUIRED && group->selected == NULL) {
            sulfur_status queued = commit(group, control, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U, true);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = queued;
            }
        }
    }
    sulfur_ui_notify_dirty(control->context);
    return status;
}

sulfur_status sulfur_ui_selection_group_add(sulfur_ui_selection_group *group, sulfur_ui_control *member)
{
    if (group == NULL || member == NULL ||
        (member->selection_group != NULL && member->selection_group != group)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_selection_assign(member, group);
}

sulfur_status sulfur_ui_selection_group_remove(sulfur_ui_selection_group *group, uint64_t member_id)
{
    if (group == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t index = member_index(group, member_id);
    if (index == group->count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = remove_member(group, index);
    sulfur_ui_notify_dirty(group->context);
    return status;
}

bool sulfur_ui_selection_contains(const sulfur_ui_control *control)
{
    return control->selection_group == NULL ? control->standalone_selected
        : control->selection_group->selected == control;
}

size_t sulfur_ui_selection_position(const sulfur_ui_control *control)
{
    return control->selection_group == NULL ? 0U : member_index(control->selection_group, control->id) + 1U;
}

sulfur_status sulfur_ui_selection_activate(sulfur_ui_control *control,
    sulfur_ui_activation_source source, uint64_t timestamp, bool notify)
{
    if (control->selection_group == NULL) {
        if (!control->standalone_selected) {
            control->standalone_selected = true;
            sulfur_ui_control_redraw(control);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    return commit(control->selection_group, control, source, timestamp, notify);
}

const sulfur_ui_control *sulfur_ui_selection_tab_anchor(const sulfur_ui_control *control)
{
    return control->selection_group == NULL ? control : control->selection_group->members[0];
}

sulfur_ui_control *sulfur_ui_selection_tab_target(const sulfur_ui_control *control)
{
    const sulfur_ui_selection_group *group = control->selection_group;
    if (group == NULL) {
        return NULL;
    }
    if (group->selected != NULL && sulfur_ui_can_focus(group->context, group->selected)) {
        return group->selected;
    }
    for (size_t i = 0U; i < group->count; ++i) {
        if (sulfur_ui_can_focus(group->context, group->members[i])) {
            return group->members[i];
        }
    }
    return NULL;
}

sulfur_status sulfur_ui_selection_input(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    sulfur_ui_selection_group *group = control->selection_group;
    if (group == NULL || group->arrows == SULFUR_UI_SELECTION_ARROWS_NONE) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_ui_input_bindings *bindings = &control->context->config.bindings;
    bool backwards = false;
    if (source == SULFUR_UI_SOURCE_CONTROLLER) {
        if (event->kind != SULFUR_INPUT_BUTTON_PRESSED || code == 0U ||
            (code != bindings->controller_selection_next && code != bindings->controller_selection_previous)) {
            return SULFUR_STATUS_SUCCESS;
        }
        backwards = code == bindings->controller_selection_previous;
    } else {
        bool horizontal = (group->arrows & SULFUR_UI_SELECTION_ARROWS_HORIZONTAL) != 0 &&
            (code == bindings->left || code == bindings->right);
        bool vertical = (group->arrows & SULFUR_UI_SELECTION_ARROWS_VERTICAL) != 0 &&
            (code == bindings->up || code == bindings->down);
        if (source != SULFUR_UI_SOURCE_KEYBOARD || (!horizontal && !vertical) ||
            (event->kind != SULFUR_INPUT_KEY_PRESSED && event->kind != SULFUR_INPUT_KEY_REPEATED)) {
            return SULFUR_STATUS_SUCCESS;
        }
        backwards = code == bindings->left || code == bindings->up;
    }
    *handled = true;
    size_t index = member_index(group, control->id);
    for (size_t step = 1U; step < group->count; ++step) {
        bool edge = backwards ? index == 0U : index + 1U == group->count;
        if (edge && !group->wrap) {
            break;
        }
        index = backwards ? (edge ? group->count - 1U : index - 1U) : (edge ? 0U : index + 1U);
        sulfur_ui_control *next = group->members[index];
        if (sulfur_ui_can_focus(group->context, next)) {
            sulfur_status status = sulfur_ui_focus_control(group->context, next, true);
            sulfur_status changed = commit(group, next, source, event->monotonic_ns, true);
            return status == SULFUR_STATUS_SUCCESS ? changed : status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}


void sulfur_ui_selection_set_callback(sulfur_ui_selection_group *group,
    sulfur_ui_selection_changed_fn callback, void *user)
{
    group->changed = callback;
    group->changed_user = user;
}

void sulfur_ui_selection_rebase(sulfur_ui_selection_group *group, const sulfur_ui_modal *modal)
{
    group->modal_id = sulfur_ui_modal_id(modal);
}

void sulfur_ui_selection_move(sulfur_ui_selection_group *group, uint64_t id, size_t position)
{
    size_t previous = member_index(group, id);
    if (previous == position || previous >= group->count || position >= group->count) {
        return;
    }
    sulfur_ui_control *member = group->members[previous];
    if (previous < position) {
        memmove(&group->members[previous], &group->members[previous + 1U],
            (position - previous) * sizeof(*group->members));
    } else {
        memmove(&group->members[position + 1U], &group->members[position],
            (previous - position) * sizeof(*group->members));
    }
    group->members[position] = member;
}

static size_t id_position(const sulfur_ui_selected_ids *selection, uint64_t id)
{
    size_t first = 0, end = selection->count;
    while (first < end) {
        size_t middle = first + (end - first) / 2U;
        if (selection->ids[middle] < id) {
            first = middle + 1U;
        } else {
            end = middle;
        }
    }
    return first;
}

bool sulfur_ui_selection_ids_contains(const sulfur_ui_selected_ids *selection, uint64_t id)
{
    size_t i = id_position(selection, id);
    return i < selection->count && selection->ids[i] == id;
}

sulfur_status sulfur_ui_selection_ids_set(sulfur_ui_selected_ids *selection, uint64_t id,
    bool selected, bool exclusive, bool *changed)
{
    size_t i = id_position(selection, id);
    bool contains = i < selection->count && selection->ids[i] == id;
    *changed = false;
    if (selected == contains && (!selected || !exclusive || selection->count == 1U)) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (!selected) {
        memmove(selection->ids + i, selection->ids + i + 1U, (--selection->count - i) * sizeof(*selection->ids));
    } else {
        size_t need = exclusive ? 1U : selection->count + 1U;
        if (need > selection->capacity) {
            size_t capacity = selection->capacity == 0U ? 8U : selection->capacity * 2U;
            if (capacity < need || capacity > SIZE_MAX / sizeof(*selection->ids)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            uint64_t *ids = realloc(selection->ids, capacity * sizeof(*ids));
            if (ids == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            selection->ids = ids;
            selection->capacity = capacity;
        }
        if (exclusive) {
            selection->ids[0] = id;
            selection->count = 1U;
        } else {
            memmove(selection->ids + i + 1U, selection->ids + i,
                (selection->count++ - i) * sizeof(*selection->ids));
            selection->ids[i] = id;
        }
    }
    *changed = true;
    return SULFUR_STATUS_SUCCESS;
}

static int compare_ids(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

sulfur_status sulfur_ui_selection_ids_replace(sulfur_ui_selected_ids *selection, uint64_t *ids, size_t count,
    bool *changed)
{
    qsort(ids, count, sizeof(*ids), compare_ids);
    *changed = selection->count != count || (count > 0U && memcmp(selection->ids, ids, count * sizeof(*ids)) != 0);
    if (*changed) {
        free(selection->ids);
        *selection = (sulfur_ui_selected_ids){ids, count, count};
    } else {
        free(ids);
    }
    return SULFUR_STATUS_SUCCESS;
}

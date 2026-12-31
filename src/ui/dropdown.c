#define _POSIX_C_SOURCE 200809L

#include "ui/ui_internal.h"

#include "platform/platform_internal.h"
#include <locale.h>
#include "input/input_codes.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

typedef struct dropdown_row dropdown_row;
typedef struct dropdown_items dropdown_items;

typedef struct dropdown_popup {
    dropdown_items *list;
    sulfur_ui_modal *modal;
    sulfur_pane *pane;
    sulfur_ui_selection_group *group;
    dropdown_row *highlight;
    dropdown_row *empty;
    dropdown_row *opener;
    struct dropdown_popup *active_child;
} dropdown_popup;

struct dropdown_row {
    sulfur_ui_binary binary;
    dropdown_popup *popup;
    dropdown_popup child;
    sulfur_ui_dropdown_item item;
};

struct dropdown_items {
    sulfur_ui_dropdown *dropdown;
    dropdown_popup root;
    dropdown_row **rows;
    size_t count;
};

struct sulfur_ui_dropdown {
    sulfur_ui_binary binary;
    sulfur_ui_dropdown_kind kind;
    dropdown_items *items;
    sulfur_ui_text_field field;
    sulfur_ui_dropdown_choice choice;
    const sulfur_svg *choice_icon;
    char *label;
    sulfur_ui_style item_style;
    sulfur_ui_dropdown_filter_function filter;
    void *filter_user;
#ifndef _WIN32
    locale_t utf8;
#endif
    uint64_t request_id, start_item;
    double max_height;
    const sulfur_svg *popup_svg;
    sulfur_ui_skin_sizing popup_sizing;
    sulfur_ui_insets popup_slice;
    bool allow_empty;
    bool allow_custom;
    bool editing;
    bool asynchronous;
    bool pending;
};

static const sulfur_ui_control_ops dropdown_ops;
static const sulfur_ui_control_ops row_ops;

static sulfur_status copy_event(void *destination, const void *source, void *user)
{
    (void)user;
    const sulfur_ui_dropdown_event *from = source;
    sulfur_ui_dropdown_event *to = destination;
    *to = *from;
    to->previous.label = from->previous.label == NULL ? NULL : strdup(from->previous.label);
    to->choice.label = from->choice.label == NULL ? NULL : strdup(from->choice.label);
    to->query = from->query == NULL ? NULL : strdup(from->query);
    return ((from->previous.label != NULL && to->previous.label == NULL) ||
            (from->choice.label != NULL && to->choice.label == NULL) ||
            (from->query != NULL && to->query == NULL)) ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
}

static void destroy_event(void *payload, void *user)
{
    (void)user;
    sulfur_ui_dropdown_event *event = payload;
    free((void *)event->previous.label);
    free((void *)event->choice.label);
    free((void *)event->query);
}

const sulfur_event_type sulfur_ui_dropdown_event_type = {
    .size = sizeof(sulfur_ui_dropdown_event), .copy = copy_event, .destroy = destroy_event,
};

static sulfur_status emit(sulfur_ui_dropdown *dropdown, sulfur_ui_dropdown_event_kind kind,
    sulfur_ui_activation_source source, uint64_t timestamp, sulfur_ui_dropdown_choice previous,
    sulfur_ui_dropdown_choice choice)
{
    sulfur_ui_control *control = &dropdown->binary.control;
    sulfur_ui_dropdown_event event = {
        .context_id = control->context->config.context_id, .control_id = control->id, .kind = kind,
        .source = source, .monotonic_ns = timestamp == 0U ? sulfur_ui_monotonic_ns() : timestamp,
        .previous = previous, .choice = choice,
    };
    if (kind == SULFUR_UI_DROPDOWN_REQUEST_ITEMS) {
        event.request_id = dropdown->request_id;
        event.query = sulfur_ui_dropdown_get_query(dropdown);
    }
    return sulfur_event_enqueue(control->context->config.events, &sulfur_ui_dropdown_event_type, &event);
}

static bool is_typeahead(const sulfur_ui_dropdown *dropdown)
{
    return dropdown != NULL && dropdown->kind == SULFUR_UI_DROPDOWN_TYPEAHEAD;
}

static dropdown_row *find_row(const dropdown_items *list, uint64_t id)
{
    if (id != 0U && list != NULL) {
        for (size_t i = 0U; i < list->count; ++i) {
            dropdown_row *row = list->rows[i];
            if (row != NULL && row->item.id == id) {
                return row;
            }
        }
    }
    return NULL;
}

static bool eligible(const dropdown_row *row)
{
    return row != NULL && row->binary.control.visible && row->binary.control.enabled &&
        (row->item.flags & SULFUR_UI_DROPDOWN_ITEM_SEPARATOR) == 0U;
}

static void highlight(dropdown_popup *popup, dropdown_row *row, bool scroll)
{
    if (popup->highlight != row) {
        if (popup->highlight != NULL) {
            sulfur_ui_control_redraw(&popup->highlight->binary.control);
        }
        popup->highlight = row;
        if (row != NULL) {
            sulfur_ui_control_redraw(&row->binary.control);
        }
    }
    if (scroll && row != NULL) {
        sulfur_ui_scroll_control_into_view(&row->binary.control);
    }
}

static dropdown_row *step_row(dropdown_popup *popup, dropdown_row *current, bool reverse, size_t steps)
{
    dropdown_items *list = popup->list;
    size_t index = reverse ? list->count : 0U;
    if (current != NULL) {
        for (size_t i = 0U; i < list->count; ++i) {
            if (list->rows[i] == current) {
                index = reverse ? i : i + 1U;
                break;
            }
        }
    }
    dropdown_row *target = current;
    while (reverse ? index > 0U : index < list->count) {
        size_t position = reverse ? --index : index++;
        dropdown_row *row = list->rows[position];
        if (row != NULL && row->popup == popup && eligible(row)) {
            target = row;
            if (--steps == 0U) {
                break;
            }
        }
    }
    return target;
}

static sulfur_status sync_display(sulfur_ui_dropdown *dropdown)
{
    sulfur_ui_control *control = &dropdown->binary.control;
    const char *committed = dropdown->choice.label == NULL ? "" : dropdown->choice.label;
    const char *text = dropdown->choice.label == NULL ? dropdown->label : committed;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (is_typeahead(dropdown)) {
        if (dropdown->editing) {
            text = dropdown->field.text[0] == '\0' ? dropdown->label : dropdown->field.text;
        } else {
            status = sulfur_ui_text_field_set(&dropdown->field, committed, true);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && (control->content->text == NULL ||
        strcmp(text, control->content->text) != 0)) {
        status = sulfur_ui_control_set_text(control, text);
    }
    if (status == SULFUR_STATUS_SUCCESS && dropdown->kind != SULFUR_UI_DROPDOWN_MENU) {
        const sulfur_svg *icon = dropdown->editing ? NULL : dropdown->choice_icon;
        if (control->content->icon_svg != icon) {
            status = sulfur_ui_control_set_svg_icon(control, icon, 16, 16);
        }
    }
    return status;
}

static sulfur_status sync_selection(sulfur_ui_dropdown *dropdown)
{
    dropdown_popup *popup = &dropdown->items->root;
    if (popup->group == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    dropdown_row *row = find_row(dropdown->items, dropdown->choice.item_id);
    return row == NULL ? sulfur_ui_selection_group_clear(popup->group, false)
        : sulfur_ui_selection_group_select(popup->group, row->binary.control.id, false);
}

static sulfur_status commit(sulfur_ui_dropdown *dropdown, sulfur_ui_dropdown_choice choice,
    const sulfur_svg *icon, bool notify, sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_dropdown_choice previous = dropdown->choice;
    bool changed = previous.item_id != choice.item_id || previous.value != choice.value ||
        previous.custom != choice.custom || (choice.custom && strcmp(previous.label, choice.label) != 0);
    char *label = choice.label == NULL ? NULL : strdup(choice.label);
    if (choice.label != NULL && label == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    choice.label = label;
    dropdown->choice = choice;
    dropdown->choice_icon = icon;
    dropdown->editing = false;
    sulfur_status status = sync_selection(dropdown);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sync_display(dropdown);
    }
    if (status == SULFUR_STATUS_SUCCESS && changed && notify) {
        status = emit(dropdown, SULFUR_UI_DROPDOWN_SELECTION_CHANGED, source, timestamp, previous, choice);
    }
    free((void *)previous.label);
    return status;
}

static sulfur_ui_dropdown_choice item_choice(const dropdown_row *row)
{
    if (row == NULL) {
        return (sulfur_ui_dropdown_choice){0};
    }
    return (sulfur_ui_dropdown_choice){.item_id = row->item.id, .value = row->item.value,
        .label = row->item.label};
}

static void close_popup(sulfur_ui_modal *modal, void *user)
{
    dropdown_popup *popup = user;
    sulfur_ui_dropdown *dropdown = popup->list->dropdown;
    highlight(popup, NULL, false);
    popup->active_child = NULL;
    if (popup->opener != NULL) {
        if (popup->opener->popup->active_child == popup) {
            popup->opener->popup->active_child = NULL;
        }
        sulfur_ui_control_redraw(&popup->opener->binary.control);
    }
    if (popup == &popup->list->root && dropdown->items == popup->list &&
        !dropdown->binary.control.destroying) {
        dropdown->pending = false;
        dropdown->editing = false;
        if (is_typeahead(dropdown)) {
            sulfur_status status = sync_display(dropdown);
            if (status != SULFUR_STATUS_SUCCESS) {
                modal->context->last_error = status;
            }
        }
        sulfur_ui_control_redraw(&dropdown->binary.control);
    }
}

static void destroy_popup(void *user)
{
    dropdown_popup *popup = user;
    popup->modal = NULL;
    popup->pane = NULL;
    popup->group = NULL;
}

static sulfur_status make_popup(dropdown_items *list, dropdown_popup *popup, dropdown_row *opener)
{
    sulfur_ui_dropdown *dropdown = list->dropdown;
    sulfur_ui_control *anchor = opener == NULL ? &dropdown->binary.control : &opener->binary.control;
    sulfur_status status = sulfur_ui_modal_create(anchor->context, &popup->modal);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    popup->list = list;
    popup->opener = opener;
    sulfur_ui_modal *modal = popup->modal;
    modal->closed = close_popup;
    modal->destroyed = destroy_popup;
    modal->lifecycle_user = popup;
    modal->fit_anchor_space = true;
    modal->keep_owner_focus = is_typeahead(dropdown);
    modal->dropdown_chain = true;
    modal->dismissal.window_lost_focus = true;
    modal->owner = anchor;
    modal->blocking = true;
    modal->content_size = true;
    modal->max_height = dropdown->max_height;
    modal->appearance.padding = (sulfur_ui_insets){3, 3, 3, 3};
    status = sulfur_ui_modal_get_pane(modal, &popup->pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        popup->pane->measure_scroll_content = true;
        status = sulfur_pane_set_layout(popup->pane, &(sulfur_pane_layout){
            .mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_STRETCH_X,
            .overflow = SULFUR_LAYOUT_SCROLL, .gap = 1,
        });
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_set_anchor(modal, anchor,
            opener == NULL ? SULFUR_UI_MODAL_BELOW : SULFUR_UI_MODAL_RIGHT,
            SULFUR_UI_MODAL_ALIGN_START, 3.0, 0.0, 0.0);
    }
    if (status == SULFUR_STATUS_SUCCESS && opener != NULL) {
        status = sulfur_ui_modal_set_parent(modal, opener->popup->modal);
    }
    if (status == SULFUR_STATUS_SUCCESS && dropdown->popup_svg != NULL) {
        status = sulfur_ui_modal_set_svg(modal, dropdown->popup_svg, dropdown->popup_sizing, dropdown->popup_slice);
    }
    if (status == SULFUR_STATUS_SUCCESS && dropdown->kind != SULFUR_UI_DROPDOWN_MENU) {
        status = sulfur_ui_selection_group_create(anchor->context, &popup->group);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_selection_group_set_policy(popup->group, SULFUR_UI_SELECTION_OPTIONAL);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_selection_group_set_navigation(popup->group, SULFUR_UI_SELECTION_ARROWS_NONE, false);
        }
    }
    return status;
}

static void row_destroy(sulfur_ui_control *control)
{
    dropdown_row *row = (dropdown_row *)control->binary;
    if (row->popup != NULL) {
        dropdown_popup *popup = row->popup;
        if (popup->empty == row) {
            popup->empty = NULL;
        } else {
            for (size_t i = 0U; i < popup->list->count; ++i) {
                if (popup->list->rows[i] == row) {
                    popup->list->rows[i] = NULL;
                    break;
                }
            }
        }
    }
    free((void *)row->item.label);
    free((void *)row->item.shortcut);
    sulfur_ui_binary_destroy(control);
}

static void release_popup(dropdown_popup *popup)
{
    if (popup->group != NULL) {
        sulfur_ui_selection_group_destroy(popup->group);
        popup->group = NULL;
    }
    sulfur_ui_modal_destroy(popup->modal);
    if (popup->empty != NULL) {
        popup->empty->popup = NULL;
        sulfur_ui_control_destroy(&popup->empty->binary.control);
        popup->empty = NULL;
    }
}

static void release_items(dropdown_items *list)
{
    if (list == NULL) {
        return;
    }
    for (size_t i = list->count; i > 0U; --i) {
        dropdown_row *row = list->rows[i - 1U];
        if (row != NULL) {
            release_popup(&row->child);
        }
    }
    release_popup(&list->root);
    for (size_t i = 0U; i < list->count; ++i) {
        dropdown_row *row = list->rows[i];
        if (row != NULL) {
            row->popup = NULL;
            sulfur_ui_control_destroy(&row->binary.control);
        }
    }
    free(list->rows);
    free(list);
}

static sulfur_status add_row(dropdown_popup *popup, const sulfur_ui_dropdown_item *item, dropdown_row **output)
{
    sulfur_ui_dropdown *dropdown = popup->list->dropdown;
    dropdown_row *row = calloc(1U, sizeof(*row));
    if (row == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_ui_context *context = dropdown->binary.control.context;
    bool separator = (item->flags & SULFUR_UI_DROPDOWN_ITEM_SEPARATOR) != 0U;
    sulfur_status status = sulfur_ui_binary_init(context, &row->binary, &row_ops,
        separator ? SULFUR_UI_ROLE_SEPARATOR : dropdown->kind == SULFUR_UI_DROPDOWN_MENU
            ? SULFUR_UI_ROLE_MENU_ITEM : SULFUR_UI_ROLE_OPTION,
        (sulfur_ui_indicator){.placement = SULFUR_UI_INDICATOR_TRAILING}, 1U << SULFUR_UI_ARTWORK_INDICATOR);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(row);
        return status;
    }
    *output = row;
    row->popup = popup;
    row->item = *item;
    row->item.label = item->label == NULL ? NULL : strdup(item->label);
    row->item.shortcut = item->shortcut == NULL ? NULL : strdup(item->shortcut);
    if ((item->label != NULL && row->item.label == NULL) ||
        (item->shortcut != NULL && row->item.shortcut == NULL)) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_ui_control *control = &row->binary.control;
    row->binary.style = dropdown->item_style;
    row->binary.content.content_layout = SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT;
    control->enabled = !separator && (item->flags & SULFUR_UI_DROPDOWN_ITEM_DISABLED) == 0U;
    control->focusable = control->enabled && !is_typeahead(dropdown);
    control->hit_testable = !separator && item->id != 0U;
    control->accepts_input = control->enabled;
    control->touch_scrolls_on_drag = control->enabled;
    status = sulfur_ui_control_set_text(control, item->label);
    if (status == SULFUR_STATUS_SUCCESS && item->icon != NULL) {
        status = sulfur_ui_control_set_svg_icon(control, item->icon, 16, 16);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_control(popup->pane, control, sulfur_pane_child_count(popup->pane),
            &(sulfur_layout_item){.width = {SULFUR_LAYOUT_SIZE_FILL, 1}});
    }
    if (status == SULFUR_STATUS_SUCCESS && popup->group != NULL && item->id != 0U && !separator) {
        status = sulfur_ui_selection_group_add(popup->group, control);
    }
    return status;
}

static sulfur_status build_items(sulfur_ui_dropdown *dropdown,
    const sulfur_ui_dropdown_item *items, size_t count, dropdown_items **output)
{
    dropdown_items *list = calloc(1U, sizeof(*list));
    if (list == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    list->dropdown = dropdown;
    if (count != 0U) {
        list->rows = calloc(count, sizeof(*list->rows));
        if (list->rows == NULL) {
            free(list);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    sulfur_status status = make_popup(list, &list->root, NULL);
    for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_ui_dropdown_item *item = &items[i];
        unsigned allowed = SULFUR_UI_DROPDOWN_ITEM_DISABLED | SULFUR_UI_DROPDOWN_ITEM_SEPARATOR;
        if (dropdown->kind == SULFUR_UI_DROPDOWN_MENU) {
            allowed |= SULFUR_UI_DROPDOWN_ITEM_CHECKED | SULFUR_UI_DROPDOWN_ITEM_KEEP_OPEN;
        }
        if (item->id == 0U || find_row(list, item->id) != NULL || (item->flags & ~allowed) != 0U ||
            (item->label == NULL && (item->flags & SULFUR_UI_DROPDOWN_ITEM_SEPARATOR) == 0U)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        dropdown_popup *popup = &list->root;
        if (item->parent_id != 0U) {
            dropdown_row *parent = find_row(list, item->parent_id);
            if (dropdown->kind != SULFUR_UI_DROPDOWN_MENU || parent == NULL ||
                (parent->item.flags & SULFUR_UI_DROPDOWN_ITEM_SEPARATOR) != 0U) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            popup = &parent->child;
            if (popup->modal == NULL) {
                status = make_popup(list, popup, parent);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = add_row(popup, item, &list->rows[list->count++]);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_row(&list->root, &(sulfur_ui_dropdown_item){
            .label = dropdown->kind == SULFUR_UI_DROPDOWN_TYPEAHEAD ? "No matches" : "No items",
            .flags = SULFUR_UI_DROPDOWN_ITEM_DISABLED,
        }, &list->root.empty);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        release_items(list);
    } else {
        *output = list;
    }
    return status;
}

static bool contains_folded(const char *label, const char *query)
{
    if (query[0] == '\0') {
        return true;
    }
#ifdef _WIN32
    int label_size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, label, -1, NULL, 0);
    int query_size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, query, -1, NULL, 0);
    if (label_size == 0 || query_size == 0) return false;
    wchar_t *wide = malloc(((size_t)label_size + query_size) * sizeof(*wide));
    if (wide == NULL) return false;
    wchar_t *needle = wide + label_size;
    bool found = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, label, -1, wide, label_size) &&
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, query, -1, needle, query_size) &&
        FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | NORM_IGNORECASE,
            wide, -1, needle, -1, NULL, NULL, NULL, 0) >= 0;
    free(wide);
    return found;
#else
    const char *start = label;
    while (start[0] != '\0') {
        const char *left = start;
        const char *right = query;
        size_t advance = 1U;
        while (left[0] != '\0' && right[0] != '\0') {
            mbstate_t lhs_state = {0};
            mbstate_t rhs_state = {0};
            wchar_t lhs;
            wchar_t rhs;
            size_t lhs_bytes = mbrtowc(&lhs, left, MB_CUR_MAX, &lhs_state);
            size_t rhs_bytes = mbrtowc(&rhs, right, MB_CUR_MAX, &rhs_state);
            if (lhs_bytes == (size_t)-1 || lhs_bytes == (size_t)-2 ||
                rhs_bytes == (size_t)-1 || rhs_bytes == (size_t)-2) {
                break;
            }
            if (left == start) {
                advance = lhs_bytes;
            }
            if (towlower(lhs) != towlower(rhs)) {
                break;
            }
            left += lhs_bytes;
            right += rhs_bytes;
        }
        if (right[0] == '\0') {
            return true;
        }
        start += advance;
    }
    return false;
#endif
}

static sulfur_status show_matches(sulfur_ui_dropdown *dropdown)
{
    dropdown_items *list = dropdown->items;
    dropdown_popup *root = &list->root;
    const char *query = sulfur_ui_dropdown_get_query(dropdown);
    bool any = false;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
#ifndef _WIN32
    locale_t previous_locale = (locale_t)0;
    if (dropdown->utf8 != (locale_t)0 && dropdown->filter == NULL) {
        previous_locale = uselocale(dropdown->utf8);
    }
#endif
    for (size_t i = 0U; i < list->count && status == SULFUR_STATUS_SUCCESS; ++i) {
        dropdown_row *row = list->rows[i];
        if (row == NULL || row->popup != root) {
            continue;
        }
        bool visible = true;
        if (is_typeahead(dropdown)) {
            visible = !dropdown->pending &&
                ((row->item.flags & SULFUR_UI_DROPDOWN_ITEM_SEPARATOR) != 0U ? query[0] == '\0'
                : dropdown->filter != NULL ? dropdown->filter(&row->item, query, dropdown->filter_user)
                : dropdown->asynchronous || contains_folded(row->item.label, query));
        }
        status = sulfur_ui_control_set_visible(&row->binary.control, visible);
        any |= visible && (row->item.flags & SULFUR_UI_DROPDOWN_ITEM_SEPARATOR) == 0U;
    }
#ifndef _WIN32
    if (previous_locale != (locale_t)0) {
        (void)uselocale(previous_locale);
    }
#endif
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_visible(&root->empty->binary.control, !any);
    }
    if (!eligible(root->highlight)) {
        dropdown_row *selected = find_row(list, dropdown->choice.item_id);
        highlight(root, eligible(selected) ? selected : step_row(root, NULL, false, 1U), false);
    }
    if (status == SULFUR_STATUS_SUCCESS && root->modal->open) {
        status = sulfur_ui_modal_reposition(root->modal);
        if (status == SULFUR_STATUS_SUCCESS && root->highlight != NULL) {
            sulfur_ui_scroll_control_into_view(&root->highlight->binary.control);
        }
    }
    return status;
}

static void theme_popup(dropdown_popup *popup)
{
    if (popup->modal == NULL) {
        return;
    }
    bool dark = popup->modal->context->theme == SULFUR_UI_THEME_DARK;
    popup->modal->appearance.background = dark ? (sulfur_graphics_color){0.11f, 0.12f, 0.15f, 1}
        : (sulfur_graphics_color){0.98f, 0.98f, 0.99f, 1};
    popup->modal->appearance.border = dark ? (sulfur_graphics_color){0.3f, 0.33f, 0.38f, 1}
        : (sulfur_graphics_color){0.65f, 0.68f, 0.73f, 1};
}

static sulfur_status open_popup(dropdown_popup *popup)
{
    dropdown_row *opener = popup->opener;
    sulfur_ui_dropdown *dropdown = popup->list->dropdown;
    sulfur_ui_control *anchor = opener == NULL ? &dropdown->binary.control : &opener->binary.control;
    if (!sulfur_ui_can_focus(anchor->context, anchor)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (popup->modal->open) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (opener != NULL && opener->popup->active_child != NULL &&
        opener->popup->active_child != popup) {
        sulfur_status status = sulfur_ui_modal_close(opener->popup->active_child->modal, SULFUR_UI_MODAL_CLOSED_PARENT);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (popup->highlight == NULL) {
        highlight(popup, step_row(popup, NULL, false, 1U), false);
    }
    sulfur_ui_rect bounds;
    sulfur_status status = sulfur_ui_control_get_bounds(anchor, &bounds);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_focus_control(anchor->context, anchor, true);
    }
    if (status == SULFUR_STATUS_SUCCESS && opener == NULL) {
        status = sulfur_ui_modal_set_parent(popup->modal, sulfur_ui_control_modal(anchor));
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    theme_popup(popup);
    popup->modal->initial_focus = popup->highlight == NULL ? NULL : &popup->highlight->binary.control;
    if (popup->modal->initial_focus == NULL) {
        popup->modal->keep_owner_focus = true;
    } else {
        popup->modal->keep_owner_focus = is_typeahead(dropdown);
    }
    status = sulfur_ui_modal_open(popup->modal);
    if (popup->modal->open && opener != NULL) {
        opener->popup->active_child = popup;
    }
    if (status == SULFUR_STATUS_SUCCESS && popup->highlight != NULL) {
        sulfur_ui_scroll_control_into_view(&popup->highlight->binary.control);
    }
    return status;
}

static sulfur_status request_items(sulfur_ui_dropdown *dropdown)
{
    if (!dropdown->asynchronous) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (dropdown->request_id == UINT64_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    ++dropdown->request_id;
    sulfur_status status = emit(dropdown, SULFUR_UI_DROPDOWN_REQUEST_ITEMS, SULFUR_UI_SOURCE_PROGRAMMATIC,
        0U, (sulfur_ui_dropdown_choice){0}, (sulfur_ui_dropdown_choice){0});
    dropdown->pending = status == SULFUR_STATUS_SUCCESS;
    return status;
}

static sulfur_status apply_query(sulfur_ui_control *control, const char *text)
{
    (void)text;
    sulfur_ui_dropdown *dropdown = (sulfur_ui_dropdown *)control->binary;
    dropdown->editing = true;
    sulfur_status status = sync_display(dropdown);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = request_items(dropdown);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        highlight(&dropdown->items->root, NULL, false);
        status = show_matches(dropdown);
    }
    if (status == SULFUR_STATUS_SUCCESS && !sulfur_ui_dropdown_is_open(dropdown)) {
        status = open_popup(&dropdown->items->root);
    }
    return status;
}

static sulfur_status select_row(dropdown_row *row, sulfur_ui_activation_source source, uint64_t timestamp)
{
    dropdown_popup *popup = row->popup;
    sulfur_ui_dropdown *dropdown = popup->list->dropdown;
    if (!eligible(row)) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (row->child.modal != NULL) {
        return open_popup(&row->child);
    }
    sulfur_status status = dropdown->kind == SULFUR_UI_DROPDOWN_MENU
        ? emit(dropdown, SULFUR_UI_DROPDOWN_ACTION, source, timestamp,
            (sulfur_ui_dropdown_choice){0}, item_choice(row))
        : commit(dropdown, item_choice(row), row->item.icon, true, source, timestamp);
    if ((row->item.flags & SULFUR_UI_DROPDOWN_ITEM_KEEP_OPEN) == 0U) {
        sulfur_status closed = sulfur_ui_modal_close(dropdown->items->root.modal,
            SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = closed;
        }
    }
    return status;
}

static sulfur_status navigate(dropdown_popup *popup, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    sulfur_ui_dropdown *dropdown = popup->list->dropdown;
    sulfur_ui_context *context = dropdown->binary.control.context;
    const sulfur_ui_input_bindings *keys = &context->config.bindings;
    bool controller = source == SULFUR_UI_SOURCE_CONTROLLER;
    bool pressed = event->kind == (controller ? SULFUR_INPUT_BUTTON_PRESSED : SULFUR_INPUT_KEY_PRESSED);
    bool repeated = !controller && event->kind == SULFUR_INPUT_KEY_REPEATED;
    if (!pressed && !repeated) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (!controller && pressed && code == keys->tab) {
        return sulfur_ui_modal_close(dropdown->items->root.modal, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC);
    }
    uint32_t left = controller ? BTN_DPAD_LEFT : keys->left;
    uint32_t right = controller ? BTN_DPAD_RIGHT : keys->right;
    if (pressed && code == (context->rtl ? right : left) && popup->opener != NULL) {
        *handled = true;
        return sulfur_ui_modal_close(popup->modal, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC);
    }
    dropdown_row *row = popup->highlight;
    if (pressed && code == (context->rtl ? left : right) &&
        row != NULL && row->child.modal != NULL) {
        *handled = true;
        return open_popup(&row->child);
    }
    uint32_t activate = keys->controller_activate == 0U ? BTN_SOUTH : keys->controller_activate;
    if (pressed && (controller ? code == activate : code == keys->enter)) {
        *handled = true;
        if (is_typeahead(dropdown) && dropdown->allow_custom && dropdown->editing &&
            dropdown->field.text[0] != '\0' && (row == NULL || (event->modifiers & SULFUR_INPUT_MOD_CONTROL) != 0U)) {
            sulfur_status status = commit(dropdown, (sulfur_ui_dropdown_choice){
                .label = dropdown->field.text, .custom = true,
            }, NULL, true, source, event->monotonic_ns);
            sulfur_status closed = sulfur_ui_modal_close(popup->modal, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC);
            return status == SULFUR_STATUS_SUCCESS ? closed : status;
        }
        return row == NULL ? SULFUR_STATUS_SUCCESS : select_row(row, source, event->monotonic_ns);
    }
    bool backwards;
    bool forwards;
    bool edge = false;
    size_t steps = 1U;
    if (controller) {
        backwards = code != 0U && (code == keys->controller_previous || code == keys->controller_selection_previous ||
            code == BTN_DPAD_UP);
        forwards = code != 0U && (code == keys->controller_next || code == keys->controller_selection_next ||
            code == BTN_DPAD_DOWN);
    } else {
        backwards = code == keys->up || code == keys->page_up;
        forwards = code == keys->down || code == keys->page_down;
        if (!is_typeahead(dropdown) || (event->modifiers & SULFUR_INPUT_MOD_CONTROL) != 0U) {
            backwards |= code == keys->end;
            forwards |= code == keys->home;
            edge = code == keys->home || code == keys->end;
        }
        if (code == keys->page_up || code == keys->page_down) {
            steps = (size_t)fmax(1.0, floor(popup->modal->bounds.height / 33.0) - 1.0);
        }
    }
    if (!backwards && !forwards) {
        return SULFUR_STATUS_SUCCESS;
    }
    *handled = true;
    dropdown_row *next = step_row(popup, edge ? NULL : row, backwards, steps);
    if (next != NULL) {
        highlight(popup, next, true);
        if (!is_typeahead(dropdown)) {
            sulfur_status status = sulfur_ui_focus_control(context, &next->binary.control, true);
            if (status == SULFUR_STATUS_SUCCESS) {
                popup->modal->keep_owner_focus = false;
            }
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status dropdown_activate(sulfur_ui_control *control,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_dropdown *dropdown = (sulfur_ui_dropdown *)control->binary;
    sulfur_status status = sulfur_ui_dropdown_is_open(dropdown)
        ? is_typeahead(dropdown) ? SULFUR_STATUS_SUCCESS : sulfur_ui_dropdown_close(dropdown)
        : sulfur_ui_dropdown_open(dropdown);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_queue(control->context, control, SULFUR_UI_ACTIVATED, source, timestamp);
    }
    return status;
}

static sulfur_status dropdown_input(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    sulfur_ui_dropdown *dropdown = (sulfur_ui_dropdown *)control->binary;
    const sulfur_ui_input_bindings *keys = &control->context->config.bindings;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (sulfur_ui_dropdown_is_open(dropdown)) {
        status = navigate(&dropdown->items->root, event, source, code, handled);
    } else if (source == SULFUR_UI_SOURCE_KEYBOARD && event->kind == SULFUR_INPUT_KEY_PRESSED &&
        (code == keys->down || code == keys->up)) {
        *handled = true;
        return sulfur_ui_dropdown_open(dropdown);
    }
    if (status != SULFUR_STATUS_SUCCESS || *handled) {
        return status;
    }
    if (is_typeahead(dropdown) && source == SULFUR_UI_SOURCE_KEYBOARD) {
        return sulfur_ui_text_field_input(&dropdown->field, event, code, handled);
    }
    if (source == SULFUR_UI_SOURCE_CONTROLLER && keys->controller_activate == 0U && code == BTN_SOUTH &&
        event->kind == SULFUR_INPUT_BUTTON_PRESSED) {
        *handled = true;
        return dropdown_activate(control, source, event->monotonic_ns);
    }
    return sulfur_ui_press_input(control, event, source, code, handled);
}

static sulfur_status row_activate(sulfur_ui_control *control,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    return select_row((dropdown_row *)control->binary, source, timestamp);
}

static sulfur_status row_input(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    dropdown_row *row = (dropdown_row *)control->binary;
    if (!row->popup->modal->open) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (row->popup->highlight == NULL) {
        highlight(row->popup, row, false);
    }
    sulfur_status status = navigate(row->popup, event, source, code, handled);
    return status == SULFUR_STATUS_SUCCESS && !*handled
        ? sulfur_ui_press_input(control, event, source, code, handled) : status;
}

static void row_entered(sulfur_ui_control *control)
{
    dropdown_row *row = (dropdown_row *)control->binary;
    if (eligible(row)) {
        highlight(row->popup, row, false);
    }
}

static void row_focus(sulfur_ui_control *control, bool focused)
{
    dropdown_row *row = (dropdown_row *)control->binary;
    if (focused && row->popup != NULL) {
        highlight(row->popup, row, false);
    }
}

static void dropdown_focus(sulfur_ui_control *control, bool focused)
{
    sulfur_ui_dropdown *dropdown = (sulfur_ui_dropdown *)control->binary;
    if (is_typeahead(dropdown)) {
        sulfur_ui_text_field_focus(&dropdown->field, focused);
    }
}

static bool row_selected(const dropdown_row *row)
{
    return (row->item.flags & SULFUR_UI_DROPDOWN_ITEM_CHECKED) != 0U ||
        (row->binary.control.selection_group != NULL && sulfur_ui_selection_contains(&row->binary.control));
}

static void row_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    const dropdown_row *row = (const dropdown_row *)control->binary;
    if (info->name == NULL) {
        info->name = row->item.label;
    }
    info->selected = row_selected(row);
}

static void dropdown_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    const sulfur_ui_dropdown *dropdown = (const sulfur_ui_dropdown *)control->binary;
    if (info->name == NULL) {
        info->name = dropdown->label;
    }
    info->selected = dropdown->choice.label != NULL;
}

static sulfur_status measure_surface(const sulfur_ui_control *control, const char *shortcut,
    double decorations, double minimum_width, double *width, double *height)
{
    const sulfur_ui_visual visual = {.enabled = true};
    sulfur_ui_style_values values;
    sulfur_ui_style_resolve(control->context->theme, control->style, &visual, &values);
    double label_width;
    double label_height;
    sulfur_status status = sulfur_ui_content_measure(control, control->content, &values, &label_width, &label_height);
    if (status == SULFUR_STATUS_SUCCESS && shortcut != NULL) {
        sulfur_ui_content label = {.text = (char *)shortcut};
        double extra_width;
        double extra_height;
        status = sulfur_ui_content_measure(control, &label, &values, &extra_width, &extra_height);
        if (status == SULFUR_STATUS_SUCCESS) {
            label_width += extra_width + 18.0;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_insets padding = sulfur_ui_control_padding(control);
        *width = fmax(fmax(minimum_width, values.min_width),
            label_width + decorations + 2.0 * values.padding_x + padding.left + padding.right);
        bool row = control->role == SULFUR_UI_ROLE_MENU_ITEM || control->role == SULFUR_UI_ROLE_OPTION;
        *height = fmax(fmax(row ? 32.0 : 34.0, values.min_height),
            label_height + 2.0 * values.padding_y + padding.top + padding.bottom);
    }
    return status;
}

static sulfur_status dropdown_measure(const sulfur_ui_control *control, double *width, double *height)
{
    const sulfur_ui_dropdown *dropdown = (const sulfur_ui_dropdown *)control->binary;
    if (is_typeahead(dropdown)) {
        sulfur_ui_control sizing = *control;
        sulfur_ui_content label = {.text = dropdown->label};
        sizing.content = &label;
        return measure_surface(&sizing, NULL, 19.0, 184.0, width, height);
    }
    return measure_surface(control, NULL, 19.0, 100.0, width, height);
}

static sulfur_status row_measure(const sulfur_ui_control *control, double *width, double *height)
{
    const dropdown_row *row = (const dropdown_row *)control->binary;
    if (control->role == SULFUR_UI_ROLE_SEPARATOR) {
        *width = 0.0;
        *height = 8.0;
        return SULFUR_STATUS_SUCCESS;
    }
    return measure_surface(control, row->item.shortcut, 38.0, 132.0, width, height);
}

static sulfur_status row_height(sulfur_ui_control *control, double width, double *height)
{
    const dropdown_row *row = (const dropdown_row *)control->binary;
    if (row->item.shortcut) {
        sulfur_ui_content shortcut = {.text = (char *)row->item.shortcut};
        sulfur_ui_style_values values;
        sulfur_ui_style_resolve(control->context->theme, control->style, &(sulfur_ui_visual){.enabled = true}, &values);
        double w, h;
        sulfur_status status = sulfur_ui_content_measure(control, &shortcut, &values, &w, &h);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        width -= w + 12;
    }
    return sulfur_ui_label_height(control, width - (row->child.modal ? 36 : 17), height);
}

static sulfur_status chevron(sulfur_graphics_target *target, sulfur_ui_rect area, bool side, bool rtl,
    sulfur_graphics_color color)
{
    float x = (float)(area.x + area.width * 0.5);
    float y = (float)(area.y + area.height * 0.5);
    float dx = rtl ? -2 : 2;
    sulfur_status status = side
        ? sulfur_graphics_stroke_line(target, x - dx, y - 4, x + dx, y, 1.5f, color)
        : sulfur_graphics_stroke_line(target, x - 4, y - 2, x, y + 2, 1.5f, color);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = side ? sulfur_graphics_stroke_line(target, x + dx, y, x - dx, y + 4, 1.5f, color)
            : sulfur_graphics_stroke_line(target, x, y + 2, x + 4, y - 2, 1.5f, color);
    }
    return status;
}

static sulfur_status render_surface(sulfur_ui_control *control, const dropdown_row *row,
    sulfur_ui_dropdown *dropdown, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_rect bounds = control->bounds;
    if (bounds.width <= 0.0 || bounds.height <= 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_binary *binary = control->binary;
    sulfur_ui_visual visual = sulfur_ui_control_visual(control, binary->press.pressed && binary->press.armed,
        row != NULL && row_selected(row));
    if (row != NULL) {
        visual.hovered = row->popup->highlight == row;
    }
    sulfur_ui_style_values values;
    sulfur_ui_style_resolve(control->context->theme, &binary->style, &visual, &values);
    if (control->role == SULFUR_UI_ROLE_SEPARATOR) {
        sulfur_graphics_color line = values.border;
        line.alpha = 0.65f;
        return sulfur_graphics_fill_rect(target, (float)(bounds.x + 5.0), (float)(bounds.y + bounds.height * 0.5),
            (float)fmax(0.0, bounds.width - 10.0), 1.0f, line);
    }
    bool drawn;
    sulfur_status status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_BACKGROUND,
        &visual, bounds, target, scale, values.opacity, &drawn);
    if (status == SULFUR_STATUS_SUCCESS && !drawn) {
        if (row != NULL && visual.hovered && visual.enabled) {
            const sulfur_ui_visual highlighted = {.enabled = true, .hovered = true, .selected = true};
            sulfur_ui_style_resolve(control->context->theme, &binary->style, &highlighted, &values);
        }
        if (row == NULL || visual.selected || visual.hovered || visual.pressed) {
            status = sulfur_ui_indicator_draw_surface(bounds, values.radius, row == NULL ? 1.0 : 0.0, &values, target);
        }
    }
    sulfur_ui_insets padding = sulfur_ui_control_padding(control);
    bool rtl = control->context->rtl;
    double left = bounds.x + (rtl ? padding.right : padding.left) + values.padding_x;
    double right = bounds.x + bounds.width - (rtl ? padding.left : padding.right) - values.padding_x;
    sulfur_ui_rect label = {left, bounds.y + padding.top, fmax(0.0, right - left),
        fmax(0.0, bounds.height - padding.top - padding.bottom)};
    sulfur_graphics_color ink = values.text;
    ink.alpha *= (float)values.opacity;
    if (row != NULL) {
        double check = rtl ? right - 12 : left;
        double mid = label.y + label.height * 0.5;
        if (status == SULFUR_STATUS_SUCCESS && visual.selected) {
            status = sulfur_graphics_stroke_line(target, (float)check, (float)mid,
                (float)(check + 4.0), (float)(mid + 4.0), 1.5f, ink);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_stroke_line(target, (float)(check + 4.0), (float)(mid + 4.0),
                    (float)(check + 11.0), (float)(mid - 4.0), 1.5f, ink);
            }
        }
        if (!rtl) label.x += 17.0;
        label.width = fmax(0.0, label.width - 17.0);
    }
    bool arrow = row == NULL || row->child.modal != NULL;
    if (arrow) {
        sulfur_ui_rect glyph = {rtl ? left : right - 16.0, label.y, 16.0, label.height};
        if (rtl) label.x += 19;
        label.width = fmax(0.0, label.width - 19.0);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_INDICATOR,
                &visual, glyph, target, scale, values.opacity, &drawn);
            if (status == SULFUR_STATUS_SUCCESS && !drawn) {
                status = chevron(target, glyph, row != NULL, rtl, ink);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && row != NULL && row->item.shortcut != NULL) {
        sulfur_ui_content shortcut = {.text = (char *)row->item.shortcut, .vertical_alignment = SULFUR_UI_ALIGN_CENTER,
            .horizontal_alignment = SULFUR_UI_ALIGN_END};
        double w;
        double h;
        status = sulfur_ui_content_measure(control, &shortcut, &values, &w, &h);
        if (status == SULFUR_STATUS_SUCCESS && w + 12.0 < label.width) {
            status = sulfur_ui_indicator_draw_label(control, &shortcut,
                (sulfur_ui_rect){rtl ? label.x : label.x + label.width - w, label.y, w, label.height},
                &values, target, scale);
            if (rtl) label.x += w + 12.0;
            label.width -= w + 12.0;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && is_typeahead(dropdown) && control->focused) {
        status = sulfur_ui_text_field_draw(&dropdown->field, target, label, &values);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_indicator_draw_label(control, control->content, label, &values, target, scale);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_OVERLAY, &visual, bounds, target, scale,
            values.opacity, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS && visual.focus_visible) {
        status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_FOCUS, &visual, bounds, target, scale,
            values.opacity, &drawn);
        if (status == SULFUR_STATUS_SUCCESS && !drawn && values.focus_width > 0.0) {
            status = sulfur_ui_draw_focus_ring(target, bounds, values.radius,
                values.focus_width, SULFUR_UI_CORNERS_ALL, values.focus);
        }
    }
    return status;
}

static sulfur_status dropdown_render(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_dropdown *dropdown = (sulfur_ui_dropdown *)control->binary;
    theme_popup(&dropdown->items->root);
    return render_surface(control, NULL, dropdown, target, scale);
}

static sulfur_status row_render(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    dropdown_row *row = (dropdown_row *)control->binary;
    theme_popup(&row->child);
    return render_surface(control, row, NULL, target, scale);
}

static void dropdown_hidden(sulfur_ui_control *control)
{
    sulfur_ui_dropdown *dropdown = (sulfur_ui_dropdown *)control->binary;
    sulfur_status status = sulfur_ui_dropdown_close(dropdown);
    if (status != SULFUR_STATUS_SUCCESS) {
        control->context->last_error = status;
    }
}

static void dropdown_destroy(sulfur_ui_control *control)
{
    sulfur_ui_dropdown *dropdown = (sulfur_ui_dropdown *)control->binary;
    dropdown_items *items = dropdown->items;
    dropdown->items = NULL;
    ++control->context->operation_depth;
    release_items(items);
    --control->context->operation_depth;
    if (is_typeahead(dropdown)) {
        sulfur_ui_text_field_release(&dropdown->field);
    }
#ifndef _WIN32
    if (dropdown->utf8 != (locale_t)0) {
        freelocale(dropdown->utf8);
    }
#endif
    free((void *)dropdown->choice.label);
    free(dropdown->label);
    sulfur_ui_binary_destroy(control);
}

static const sulfur_ui_control_ops dropdown_ops = {
    .destroy = dropdown_destroy, .release_graphics = sulfur_ui_binary_release_graphics,
    .measure = dropdown_measure, .render = dropdown_render, .accessibility = dropdown_accessibility,
    .interact = sulfur_ui_binary_interact, .input = dropdown_input, .activate = dropdown_activate,
    .focus_changed = dropdown_focus, .hidden = dropdown_hidden, .disabled = dropdown_hidden,
};

static const sulfur_ui_control_ops row_ops = {
    .destroy = row_destroy, .release_graphics = sulfur_ui_binary_release_graphics,
    .measure = row_measure, .height_for_width = row_height, .render = row_render, .accessibility = row_accessibility,
    .interact = sulfur_ui_binary_interact, .input = row_input, .activate = row_activate,
    .pointer_entered = row_entered, .focus_changed = row_focus,
};

static sulfur_status end_change(sulfur_ui_context *context, sulfur_status status)
{
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_dropdown_create(sulfur_ui_context *context, sulfur_ui_dropdown_kind kind,
    const char *label, sulfur_ui_dropdown **dropdown)
{
    if (dropdown == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *dropdown = NULL;
    if (context == NULL || kind < SULFUR_UI_DROPDOWN_MENU || kind > SULFUR_UI_DROPDOWN_TYPEAHEAD) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_dropdown *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->label = strdup(label == NULL ? "" : label);
    if (created->label == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->kind = kind;
    created->max_height = 280.0;
    created->allow_empty = kind == SULFUR_UI_DROPDOWN_TYPEAHEAD;
#ifndef _WIN32
    if (is_typeahead(created)) {
        created->utf8 = newlocale(LC_CTYPE_MASK, "C.UTF-8", (locale_t)0);
    }
#endif
    sulfur_ui_style_init(&created->item_style, SULFUR_UI_STYLE_STANDARD);
    created->item_style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
        .fields = SULFUR_UI_STYLE_PADDING | SULFUR_UI_STYLE_MIN_SIZE,
        .values = {.padding_x = 6.0, .padding_y = 3.0},
    };
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_binary_init(context, &created->binary, &dropdown_ops,
        kind == SULFUR_UI_DROPDOWN_MENU ? SULFUR_UI_ROLE_MENU_BUTTON : SULFUR_UI_ROLE_COMBOBOX,
        (sulfur_ui_indicator){.width = kind == SULFUR_UI_DROPDOWN_TYPEAHEAD ? 176.0 : 100.0,
            .height = 26.0}, 1U << SULFUR_UI_ARTWORK_INDICATOR);
    if (status != SULFUR_STATUS_SUCCESS) {
#ifndef _WIN32
        if (created->utf8 != (locale_t)0) {
            freelocale(created->utf8);
        }
#endif
        free(created->label);
        free(created);
        return end_change(context, status);
    }
    created->binary.content.content_layout = SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT;
    created->field.control = &created->binary.control;
    created->field.change = apply_query;
    status = sync_display(created);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = build_items(created, NULL, 0U, &created->items);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *dropdown = created;
    } else {
        sulfur_ui_control_destroy(&created->binary.control);
    }
    return end_change(context, status);
}

void sulfur_ui_dropdown_destroy(sulfur_ui_dropdown *dropdown)
{
    sulfur_ui_control_destroy(sulfur_ui_dropdown_control(dropdown));
}

void sulfur_ui_dropdown_context_destroy(sulfur_ui_context *context)
{
    ++context->operation_depth;
    for (size_t i = context->control_count; i > 0U; --i) {
        sulfur_ui_control *control = context->controls[i - 1U];
        if (control->ops == &dropdown_ops) {
            sulfur_ui_control_destroy(control);
        }
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
}

sulfur_ui_control *sulfur_ui_dropdown_control(sulfur_ui_dropdown *dropdown)
{
    return dropdown == NULL ? NULL : &dropdown->binary.control;
}

sulfur_ui_control *sulfur_ui_dropdown_item_control(sulfur_ui_dropdown *dropdown, uint64_t id)
{
    dropdown_row *row = dropdown == NULL ? NULL : find_row(dropdown->items, id);
    return row == NULL ? NULL : &row->binary.control;
}

sulfur_status sulfur_ui_dropdown_get_accessibility(const sulfur_ui_dropdown *dropdown, uint64_t item_id,
    sulfur_ui_dropdown_accessibility *accessibility)
{
    if (dropdown == NULL || accessibility == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (item_id == 0U) {
        *accessibility = (sulfur_ui_dropdown_accessibility){
            .has_popup = true, .expanded = sulfur_ui_dropdown_is_open(dropdown),
            .editable = is_typeahead(dropdown), .value_text = dropdown->choice.label,
        };
        return sulfur_ui_control_get_accessibility(&dropdown->binary.control, &accessibility->control);
    }
    const dropdown_row *row = find_row(dropdown->items, item_id);
    if (row == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *accessibility = (sulfur_ui_dropdown_accessibility){
        .has_popup = row->child.modal != NULL, .expanded = sulfur_ui_modal_is_open(row->child.modal),
        .shortcut = row->item.shortcut, .checkable = dropdown->kind == SULFUR_UI_DROPDOWN_MENU &&
            (row->item.flags & SULFUR_UI_DROPDOWN_ITEM_SEPARATOR) == 0U,
        .checked = (row->item.flags & SULFUR_UI_DROPDOWN_ITEM_CHECKED) != 0U,
    };
    return sulfur_ui_control_get_accessibility(&row->binary.control, &accessibility->control);
}

static sulfur_status replace_items(sulfur_ui_dropdown *dropdown,
    const sulfur_ui_dropdown_item *items, size_t count, bool supplied)
{
    if (dropdown == NULL || (count != 0U && items == NULL) || count > SIZE_MAX / sizeof(dropdown_row *)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = dropdown->binary.control.context;
    ++context->operation_depth;
    dropdown_items *list = NULL;
    sulfur_status status = build_items(dropdown, items, count, &list);
    if (status != SULFUR_STATUS_SUCCESS) {
        return end_change(context, status);
    }
    dropdown_items *previous = dropdown->items;
    bool was_open = previous->root.modal->open;
    uint64_t highlighted = previous->root.highlight == NULL ? 0U : previous->root.highlight->item.id;
    dropdown->items = list;
    dropdown->pending = false;
    release_items(previous);
    if (dropdown->kind != SULFUR_UI_DROPDOWN_MENU) {
        dropdown_row *selected = find_row(list, dropdown->choice.item_id);
        if (selected != NULL && !supplied && !dropdown->editing &&
            (selected->item.flags & SULFUR_UI_DROPDOWN_ITEM_SEPARATOR) == 0U) {
            status = commit(dropdown, item_choice(selected), selected->item.icon, false,
                SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
        } else if (!supplied && !dropdown->choice.custom && !dropdown->editing) {
            selected = dropdown->allow_empty ? NULL : step_row(&list->root, NULL, false, 1U);
            status = commit(dropdown, item_choice(selected), selected == NULL ? NULL : selected->item.icon,
                false, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
        } else {
            status = sync_selection(dropdown);
        }
    }
    list->root.highlight = find_row(list, highlighted);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = show_matches(dropdown);
    }
    if (status == SULFUR_STATUS_SUCCESS && was_open) {
        status = open_popup(&list->root);
    }
    return end_change(context, status);
}

sulfur_status sulfur_ui_dropdown_set_items(sulfur_ui_dropdown *dropdown,
    const sulfur_ui_dropdown_item *items, size_t count)
{
    return replace_items(dropdown, items, count, false);
}

sulfur_status sulfur_ui_dropdown_set_item_checked(sulfur_ui_dropdown *dropdown, uint64_t id, bool checked)
{
    if (dropdown == NULL || dropdown->kind != SULFUR_UI_DROPDOWN_MENU) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    dropdown_row *row = find_row(dropdown->items, id);
    if (row == NULL || (row->item.flags & SULFUR_UI_DROPDOWN_ITEM_SEPARATOR) != 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (checked) {
        row->item.flags |= SULFUR_UI_DROPDOWN_ITEM_CHECKED;
    } else {
        row->item.flags &= ~SULFUR_UI_DROPDOWN_ITEM_CHECKED;
    }
    sulfur_ui_control_redraw(&row->binary.control);
    sulfur_ui_notify_dirty(dropdown->binary.control.context);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_dropdown_set_start_item(sulfur_ui_dropdown *dropdown, uint64_t id)
{
    dropdown->start_item = id;
}

sulfur_status sulfur_ui_dropdown_open(sulfur_ui_dropdown *dropdown)
{
    if (dropdown == NULL || dropdown->binary.control.destroying ||
        !sulfur_ui_can_focus(dropdown->binary.control.context, &dropdown->binary.control)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sulfur_ui_dropdown_is_open(dropdown)) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_context *context = dropdown->binary.control.context;
    ++context->operation_depth;
    sulfur_status status = request_items(dropdown);
    if (status == SULFUR_STATUS_SUCCESS && dropdown->start_item != 0) {
        highlight(&dropdown->items->root, find_row(dropdown->items, dropdown->start_item), false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = show_matches(dropdown);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = open_popup(&dropdown->items->root);
    }
    return end_change(context, status);
}

sulfur_status sulfur_ui_dropdown_close(sulfur_ui_dropdown *dropdown)
{
    if (dropdown == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_dropdown_is_open(dropdown)
        ? sulfur_ui_modal_close(dropdown->items->root.modal, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC)
        : SULFUR_STATUS_SUCCESS;
}

bool sulfur_ui_dropdown_is_open(const sulfur_ui_dropdown *dropdown)
{
    return dropdown != NULL && dropdown->items != NULL &&
        sulfur_ui_modal_is_open(dropdown->items->root.modal);
}

sulfur_status sulfur_ui_dropdown_get_popup_bounds(const sulfur_ui_dropdown *dropdown, sulfur_ui_rect *bounds)
{
    return sulfur_ui_dropdown_is_open(dropdown)
        ? sulfur_ui_modal_get_bounds(dropdown->items->root.modal, bounds) : SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_ui_dropdown_set_popup_height(sulfur_ui_dropdown *dropdown, double max_height)
{
    if (dropdown == NULL || !isfinite(max_height) || max_height <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    dropdown_items *list = dropdown->items;
    dropdown->max_height = max_height;
    list->root.modal->max_height = max_height;
    sulfur_status status = sulfur_ui_modal_reposition(list->root.modal);
    for (size_t i = 0U; i < list->count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_modal *child = list->rows[i]->child.modal;
        if (child != NULL) {
            child->max_height = max_height;
            status = sulfur_ui_modal_reposition(child);
        }
    }
    sulfur_ui_notify_dirty(dropdown->binary.control.context);
    return status;
}

sulfur_status sulfur_ui_dropdown_set_popup_svg(sulfur_ui_dropdown *dropdown,
    const sulfur_svg *document, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    if (dropdown == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = dropdown->binary.control.context;
    ++context->operation_depth;
    dropdown_items *list = dropdown->items;
    sulfur_status status = sulfur_ui_modal_set_svg(list->root.modal, document, sizing, nine_slice);
    for (size_t i = 0U; i < list->count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_modal *child = list->rows[i]->child.modal;
        if (child != NULL) {
            status = sulfur_ui_modal_set_svg(child, document, sizing, nine_slice);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        dropdown->popup_svg = document;
        dropdown->popup_sizing = sizing;
        dropdown->popup_slice = nine_slice;
    }
    return end_change(context, status);
}

sulfur_status sulfur_ui_dropdown_set_item_style(sulfur_ui_dropdown *dropdown, const sulfur_ui_style *style)
{
    if (dropdown == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = dropdown->binary.control.context;
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_style_set(&dropdown->binary.control, &dropdown->item_style, style);
    if (status == SULFUR_STATUS_SUCCESS) {
        dropdown_items *list = dropdown->items;
        for (size_t i = 0U; i < list->count; ++i) {
            list->rows[i]->binary.style = dropdown->item_style;
            sulfur_ui_control_invalidate(&list->rows[i]->binary.control);
        }
        list->root.empty->binary.style = dropdown->item_style;
        sulfur_ui_control_invalidate(&list->root.empty->binary.control);
    }
    return end_change(context, status);
}

sulfur_status sulfur_ui_dropdown_set_allow_empty(sulfur_ui_dropdown *dropdown, bool allow)
{
    if (dropdown == NULL || dropdown->kind == SULFUR_UI_DROPDOWN_MENU) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    dropdown->allow_empty = allow;
    if (!allow && dropdown->choice.label == NULL) {
        dropdown_row *row = step_row(&dropdown->items->root, NULL, false, 1U);
        if (row != NULL) {
            return sulfur_ui_dropdown_select(dropdown, row->item.id, true);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_dropdown_select(sulfur_ui_dropdown *dropdown, uint64_t id, bool notify)
{
    if (dropdown == NULL || dropdown->kind == SULFUR_UI_DROPDOWN_MENU || (id == 0U && !dropdown->allow_empty)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    dropdown_row *row = find_row(dropdown->items, id);
    if (id != 0U && (row == NULL || (row->item.flags & SULFUR_UI_DROPDOWN_ITEM_SEPARATOR) != 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = dropdown->binary.control.context;
    ++context->operation_depth;
    sulfur_status status = commit(dropdown, item_choice(row), row == NULL ? NULL : row->item.icon,
        notify, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
    if (status == SULFUR_STATUS_SUCCESS && sulfur_ui_dropdown_is_open(dropdown)) {
        status = show_matches(dropdown);
        if (status == SULFUR_STATUS_SUCCESS && eligible(row)) {
            highlight(&dropdown->items->root, row, true);
        }
    }
    return end_change(context, status);
}

sulfur_status sulfur_ui_dropdown_get_selection(const sulfur_ui_dropdown *dropdown,
    sulfur_ui_dropdown_choice *choice)
{
    if (dropdown == NULL || dropdown->kind == SULFUR_UI_DROPDOWN_MENU || choice == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *choice = dropdown->choice;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_dropdown_set_allow_custom(sulfur_ui_dropdown *dropdown, bool allow)
{
    if (!is_typeahead(dropdown)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    dropdown->allow_custom = allow;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_dropdown_set_filter(sulfur_ui_dropdown *dropdown,
    sulfur_ui_dropdown_filter_function filter, void *user)
{
    if (!is_typeahead(dropdown)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = dropdown->binary.control.context;
    ++context->operation_depth;
    dropdown->filter = filter;
    dropdown->filter_user = user;
    return end_change(context, show_matches(dropdown));
}

sulfur_status sulfur_ui_dropdown_set_query(sulfur_ui_dropdown *dropdown, const char *query)
{
    if (!is_typeahead(dropdown) || query == NULL ||
        !sulfur_ui_can_focus(dropdown->binary.control.context, &dropdown->binary.control)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = dropdown->binary.control.context;
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_text_field_set(&dropdown->field, query, false);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = apply_query(&dropdown->binary.control, query);
    }
    return end_change(context, status);
}

const char *sulfur_ui_dropdown_get_query(const sulfur_ui_dropdown *dropdown)
{
    return is_typeahead(dropdown) && dropdown->editing ? dropdown->field.text : "";
}

sulfur_status sulfur_ui_dropdown_set_async(sulfur_ui_dropdown *dropdown, bool enabled)
{
    if (!is_typeahead(dropdown)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = dropdown->binary.control.context;
    ++context->operation_depth;
    dropdown->asynchronous = enabled;
    dropdown->pending = false;
    sulfur_status status = sulfur_ui_dropdown_is_open(dropdown) ? request_items(dropdown) : SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = show_matches(dropdown);
    }
    return end_change(context, status);
}

sulfur_status sulfur_ui_dropdown_supply(sulfur_ui_dropdown *dropdown, uint64_t request_id,
    const sulfur_ui_dropdown_item *items, size_t count)
{
    if (!is_typeahead(dropdown) || !dropdown->asynchronous) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!sulfur_ui_dropdown_is_open(dropdown) || !dropdown->pending || request_id != dropdown->request_id) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return replace_items(dropdown, items, count, true);
}

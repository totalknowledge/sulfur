#define _POSIX_C_SOURCE 200809L

#include "ui/ui_internal.h"

#include <sulfur/graphics_svg.h>
#include <limits.h>
#include "input/input_codes.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NO_ITEM SIZE_MAX

typedef struct collection_entry {
    sulfur_ui_collection_item item;
    size_t first_child, next, visible, depth;
    bool expanded, requested;
} collection_entry;

typedef struct visible_item {
    size_t entry;
    double offset, extent;
} visible_item;

typedef struct collection_storage {
    collection_entry *entries;
    size_t *order, *buckets;
    size_t length, count, capacity, bucket_count;
    void (*release_data)(void *data);
} collection_storage;

struct sulfur_ui_collection {
    sulfur_ui_binary binary;
    sulfur_ui_collection_configuration config;
    collection_storage store;
    sulfur_ui_selected_ids selection;
    sulfur_pane *viewport;
    sulfur_ui_collection_filter_function filter;
    sulfur_ui_collection_compare_function compare;
    void *view_user;
    char *empty_text;
    visible_item *visible;
    size_t visible_count, visible_capacity;
    double extent;
    uint64_t focused, highlighted, anchor, captured, last_click, last_click_time;
    double press_x, press_y;
    sulfur_ui_content labels[32];
    struct collection_content *custom;
    sulfur_ui_control *model_owner;
    sulfur_status (*model_event)(void *user, const sulfur_ui_collection_event *event);
    void *model_user;
    bool dirty, dragging;
};

typedef struct collection_content {
    struct collection_content *next;
    sulfur_ui_collection *collection;
    sulfur_pane *pane;
    sulfur_pane_lifetime watch;
    uint64_t id;
    bool placed;
} collection_content;

const sulfur_event_type sulfur_ui_collection_event_type = {.size = sizeof(sulfur_ui_collection_event)};

static size_t hash_id(uint64_t id)
{
    id ^= id >> 33U;
    id *= UINT64_C(0xff51afd7ed558ccd);
    return (size_t)(id ^ (id >> 33U));
}

static size_t lookup(const collection_storage *store, uint64_t id)
{
    if (id == 0U || store->bucket_count == 0U) {
        return NO_ITEM;
    }
    size_t mask = store->bucket_count - 1U;
    size_t bucket = hash_id(id) & mask;
    while (store->buckets[bucket] != 0U) {
        size_t index = store->buckets[bucket] - 1U;
        if (store->entries[index].item.id == id) {
            return index;
        }
        bucket = (bucket + 1U) & mask;
    }
    return NO_ITEM;
}

static void index_item(collection_storage *store, size_t index)
{
    size_t mask = store->bucket_count - 1U;
    size_t bucket = hash_id(store->entries[index].item.id) & mask;
    while (store->buckets[bucket] != 0U) {
        bucket = (bucket + 1U) & mask;
    }
    store->buckets[bucket] = index + 1U;
}

static sulfur_status grow_storage(collection_storage *store)
{
    if (store->length < store->capacity) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t capacity = store->capacity == 0U ? 16U : store->capacity * 2U;
    if (capacity <= store->capacity || capacity > SIZE_MAX / sizeof(*store->entries) ||
        capacity > SIZE_MAX / (2U * sizeof(size_t))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    collection_entry *entries = malloc(capacity * sizeof(*entries));
    size_t *order = malloc(capacity * sizeof(*order));
    size_t *buckets = calloc(capacity * 2U, sizeof(*buckets));
    if (entries == NULL || order == NULL || buckets == NULL) {
        free(entries);
        free(order);
        free(buckets);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t count = 0U;
    for (size_t i = 0; i < store->count; ++i) {
        size_t index = store->order[i];
        entries[count] = store->entries[index];
        order[count] = count;
        ++count;
    }
    free(store->entries);
    free(store->order);
    free(store->buckets);
    *store = (collection_storage){entries, order, buckets, count, count, capacity, capacity * 2U,
        store->release_data};
    for (size_t i = 0; i < count; ++i) {
        index_item(store, i);
    }
    return SULFUR_STATUS_SUCCESS;
}

static void free_storage(collection_storage *store)
{
    for (size_t i = 0; i < store->length; ++i) {
        free((void *)store->entries[i].item.text);
        if (store->release_data != NULL) {
            store->release_data(store->entries[i].item.user_data);
        }
    }
    free(store->entries);
    free(store->order);
    free(store->buckets);
    *store = (collection_storage){0};
}

static sulfur_status add_item(collection_storage *store, const sulfur_ui_collection_item *item)
{
    sulfur_status status = grow_storage(store);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    char *name = item->text == NULL ? NULL : strdup(item->text);
    if (item->text != NULL && name == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t index = store->length++;
    store->entries[index] = (collection_entry){.item = *item, .first_child = NO_ITEM, .next = NO_ITEM, .visible = NO_ITEM};
    store->entries[index].item.text = name;
    store->order[store->count++] = index;
    index_item(store, index);
    return SULFUR_STATUS_SUCCESS;
}

static bool valid_item(const sulfur_ui_collection *collection, const collection_storage *store,
    const sulfur_ui_collection_item *item)
{
    return item != NULL && item->id != 0U && item->id != item->parent_id &&
        (item->parent_id == 0U || (collection->config.tree && lookup(store, item->parent_id) != NO_ITEM)) &&
        isfinite(item->extent) && item->extent >= 0 && item->extent <= INT32_MAX &&
        (item->content == NULL || (item->content != collection->viewport && item->content->window == NULL &&
            item->content->virtual_target == NULL && item->content->layout_modal == NULL));
}

static sulfur_status queue_collection(sulfur_ui_collection *collection, const collection_entry *entry,
    sulfur_ui_collection_event_kind kind, sulfur_ui_activation_source source)
{
    sulfur_ui_control *control = collection->model_owner == NULL ? &collection->binary.control : collection->model_owner;
    sulfur_ui_collection_event event = {.context_id = control->context->config.context_id, .control_id = control->id,
        .item_id = entry == NULL ? 0 : entry->item.id, .parent_id = entry == NULL ? 0 : entry->item.parent_id,
        .value = entry == NULL ? 0 : entry->item.value, .kind = kind, .source = source,
        .checked = entry != NULL && (entry->item.flags & SULFUR_UI_ITEM_CHECKED) != 0,
        .selected = entry != NULL && sulfur_ui_selection_ids_contains(&collection->selection, entry->item.id)};
    return collection->model_event != NULL ? collection->model_event(collection->model_user, &event) :
        sulfur_event_enqueue(control->context->config.events, &sulfur_ui_collection_event_type, &event);
}

static void mark_collection(sulfur_ui_collection *collection, bool reshape)
{
    collection->dirty |= reshape;
    sulfur_ui_control_redraw(collection->model_owner == NULL ? &collection->binary.control : collection->model_owner);
}

static sulfur_status finish(sulfur_ui_collection *collection, sulfur_status status)
{
    sulfur_ui_context *context = collection->binary.control.context;
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

static void merge_order(sulfur_ui_collection *collection, size_t *view, size_t *scratch, size_t left, size_t right)
{
    if (right - left < 2) {
        return;
    }
    size_t middle = left + (right - left) / 2U;
    merge_order(collection, view, scratch, left, middle);
    merge_order(collection, view, scratch, middle, right);
    size_t a = left, b = middle;
    for (size_t i = left; i < right; ++i) {
        bool use_a = b == right || (a < middle && collection->compare(
            &collection->store.entries[view[a]].item, &collection->store.entries[view[b]].item,
            collection->view_user) <= 0);
        scratch[i] = use_a ? view[a++] : view[b++];
    }
    memcpy(view + left, scratch + left, (right - left) * sizeof(*view));
}

static sulfur_status rebuild(sulfur_ui_collection *collection)
{
    if (!collection->dirty) {
        return SULFUR_STATUS_SUCCESS;
    }
    collection_storage *store = &collection->store;
    if (collection->visible_capacity < store->count) {
        if (store->capacity > SIZE_MAX / sizeof(*collection->visible)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        visible_item *items = realloc(collection->visible, store->capacity * sizeof(*items));
        if (items == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        collection->visible_capacity = store->capacity;
        collection->visible = items;
    }
    size_t *ordered = store->order;
    if (collection->compare != NULL && store->count > 1U) {
        ordered = malloc(store->count * 2U * sizeof(*ordered));
        if (ordered == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(ordered, store->order, store->count * sizeof(*ordered));
        merge_order(collection, ordered, ordered + store->count, 0, store->count);
    }
    for (size_t i = 0; i < store->length; ++i) {
        store->entries[i].first_child = store->entries[i].next = store->entries[i].visible = NO_ITEM;
    }
    size_t root = NO_ITEM;
    for (size_t i = store->count; i > 0U; --i) {
        size_t index = ordered[i - 1U];
        collection_entry *entry = &store->entries[index];
        size_t parent = lookup(store, entry->item.parent_id);
        size_t *head = parent == NO_ITEM ? &root : &store->entries[parent].first_child;
        entry->next = *head;
        *head = index;
    }
    if (ordered != store->order) {
        free(ordered);
    }
    collection->visible_count = 0;
    collection->extent = 0;
    size_t depth = 0;
    while (root != NO_ITEM) {
        collection_entry *entry = &store->entries[root];
        bool matches = collection->filter == NULL || collection->filter(&entry->item, collection->view_user);
        if (matches) {
            double extent = entry->item.extent > 0 ? entry->item.extent : collection->config.item_extent;
            entry->depth = depth;
            entry->visible = collection->visible_count;
            collection->visible[collection->visible_count++] = (visible_item){root, collection->extent, extent};
            collection->extent += extent + collection->config.spacing;
            if (entry->expanded && entry->first_child != NO_ITEM) {
                root = entry->first_child;
                ++depth;
                continue;
            }
        }
        while (entry->next == NO_ITEM && depth > 0U) {
            --depth;
            entry = &store->entries[lookup(store, entry->item.parent_id)];
        }
        root = entry->next;
    }
    if (collection->visible_count > 0) {
        collection->extent -= collection->config.spacing;
    }
    collection->extent = fmin(INT32_MAX, collection->extent);
    collection->dirty = false;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_ui_rect viewport_bounds(const sulfur_ui_collection *collection)
{
    sulfur_layout_rect r = collection->viewport->layout_content;
    return (sulfur_ui_rect){r.x, r.y, r.width, r.height};
}

static sulfur_ui_rect row_bounds(const sulfur_ui_collection *collection, size_t position)
{
    visible_item item = collection->visible[position];
    sulfur_ui_rect rect = viewport_bounds(collection);
    if (collection->config.horizontal) {
        rect.x += item.offset - collection->viewport->scroll.x;
        rect.width = item.extent;
    } else {
        rect.y += item.offset - collection->viewport->scroll.y;
        rect.height = item.extent;
    }
    return rect;
}

static size_t find_interval(const visible_item *items, size_t count, double offset)
{
    size_t first = 0, end = count;
    while (first < end) {
        size_t middle = first + (end - first) / 2U;
        visible_item item = items[middle];
        if (item.offset + item.extent <= offset) {
            first = middle + 1U;
        } else {
            end = middle;
        }
    }
    return first;
}

static size_t find_visible(const sulfur_ui_collection *collection, double offset)
{
    return find_interval(collection->visible, collection->visible_count, offset);
}

static void scope_content(sulfur_pane *pane, sulfur_ui_control *owner)
{
    for (size_t i = 0; i < pane->child_count; ++i) {
        sulfur_pane_child *child = &pane->children[i].child;
        if (child->pane != NULL) {
            scope_content(child->pane, owner);
        } else {
            child->control->viewport_owner = owner;
        }
    }
}

static void content_destroyed(void *user)
{
    collection_content *content = user;
    size_t index = lookup(&content->collection->store, content->id);
    if (index != NO_ITEM) {
        content->collection->store.entries[index].item.content = NULL;
    }
    scope_content(content->pane, NULL);
    sulfur_ui_resort(content->collection->binary.control.context);
    content->pane = NULL;
    mark_collection(content->collection, false);
}

static void lose_content(sulfur_ui_collection *collection, uint64_t id)
{
    collection_content **link = &collection->custom;
    while (*link != NULL && (*link)->id != id) {
        link = &(*link)->next;
    }
    if (*link == NULL) {
        return;
    }
    collection_content *content = *link;
    *link = content->next;
    sulfur_pane *pane = content->pane;
    if (pane != NULL) {
        scope_content(pane, NULL);
        sulfur_ui_resort(collection->binary.control.context);
        sulfur_pane_set_tab_inactive(pane, false);
        sulfur_pane_lifetime **watch = &pane->lifetime;
        while (*watch != NULL && *watch != &content->watch) {
            watch = &(*watch)->next;
        }
        if (*watch != NULL) {
            *watch = (*watch)->next;
        }
        for (size_t i = 0; i < collection->viewport->child_count; ++i) {
            if (collection->viewport->children[i].child.pane == pane) {
                (void)sulfur_pane_remove_child(collection->viewport, i);
                break;
            }
        }
    }
    free(content);
}

static sulfur_status save_content(sulfur_ui_collection *collection, const sulfur_ui_collection_item *item)
{
    if (item->content == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    for (collection_content *c = collection->custom; c != NULL; c = c->next) {
        if (c->pane == item->content) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    collection_content *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *created = (collection_content){.next = collection->custom, .collection = collection,
        .pane = item->content, .id = item->id,
        .watch = {.next = item->content->lifetime, .destroyed = content_destroyed, .user = created}};
    item->content->lifetime = &created->watch;
    scope_content(created->pane, &collection->binary.control);
    sulfur_ui_resort(collection->binary.control.context);
    collection->custom = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status arrange_collection(sulfur_ui_collection *collection)
{
    sulfur_status status = rebuild(collection);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_control *control = &collection->binary.control;
    sulfur_ui_insets p = sulfur_ui_control_padding(control);
    sulfur_ui_rect r = control->bounds;
    sulfur_pane *viewport = collection->viewport;
    sulfur_pane_layout layout = viewport->layout;
    double width = collection->config.horizontal ? collection->extent : 0;
    double height = collection->config.horizontal ? 0 : collection->extent;
    if (layout.preferred_width != width || layout.preferred_height != height) {
        layout.preferred_width = width;
        layout.preferred_height = height;
        status = sulfur_pane_set_layout(viewport, &layout);
    }
    sulfur_layout_rect outer = {r.x + p.left, r.y + p.top,
        fmax(0, r.width - p.left - p.right), fmax(0, r.height - p.top - p.bottom)};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_arrange(viewport, outer);
    }
    for (collection_content *c = collection->custom; status == SULFUR_STATUS_SUCCESS && c != NULL; c = c->next) {
        if (c->pane == NULL) {
            continue;
        }
        size_t index = lookup(&collection->store, c->id);
        size_t pos = index == NO_ITEM ? NO_ITEM : collection->store.entries[index].visible;
        sulfur_ui_rect rect = viewport_bounds(collection);
        if (pos == NO_ITEM) {
            if (c->placed) {
                sulfur_pane_set_tab_inactive(c->pane, true);
            }
            continue;
        }
        visible_item row = collection->visible[pos];
        sulfur_layout_item item = {.absolute = true,
            .width = {SULFUR_LAYOUT_SIZE_FIXED, collection->config.horizontal ? row.extent : rect.width},
            .height = {SULFUR_LAYOUT_SIZE_FIXED, collection->config.horizontal ? rect.height : row.extent},
            .x = collection->config.horizontal ? row.offset : 0,
            .y = collection->config.horizontal ? 0 : row.offset};
        size_t position = 0U;
        while (position < viewport->child_count && viewport->children[position].child.pane != c->pane) {
            ++position;
        }
        if (position == viewport->child_count ||
            memcmp(&item, &viewport->children[position].child.item, sizeof item) != 0) {
            status = sulfur_pane_insert_pane(viewport, c->pane, position, &item);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_pane_set_tab_inactive(c->pane, false);
            c->placed = true;
        }
    }
    return status == SULFUR_STATUS_SUCCESS ? sulfur_pane_resolve_layout(viewport) : status;
}

static bool eligible(const collection_entry *entry)
{
    return (entry->item.flags & SULFUR_UI_ITEM_DISABLED) == 0U;
}

static sulfur_status select_entry(sulfur_ui_collection *collection, size_t index, bool selected, bool exclusive,
    sulfur_ui_activation_source source)
{
    collection_entry *entry = &collection->store.entries[index];
    if (!eligible(entry) || (!selected && !collection->config.allow_empty &&
        collection->selection.count == 1U && sulfur_ui_selection_ids_contains(&collection->selection, entry->item.id))) {
        return SULFUR_STATUS_SUCCESS;
    }
    bool changed = false;
    sulfur_status status = sulfur_ui_selection_ids_set(&collection->selection, entry->item.id,
        selected, exclusive || !collection->config.multiple, &changed);
    if (status == SULFUR_STATUS_SUCCESS && changed) {
        mark_collection(collection, false);
        status = queue_collection(collection, entry, SULFUR_UI_COLLECTION_SELECTION_CHANGED, source);
    }
    return status;
}

static sulfur_status select_range(sulfur_ui_collection *collection, size_t target, sulfur_ui_activation_source source)
{
    size_t index = lookup(&collection->store, collection->anchor);
    if (index == NO_ITEM || collection->store.entries[index].visible == NO_ITEM || !collection->config.multiple) {
        return select_entry(collection, target, true, true, source);
    }
    size_t a = collection->store.entries[index].visible, b = collection->store.entries[target].visible;
    size_t first = a < b ? a : b, last = a < b ? b : a;
    uint64_t *ids = malloc((last - first + 1U) * sizeof(*ids));
    if (ids == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t count = 0;
    for (size_t i = first; i <= last; ++i) {
        collection_entry *entry = &collection->store.entries[collection->visible[i].entry];
        if (eligible(entry)) {
            ids[count++] = entry->item.id;
        }
    }
    bool changed;
    sulfur_status status = sulfur_ui_selection_ids_replace(&collection->selection, ids, count, &changed);
    if (status == SULFUR_STATUS_SUCCESS && changed) {
        mark_collection(collection, false);
        status = queue_collection(collection, &collection->store.entries[target], SULFUR_UI_COLLECTION_SELECTION_CHANGED, source);
    }
    return status;
}

static sulfur_status ensure_required(sulfur_ui_collection *collection)
{
    if (!collection->config.allow_empty && collection->selection.count == 0U) {
        for (size_t i = 0; i < collection->store.count; ++i) {
            size_t index = collection->store.order[i];
            if (eligible(&collection->store.entries[index])) {
                return select_entry(collection, index, true, true, SULFUR_UI_SOURCE_PROGRAMMATIC);
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status reveal_item(sulfur_ui_collection *collection, size_t index)
{
    collection_entry *entry = &collection->store.entries[index];
    if (entry->visible == NO_ITEM) {
        return SULFUR_STATUS_SUCCESS;
    }
    visible_item item = collection->visible[entry->visible];
    sulfur_pane *viewport = collection->viewport;
    bool horizontal = collection->config.horizontal;
    double offset = horizontal ? viewport->scroll.x : viewport->scroll.y;
    double span = horizontal ? viewport->layout_content.width : viewport->layout_content.height;
    double next = item.offset < offset || item.extent > span ? item.offset
        : fmax(offset, item.offset + item.extent - span);
    return sulfur_pane_set_scroll(viewport, horizontal ? next : 0, horizontal ? 0 : next);
}

static bool expandable(const collection_entry *entry)
{
    return entry->first_child != NO_ITEM || (entry->item.flags & (SULFUR_UI_ITEM_BRANCH | SULFUR_UI_ITEM_LAZY)) != 0U;
}

static sulfur_status expand_entry(sulfur_ui_collection *collection, size_t index, bool expanded,
    sulfur_ui_activation_source source)
{
    collection_entry *entry = &collection->store.entries[index];
    if (!expandable(entry)) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (sulfur_ui_expansion_set(&entry->expanded, expanded)) {
        mark_collection(collection, true);
        status = queue_collection(collection, entry,
            expanded ? SULFUR_UI_COLLECTION_EXPANDED : SULFUR_UI_COLLECTION_COLLAPSED, source);
    }
    if (status == SULFUR_STATUS_SUCCESS && expanded && !entry->requested &&
        (entry->item.flags & SULFUR_UI_ITEM_LAZY) != 0U && entry->first_child == NO_ITEM) {
        status = queue_collection(collection, entry, SULFUR_UI_COLLECTION_REQUEST_CHILDREN, source);
        entry->requested = status == SULFUR_STATUS_SUCCESS;
    }
    return status;
}

static size_t hit_item(const sulfur_ui_collection *collection, double x, double y)
{
    sulfur_ui_rect r = viewport_bounds(collection);
    if (x < r.x || y < r.y || x >= r.x + r.width || y >= r.y + r.height) {
        return NO_ITEM;
    }
    bool horizontal = collection->config.horizontal;
    double offset = horizontal ? x - r.x + collection->viewport->scroll.x : y - r.y + collection->viewport->scroll.y;
    size_t pos = find_visible(collection, offset);
    return pos < collection->visible_count && offset >= collection->visible[pos].offset
        ? collection->visible[pos].entry : NO_ITEM;
}

static void pointer_position(sulfur_ui_control *control, double x, double y)
{
    sulfur_ui_collection *collection = (sulfur_ui_collection *)control->binary;
    if (arrange_collection(collection) != SULFUR_STATUS_SUCCESS) {
        return;
    }
    size_t index = hit_item(collection, x, y);
    uint64_t id = index == NO_ITEM ? 0 : collection->store.entries[index].item.id;
    if (id != collection->highlighted) {
        collection->highlighted = id;
        mark_collection(collection, false);
    }
}

static void pointer_left(sulfur_ui_control *control)
{
    sulfur_ui_collection *collection = (sulfur_ui_collection *)control->binary;
    collection->highlighted = 0;
}

static sulfur_status move_entry(sulfur_ui_collection *collection, size_t index, uint64_t parent, uint64_t before,
    sulfur_ui_activation_source source)
{
    collection_storage *store = &collection->store;
    if (before == store->entries[index].item.id) {
        return SULFUR_STATUS_SUCCESS;
    }
    for (uint64_t p = parent; p != 0;) {
        size_t ancestor = lookup(store, p);
        if (ancestor == NO_ITEM || ancestor == index || !collection->config.tree) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        p = store->entries[ancestor].item.parent_id;
    }
    size_t before_index = before == 0 ? NO_ITEM : lookup(store, before);
    if (before != 0 && (before_index == NO_ITEM || store->entries[before_index].item.parent_id != parent)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t start = 0, dest = store->count;
    for (size_t i = 0; i < store->count; ++i) {
        if (store->order[i] == index) start = i;
        if (store->order[i] == before_index) dest = i;
    }
    if (dest > start) --dest;
    if (start == dest && store->entries[index].item.parent_id == parent) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (dest < start) {
        memmove(store->order + dest + 1U, store->order + dest, (start - dest) * sizeof(*store->order));
    } else if (dest > start) {
        memmove(store->order + start, store->order + start + 1U, (dest - start) * sizeof(*store->order));
    }
    store->order[dest] = index;
    store->entries[index].item.parent_id = parent;
    mark_collection(collection, true);
    return queue_collection(collection, &store->entries[index], SULFUR_UI_COLLECTION_REORDERED, source);
}

static double indicator_x(const sulfur_ui_collection *collection, const collection_entry *entry, sulfur_ui_rect row)
{
    return row.x + 8 + (collection->config.tree ? entry->depth * collection->config.indentation : 0);
}

static sulfur_status collection_interact(sulfur_ui_control *control,
    const sulfur_ui_interaction *event, bool *handled)
{
    sulfur_ui_collection *collection = (sulfur_ui_collection *)control->binary;
    if (event->kind == SULFUR_UI_INTERACTION_CANCEL || event->kind == SULFUR_UI_INTERACTION_CONTACT_CANCEL) {
        collection->captured = 0;
        collection->dragging = false;
        mark_collection(collection, false);
        *handled = true;
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = arrange_collection(collection);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t index = hit_item(collection, event->x, event->y);
    if (event->kind == SULFUR_UI_INTERACTION_BEGIN) {
        if (index != NO_ITEM && eligible(&collection->store.entries[index])) {
            collection->captured = collection->store.entries[index].item.id;
            collection->press_x = event->x;
            collection->press_y = event->y;
            *handled = true;
        }
        return SULFUR_STATUS_SUCCESS;
    }
    size_t grabbed = lookup(&collection->store, collection->captured);
    if (grabbed == NO_ITEM) {
        return SULFUR_STATUS_SUCCESS;
    }
    *handled = true;
    if (event->kind == SULFUR_UI_INTERACTION_MOVE) {
        collection->dragging |= collection->config.drag_reorder &&
            hypot(event->x - collection->press_x, event->y - collection->press_y) >= 6;
        if (collection->dragging) {
            pointer_position(control, event->x, event->y);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    bool dragging = collection->dragging;
    collection->dragging = false;
    collection->captured = 0;
    if (index == NO_ITEM || !eligible(&collection->store.entries[index])) {
        return SULFUR_STATUS_SUCCESS;
    }
    collection_entry *entry = &collection->store.entries[index];
    sulfur_ui_rect rect = row_bounds(collection, entry->visible);
    double indicator = indicator_x(collection, entry, rect);
    if (dragging && index != grabbed) {
        bool child_drop = collection->config.tree && expandable(entry) && event->x >= indicator + 28;
        return move_entry(collection, grabbed, child_drop ? entry->item.id : entry->item.parent_id,
            child_drop ? 0 : entry->item.id, event->source);
    }
    if (index != grabbed) {
        return SULFUR_STATUS_SUCCESS;
    }
    collection->focused = entry->item.id;
    if (collection->config.tree && event->x < indicator + 16 && expandable(entry)) {
        return expand_entry(collection, index, !entry->expanded, event->source);
    }
    double checkbox = indicator + (collection->config.tree ? 17 : 0);
    if ((entry->item.flags & SULFUR_UI_ITEM_CHECKBOX) != 0U && event->x < checkbox + 16) {
        entry->item.flags ^= SULFUR_UI_ITEM_CHECKED;
        mark_collection(collection, false);
        return queue_collection(collection, entry, SULFUR_UI_COLLECTION_CHECK_CHANGED, event->source);
    }
    if (control->context->shift_down && collection->config.multiple) {
        status = select_range(collection, index, event->source);
    } else {
        bool multiple = collection->config.multiple;
        bool selected = sulfur_ui_selection_ids_contains(&collection->selection, entry->item.id);
        collection->anchor = entry->item.id;
        status = select_entry(collection, index, !multiple || !selected, !multiple, event->source);
    }
    bool twice = collection->last_click == entry->item.id && event->timestamp > collection->last_click_time &&
        event->timestamp - collection->last_click_time <= UINT64_C(450000000);
    collection->last_click = twice ? 0 : entry->item.id;
    collection->last_click_time = event->timestamp;
    if (status == SULFUR_STATUS_SUCCESS && (collection->config.activation == SULFUR_UI_COLLECTION_SINGLE_CLICK ||
        (twice && collection->config.activation == SULFUR_UI_COLLECTION_DOUBLE_CLICK))) {
        status = queue_collection(collection, entry, SULFUR_UI_COLLECTION_ACTIVATED, event->source);
    }
    mark_collection(collection, false);
    return status;
}

static sulfur_status collection_input(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    sulfur_ui_collection *collection = (sulfur_ui_collection *)control->binary;
    sulfur_status status = arrange_collection(collection);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (event->kind == SULFUR_INPUT_SCROLLED && isfinite(event->value)) {
        double delta = event->value * collection->config.item_extent;
        *handled = sulfur_pane_scroll_by(collection->viewport, !collection->config.horizontal, delta) != delta;
        if (*handled) mark_collection(collection, false);
        return SULFUR_STATUS_SUCCESS;
    }
    bool controller = source == SULFUR_UI_SOURCE_CONTROLLER;
    if (collection->visible_count == 0 || (controller ? event->kind != SULFUR_INPUT_BUTTON_PRESSED
        : event->kind != SULFUR_INPUT_KEY_PRESSED && event->kind != SULFUR_INPUT_KEY_REPEATED)) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_ui_input_bindings *keys = &control->context->config.bindings;
    size_t current = lookup(&collection->store, collection->focused);
    size_t position = current == NO_ITEM ? NO_ITEM : collection->store.entries[current].visible;
    if (position == NO_ITEM) {
        current = collection->visible[0].entry;
    }
    collection_entry *entry = &collection->store.entries[current];
    bool left = code == (controller ? BTN_DPAD_LEFT : keys->left);
    bool right = code == (controller ? BTN_DPAD_RIGHT : keys->right);
    bool prev = code == (controller ? BTN_DPAD_UP : keys->up) || (collection->config.horizontal && left);
    bool next = code == (controller ? BTN_DPAD_DOWN : keys->down) || (collection->config.horizontal && right);
    if (controller) {
        prev |= code != 0 && code == keys->controller_selection_previous;
        next |= code != 0 && code == keys->controller_selection_next;
    }
    bool activate = code == (controller ? (keys->controller_activate == 0 ? BTN_SOUTH : keys->controller_activate)
        : keys->enter);
    if (activate || (!controller && code == keys->space)) {
        *handled = true;
        if (!eligible(entry)) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (activate) {
            return queue_collection(collection, entry, SULFUR_UI_COLLECTION_ACTIVATED, source);
        }
        return select_entry(collection, current, !sulfur_ui_selection_ids_contains(&collection->selection, entry->item.id),
            false, source);
    }
    if (collection->config.tree && (left || right)) {
        *handled = true;
        if (right && expandable(entry) && !entry->expanded) {
            return expand_entry(collection, current, true, source);
        }
        if (left && entry->expanded) {
            return expand_entry(collection, current, false, source);
        }
        if (right && entry->first_child != NO_ITEM && collection->store.entries[entry->first_child].visible != NO_ITEM) {
            current = entry->first_child;
        } else if (left && entry->item.parent_id != 0U) {
            current = lookup(&collection->store, entry->item.parent_id);
        }
    } else if (prev || next || (!controller && (code == keys->home || code == keys->end))) {
        *handled = true;
        size_t count = collection->visible_count;
        if (!controller && code == keys->end) {
            position = count - 1U;
            prev = true;
        } else if (code == keys->home || position == NO_ITEM) {
            position = 0;
            prev = false;
        } else if (prev && position > 0) {
            --position;
        } else if (next && position + 1 < count) {
            ++position;
        }
        while (!eligible(&collection->store.entries[collection->visible[position].entry])) {
            if ((prev && position == 0) || (!prev && position + 1U == count)) {
                return SULFUR_STATUS_SUCCESS;
            }
            position = prev ? position - 1U : position + 1U;
        }
        current = collection->visible[position].entry;
    } else {
        return SULFUR_STATUS_SUCCESS;
    }
    entry = &collection->store.entries[current];
    if (eligible(entry)) {
        collection->focused = entry->item.id;
        mark_collection(collection, false);
        if ((event->modifiers & SULFUR_INPUT_MOD_SHIFT) != 0U && collection->config.multiple) {
            status = select_range(collection, current, source);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = reveal_item(collection, current);
    }
    return status;
}

static sulfur_status draw_row(sulfur_ui_collection *collection, size_t pos, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_control *control = &collection->binary.control;
    collection_entry *entry = &collection->store.entries[collection->visible[pos].entry];
    const sulfur_ui_collection_item *item = &entry->item;
    sulfur_ui_rect rect = row_bounds(collection, pos);
    bool selected = sulfur_ui_selection_ids_contains(&collection->selection, item->id);
    bool focus = control->focused && item->id == collection->focused;
    sulfur_ui_visual visual = {.enabled = control->enabled && eligible(entry), .selected = selected,
        .hovered = control->context->hovered == control && item->id == collection->highlighted,
        .pressed = collection->captured == item->id, .focus_visible = focus};
    sulfur_ui_style_values style;
    sulfur_ui_style_resolve(control->context->theme, control->style, &visual, &style);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    bool painted;
    status = sulfur_ui_artwork_draw(&collection->binary, SULFUR_UI_ARTWORK_TRACK, &visual, rect, target,
        scale, style.opacity, &painted);
    if (status == SULFUR_STATUS_SUCCESS && !painted &&
        (selected || visual.hovered || (collection->config.alternating && pos % 2U != 0U))) {
        sulfur_graphics_color fill = style.background;
        fill.alpha *= (float)style.opacity * (selected || visual.hovered ? 1 : 0.52f);
        status = sulfur_graphics_fill_rect(target, (float)rect.x, (float)rect.y, (float)rect.width,
            (float)rect.height, fill);
    }
    if (status == SULFUR_STATUS_SUCCESS && selected) {
        status = sulfur_ui_artwork_draw(&collection->binary, SULFUR_UI_ARTWORK_SELECTION_MARK,
            &visual, rect, target, scale, style.opacity, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS && item->content != NULL) {
        status = sulfur_pane_draw_background(item->content, target);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        double start = indicator_x(collection, entry, rect);
        sulfur_graphics_color color = style.text;
        color.alpha *= (float)style.opacity;
        float center = (float)(rect.y + rect.height / 2);
        if (collection->config.tree && collection->config.connectors && entry->depth > 0) {
            sulfur_graphics_color line = style.border;
            status = sulfur_graphics_stroke_line(target, (float)start - 8, (float)rect.y,
                (float)start - 8, center, 1, line);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_stroke_line(target, (float)start - 8, center, (float)start, center, 1, line);
            }
        }
        if (collection->config.tree && status == SULFUR_STATUS_SUCCESS && expandable(entry)) {
            sulfur_ui_visual branch = visual;
            branch.selected = entry->expanded;
            status = sulfur_ui_artwork_draw(&collection->binary, SULFUR_UI_ARTWORK_INDICATOR, &branch,
                (sulfur_ui_rect){start, center - 6, 12, 12}, target, scale, style.opacity, &painted);
            if (status == SULFUR_STATUS_SUCCESS && !painted) {
                status = sulfur_ui_draw_disclosure(target, (sulfur_ui_rect){start, center - 6, 12, 12},
                    entry->expanded ? 1.0 : 0.0, color);
            }
        }
        start += collection->config.tree ? 17 : 0;
        if (status == SULFUR_STATUS_SUCCESS && (item->flags & SULFUR_UI_ITEM_CHECKBOX) != 0U) {
            status = sulfur_graphics_stroke_rect(target, (float)start, center - 6, 12, 12, 1, color);
            if (status == SULFUR_STATUS_SUCCESS && (item->flags & SULFUR_UI_ITEM_CHECKED) != 0U) {
                status = sulfur_graphics_fill_rect(target, (float)start + 3, center - 3, 6, 6, color);
            }
            start += 17;
        }
        sulfur_ui_content *label = &collection->labels[pos % (sizeof collection->labels / sizeof collection->labels[0])];
        const sulfur_svg *icon = item->icon == NULL ? (expandable(entry)
            ? collection->config.branch_icon : collection->config.leaf_icon) : item->icon;
        if (label->icon_svg != icon) {
            sulfur_ui_content_release_texture(label);
            label->icon_svg = icon;
        }
        label->text = (char *)item->text;
        label->image_texture = item->image;
        label->image_region = item->region;
        label->image_width = 18;
        label->image_height = 18;
        label->content_layout = SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT;
        label->vertical_alignment = SULFUR_UI_ALIGN_CENTER;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_content_draw(control, label,
                (sulfur_ui_rect){start, rect.y, fmax(0, rect.x + rect.width - start - 4), rect.height},
                (sulfur_ui_insets){0}, target, scale, &style);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && collection->config.render_item != NULL) {
        float previous[4];
        status = sulfur_graphics_get_clip_mapped(target, previous, previous + 1, previous + 2, previous + 3);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        double x = fmax(rect.x, previous[0]), y = fmax(rect.y, previous[1]);
        status = sulfur_graphics_set_clip_mapped(target, (float)x, (float)y,
            (float)fmax(0, fmin(rect.x + rect.width, previous[0] + previous[2]) - x),
            (float)fmax(0, fmin(rect.y + rect.height, previous[1] + previous[3]) - y));
        if (status == SULFUR_STATUS_SUCCESS) {
            status = collection->config.render_item(item, target, rect, scale, collection->config.render_user);
        }
        sulfur_status restored = sulfur_graphics_set_clip_mapped(target, previous[0], previous[1], previous[2], previous[3]);
        if (status == SULFUR_STATUS_SUCCESS) status = restored;
    }
    if (status == SULFUR_STATUS_SUCCESS && collection->config.separators) {
        float x = (float)(rect.x + (collection->config.horizontal ? rect.width - 1 : 0));
        float y = (float)(rect.y + (collection->config.horizontal ? 0 : rect.height - 1));
        status = sulfur_graphics_fill_rect(target, x, y, (float)(collection->config.horizontal ? 1 : rect.width),
            (float)(collection->config.horizontal ? rect.height : 1), style.border);
    }
    if (status == SULFUR_STATUS_SUCCESS && (focus || (collection->dragging && item->id == collection->highlighted)) &&
        rect.width > 2 && rect.height > 2) {
        status = sulfur_ui_artwork_draw(&collection->binary, SULFUR_UI_ARTWORK_FOCUS, &visual, rect,
            target, scale, style.opacity, &painted);
        if (status == SULFUR_STATUS_SUCCESS && !painted) {
            status = sulfur_graphics_stroke_rect(target, (float)rect.x + 1, (float)rect.y + 1,
                (float)rect.width - 2, (float)rect.height - 2, 1, style.focus);
        }
    }
    return status;
}

static sulfur_status collection_render(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_collection *collection = (sulfur_ui_collection *)control->binary;
    sulfur_status status = arrange_collection(collection);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_visual visual = sulfur_ui_control_visual(control, false, false);
    sulfur_ui_style_values style;
    sulfur_ui_style_resolve(control->context->theme, control->style, &visual, &style);
    bool painted;
    status = sulfur_ui_artwork_draw(&collection->binary, SULFUR_UI_ARTWORK_BACKGROUND, &visual,
        control->bounds, target, scale, style.opacity, &painted);
    if (status == SULFUR_STATUS_SUCCESS && !painted) {
        status = sulfur_ui_indicator_draw_surface(control->bounds, style.radius, 1, &style, target);
    }
    float old[4];
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_get_clip_mapped(target, old, old + 1, old + 2, old + 3);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_rect bounds = viewport_bounds(collection);
    double x = fmax(bounds.x, old[0]), y = fmax(bounds.y, old[1]);
    status = sulfur_graphics_set_clip_mapped(target, (float)x, (float)y,
        (float)fmax(0, fmin(bounds.x + bounds.width, old[0] + old[2]) - x),
        (float)fmax(0, fmin(bounds.y + bounds.height, old[1] + old[3]) - y));
    bool horizontal = collection->config.horizontal;
    double offset = horizontal ? collection->viewport->scroll.x : collection->viewport->scroll.y;
    double end = offset + (horizontal ? bounds.width : bounds.height);
    for (size_t pos = find_visible(collection, offset); status == SULFUR_STATUS_SUCCESS &&
         pos < collection->visible_count && collection->visible[pos].offset < end; ++pos) {
        status = draw_row(collection, pos, target, scale);
    }
    if (status == SULFUR_STATUS_SUCCESS && collection->visible_count == 0 && collection->empty_text != NULL) {
        sulfur_ui_content label = {.text = collection->empty_text, .horizontal_alignment = SULFUR_UI_ALIGN_CENTER,
            .vertical_alignment = SULFUR_UI_ALIGN_CENTER};
        status = sulfur_ui_content_draw(control, &label, bounds, (sulfur_ui_insets){0}, target, scale, &style);
    }
    sulfur_status restored = sulfur_graphics_set_clip_mapped(target, old[0], old[1], old[2], old[3]);
    if (status == SULFUR_STATUS_SUCCESS) status = restored;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_artwork_draw(&collection->binary, SULFUR_UI_ARTWORK_OVERLAY,
            &visual, control->bounds, target, scale, style.opacity, NULL);
    }
    return status;
}

static sulfur_status collection_measure(const sulfur_ui_control *control, double *width, double *height)
{
    const sulfur_ui_collection *collection = (const sulfur_ui_collection *)control->binary;
    *width = 240;
    *height = collection->config.horizontal ? 70 : collection->config.item_extent * 6.0;
    return SULFUR_STATUS_SUCCESS;
}

static void collection_bounds(sulfur_ui_control *control)
{
    sulfur_ui_collection *collection = (sulfur_ui_collection *)control->binary;
    if (collection->viewport != NULL) {
        sulfur_status status = arrange_collection(collection);
        if (status != SULFUR_STATUS_SUCCESS) control->context->last_error = status;
    }
}

static void collection_release_graphics(sulfur_ui_control *control)
{
    sulfur_ui_collection *collection = (sulfur_ui_collection *)control->binary;
    for (size_t i = 0; i < sizeof collection->labels / sizeof collection->labels[0]; ++i) {
        sulfur_ui_content_release_texture(&collection->labels[i]);
    }
    sulfur_ui_binary_release_graphics(control);
}

static void collection_destroy(sulfur_ui_control *control)
{
    sulfur_ui_collection *collection = (sulfur_ui_collection *)control->binary;
    collection_release_graphics(control);
    while (collection->custom != NULL) {
        lose_content(collection, collection->custom->id);
    }
    sulfur_pane_destroy(collection->viewport);
    free_storage(&collection->store);
    free(collection->visible);
    free(collection->selection.ids);
    free(collection->empty_text);
    sulfur_ui_binary_destroy(control);
}

static const sulfur_ui_control_ops collection_ops = {
    .destroy = collection_destroy, .release_graphics = collection_release_graphics,
    .measure = collection_measure, .bounds_changed = collection_bounds,
    .render = collection_render, .interact = collection_interact, .input = collection_input,
    .pointer_moved = pointer_position, .pointer_left = pointer_left,
};

sulfur_status sulfur_ui_collection_create(sulfur_ui_context *context,
    const sulfur_ui_collection_configuration *config, sulfur_ui_collection **collection)
{
    if (context == NULL || collection == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *collection = NULL;
    sulfur_ui_collection_configuration values = config == NULL ? (sulfur_ui_collection_configuration){0} : *config;
    if ((values.tree && values.horizontal) || !isfinite(values.item_extent) || values.item_extent < 0 ||
        !isfinite(values.spacing) || values.spacing < 0 || !isfinite(values.indentation) || values.indentation < 0 ||
        values.item_extent > 65536 || values.spacing > 65536 || values.indentation > 65536 ||
        values.activation < SULFUR_UI_COLLECTION_ENTER || values.activation > SULFUR_UI_COLLECTION_DOUBLE_CLICK) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_collection *created = calloc(1, sizeof(*created));
    if (created == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    created->config = values;
    if (created->config.item_extent == 0) created->config.item_extent = values.horizontal ? 124 : 29;
    if (created->config.indentation == 0) created->config.indentation = 17;
    created->empty_text = values.empty_text == NULL ? NULL : strdup(values.empty_text);
    if (values.empty_text != NULL && created->empty_text == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_binary_init(context, &created->binary, &collection_ops,
        values.tree ? SULFUR_UI_ROLE_TREE : SULFUR_UI_ROLE_LIST, (sulfur_ui_indicator){0},
        (1U << SULFUR_UI_ARTWORK_TRACK) | (1U << SULFUR_UI_ARTWORK_INDICATOR) |
        (1U << SULFUR_UI_ARTWORK_SELECTION_MARK) | (1U << SULFUR_UI_ARTWORK_TRACK_CONTENT));
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created->empty_text);
        free(created);
        --context->operation_depth;
        return status;
    }
    status = sulfur_pane_create_detached(&created->viewport);
    sulfur_ui_scrollbar *scrollbar = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_scrollbar_create(context, created->viewport, !values.horizontal, NULL, &scrollbar);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_control *bar = sulfur_ui_scrollbar_control(scrollbar);
        bar->viewport_owner = &created->binary.control;
        sulfur_ui_resort(context);
        bar->focusable = false;
        created->binary.control.touch_scrolls_on_drag = !values.drag_reorder;
        status = sulfur_ui_control_set_bounds(&created->binary.control, (sulfur_ui_rect){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *collection = created;
    } else {
        sulfur_ui_control_destroy(&created->binary.control);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

void sulfur_ui_collection_destroy(sulfur_ui_collection *collection)
{
    if (collection != NULL) sulfur_ui_control_destroy(&collection->binary.control);
}

sulfur_ui_control *sulfur_ui_collection_control(sulfur_ui_collection *collection)
{
    return collection == NULL ? NULL : &collection->binary.control;
}

sulfur_status sulfur_ui_collection_set_model(sulfur_ui_collection *collection, size_t count,
    sulfur_ui_collection_model_function model, void *user)
{
    if (collection == NULL || (count > 0 && model == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    collection_storage replacement = {0};
    for (size_t i = 0; i < count; ++i) {
        sulfur_ui_collection_item item = {0};
        sulfur_status status = model(i, &item, user);
        if (status == SULFUR_STATUS_SUCCESS &&
            (!valid_item(collection, &replacement, &item) || item.content != NULL ||
            lookup(&replacement, item.id) != NO_ITEM)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (status == SULFUR_STATUS_SUCCESS) status = add_item(&replacement, &item);
        if (status != SULFUR_STATUS_SUCCESS) {
            free_storage(&replacement);
            return status;
        }
        size_t old = lookup(&collection->store, item.id);
        if (old != NO_ITEM) {
            replacement.entries[replacement.length - 1U].expanded = collection->store.entries[old].expanded;
            replacement.entries[replacement.length - 1U].requested = collection->store.entries[old].requested;
        }
    }
    ++collection->binary.control.context->operation_depth;
    while (collection->custom != NULL) lose_content(collection, collection->custom->id);
    free_storage(&collection->store);
    collection->store = replacement;
    size_t before = collection->selection.count, kept = 0;
    for (size_t i = 0; i < before; ++i) {
        uint64_t id = collection->selection.ids[i];
        if (lookup(&replacement, id) != NO_ITEM) collection->selection.ids[kept++] = id;
    }
    collection->selection.count = kept;
    mark_collection(collection, true);
    sulfur_status status = kept != before ? queue_collection(collection, NULL,
        SULFUR_UI_COLLECTION_SELECTION_CHANGED, SULFUR_UI_SOURCE_PROGRAMMATIC) : SULFUR_STATUS_SUCCESS;
    return finish(collection, status == SULFUR_STATUS_SUCCESS ? ensure_required(collection) : status);
}

sulfur_status sulfur_ui_collection_insert(sulfur_ui_collection *collection, const sulfur_ui_collection_item *item)
{
    if (collection == NULL || !valid_item(collection, &collection->store, item) ||
        lookup(&collection->store, item->id) != NO_ITEM) return SULFUR_STATUS_INVALID_ARGUMENT;
    ++collection->binary.control.context->operation_depth;
    sulfur_status status = save_content(collection, item);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_item(&collection->store, item);
        if (status != SULFUR_STATUS_SUCCESS) lose_content(collection, item->id);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        mark_collection(collection, true);
        status = ensure_required(collection);
    }
    return finish(collection, status);
}

sulfur_status sulfur_ui_collection_update(sulfur_ui_collection *collection, const sulfur_ui_collection_item *item)
{
    if (collection == NULL || !valid_item(collection, &collection->store, item)) return SULFUR_STATUS_INVALID_ARGUMENT;
    size_t index = lookup(&collection->store, item->id);
    if (index == NO_ITEM || collection->store.entries[index].item.parent_id != item->parent_id) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    char *text = item->text == NULL ? NULL : strdup(item->text);
    if (item->text != NULL && text == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    ++collection->binary.control.context->operation_depth;
    collection_entry *entry = &collection->store.entries[index];
    if (entry->item.content != item->content) {
        sulfur_status status = save_content(collection, item);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(text);
            return finish(collection, status);
        }
        if (entry->item.content != NULL) {
            if (item->content != NULL) {
                collection_content *new_content = collection->custom;
                collection->custom = new_content->next;
                lose_content(collection, item->id);
                new_content->next = collection->custom;
                collection->custom = new_content;
            } else {
                lose_content(collection, item->id);
            }
        }
    }
    free((void *)entry->item.text);
    entry->item = *item;
    entry->item.text = text;
    mark_collection(collection, true);
    return finish(collection, SULFUR_STATUS_SUCCESS);
}

sulfur_status sulfur_ui_collection_remove(sulfur_ui_collection *collection, uint64_t id)
{
    if (collection == NULL || lookup(&collection->store, id) == NO_ITEM) return SULFUR_STATUS_INVALID_ARGUMENT;
    collection_storage *store = &collection->store;
    size_t kept = 0, removed = 0;
    size_t *indices = malloc(store->count * sizeof(*indices));
    if (indices == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    ++collection->binary.control.context->operation_depth;
    bool selection_changed = false;
    for (size_t i = 0; i < store->count; ++i) {
        size_t index = store->order[i];
        uint64_t current = store->entries[index].item.id;
        while (current != 0 && current != id) {
            current = store->entries[lookup(store, current)].item.parent_id;
        }
        if (current == id) indices[removed++] = index;
        else store->order[kept++] = index;
    }
    for (size_t i = 0; i < removed; ++i) {
        collection_entry *entry = &store->entries[indices[i]];
        uint64_t removed_id = entry->item.id;
        bool changed;
        (void)sulfur_ui_selection_ids_set(&collection->selection, removed_id, false, false, &changed);
        selection_changed |= changed;
        if (collection->focused == removed_id) collection->focused = 0;
        if (collection->anchor == removed_id) collection->anchor = 0;
        if (entry->item.content != NULL) lose_content(collection, removed_id);
        free((void *)entry->item.text);
        if (store->release_data != NULL) {
            store->release_data(entry->item.user_data);
        }
        entry->item = (sulfur_ui_collection_item){0};
    }
    free(indices);
    store->count = kept;
    mark_collection(collection, true);
    sulfur_status status = selection_changed ? queue_collection(collection, NULL,
        SULFUR_UI_COLLECTION_SELECTION_CHANGED, SULFUR_UI_SOURCE_PROGRAMMATIC) : SULFUR_STATUS_SUCCESS;
    return finish(collection, status == SULFUR_STATUS_SUCCESS ? ensure_required(collection) : status);
}

sulfur_status sulfur_ui_collection_move(sulfur_ui_collection *collection, uint64_t id, uint64_t parent_id, uint64_t before_id)
{
    if (collection == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    size_t index = lookup(&collection->store, id);
    if (index == NO_ITEM) return SULFUR_STATUS_INVALID_ARGUMENT;
    ++collection->binary.control.context->operation_depth;
    return finish(collection, move_entry(collection, index, parent_id, before_id, SULFUR_UI_SOURCE_PROGRAMMATIC));
}

sulfur_status sulfur_ui_collection_set_view(sulfur_ui_collection *collection, sulfur_ui_collection_filter_function filter,
    sulfur_ui_collection_compare_function compare, void *user)
{
    if (collection == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    ++collection->binary.control.context->operation_depth;
    collection->filter = filter;
    collection->compare = compare;
    collection->view_user = user;
    mark_collection(collection, true);
    return finish(collection, SULFUR_STATUS_SUCCESS);
}

sulfur_status sulfur_ui_collection_select(sulfur_ui_collection *collection, uint64_t id, bool selected)
{
    if (collection == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    size_t index = lookup(&collection->store, id);
    if (index == NO_ITEM) return SULFUR_STATUS_INVALID_ARGUMENT;
    ++collection->binary.control.context->operation_depth;
    sulfur_status status = select_entry(collection, index, selected, false, SULFUR_UI_SOURCE_PROGRAMMATIC);
    if (status == SULFUR_STATUS_SUCCESS && selected) {
        collection->anchor = id;
        status = arrange_collection(collection);
        if (status == SULFUR_STATUS_SUCCESS) status = reveal_item(collection, index);
    }
    return finish(collection, status);
}

bool sulfur_ui_collection_is_selected(const sulfur_ui_collection *collection, uint64_t id)
{
    return collection != NULL && sulfur_ui_selection_ids_contains(&collection->selection, id);
}

sulfur_status sulfur_ui_collection_expand(sulfur_ui_collection *collection, uint64_t id, bool expanded)
{
    if (collection == NULL || !collection->config.tree) return SULFUR_STATUS_INVALID_ARGUMENT;
    size_t index = lookup(&collection->store, id);
    if (index == NO_ITEM) return SULFUR_STATUS_INVALID_ARGUMENT;
    ++collection->binary.control.context->operation_depth;
    sulfur_status status = rebuild(collection);
    if (status == SULFUR_STATUS_SUCCESS) status = expand_entry(collection, index, expanded, SULFUR_UI_SOURCE_PROGRAMMATIC);
    return finish(collection, status);
}

sulfur_status sulfur_ui_collection_expand_all(sulfur_ui_collection *collection, bool expanded)
{
    if (collection == NULL || !collection->config.tree) return SULFUR_STATUS_INVALID_ARGUMENT;
    ++collection->binary.control.context->operation_depth;
    sulfur_status status = rebuild(collection);
    if (status == SULFUR_STATUS_SUCCESS) {
        bool changed = false;
        for (size_t i = 0; i < collection->store.count; ++i) {
            collection_entry *entry = &collection->store.entries[collection->store.order[i]];
            if (expandable(entry) && entry->expanded != expanded) {
                entry->expanded = expanded;
                changed = true;
            }
        }
        if (changed) {
            mark_collection(collection, true);
            status = queue_collection(collection, NULL,
                expanded ? SULFUR_UI_COLLECTION_EXPANDED : SULFUR_UI_COLLECTION_COLLAPSED,
                SULFUR_UI_SOURCE_PROGRAMMATIC);
        }
        for (size_t i = 0; expanded && status == SULFUR_STATUS_SUCCESS && i < collection->store.count; ++i) {
            size_t index = collection->store.order[i];
            collection_entry *entry = &collection->store.entries[index];
            if (!entry->requested && (entry->item.flags & SULFUR_UI_ITEM_LAZY) != 0U) {
                status = expand_entry(collection, index, true, SULFUR_UI_SOURCE_PROGRAMMATIC);
            }
        }
    }
    return finish(collection, status);
}

sulfur_status sulfur_ui_collection_scroll_to(sulfur_ui_collection *collection, uint64_t id)
{
    if (collection == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    size_t index = lookup(&collection->store, id);
    if (index == NO_ITEM) return SULFUR_STATUS_INVALID_ARGUMENT;
    ++collection->binary.control.context->operation_depth;
    sulfur_status status = arrange_collection(collection);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = reveal_item(collection, index);
        mark_collection(collection, false);
    }
    return finish(collection, status);
}

size_t sulfur_ui_collection_visible_count(sulfur_ui_collection *collection)
{
    return collection != NULL && rebuild(collection) == SULFUR_STATUS_SUCCESS ? collection->visible_count : 0;
}

sulfur_status sulfur_ui_collection_get_accessibility(sulfur_ui_collection *collection, uint64_t id,
    sulfur_ui_collection_accessibility *accessibility)
{
    if (collection == NULL || accessibility == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    size_t index = lookup(&collection->store, id);
    if (index == NO_ITEM) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_status status = rebuild(collection);
    if (status == SULFUR_STATUS_SUCCESS) {
        const collection_entry *entry = &collection->store.entries[index];
        size_t level = 0;
        for (size_t parent = lookup(&collection->store, entry->item.parent_id); parent != NO_ITEM;
            parent = lookup(&collection->store, collection->store.entries[parent].item.parent_id)) {
            ++level;
        }
        *accessibility = (sulfur_ui_collection_accessibility){
            .role = collection->config.tree ? SULFUR_UI_ROLE_TREE_ITEM : SULFUR_UI_ROLE_LIST_ITEM,
            .id = id, .parent_id = entry->item.parent_id, .name = entry->item.text, .level = level,
            .position = entry->visible == NO_ITEM ? 0 : entry->visible + 1U,
            .visible_count = collection->visible_count, .enabled = eligible(entry),
            .selected = sulfur_ui_collection_is_selected(collection, id), .expanded = entry->expanded,
            .expandable = expandable(entry), .focused = collection->focused == id && collection->binary.control.focused,
        };
    }
    return status;
}

static sulfur_status write_ids(const uint64_t *source, size_t total, uint64_t *ids, size_t capacity, size_t *count)
{
    *count = total;
    if (capacity < total) {
        if (ids != NULL && capacity != 0U) {
            memcpy(ids, source, capacity * sizeof(*ids));
        }
        return ids == NULL && capacity == 0U ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
    }
    if (total != 0U) {
        memcpy(ids, source, total * sizeof(*ids));
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_collection_get_order(sulfur_ui_collection *collection, sulfur_ui_collection_order order,
    uint64_t *ids, size_t capacity, size_t *count)
{
    if (collection == NULL || count == NULL || (ids == NULL && capacity != 0U) ||
        (order != SULFUR_UI_COLLECTION_ORDER_MODEL && order != SULFUR_UI_COLLECTION_ORDER_PRESENTATION)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const collection_storage *store = &collection->store;
    if (order == SULFUR_UI_COLLECTION_ORDER_PRESENTATION) {
        sulfur_status status = rebuild(collection);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        uint64_t *listed = collection->visible_count == 0U ? NULL :
            malloc(collection->visible_count * sizeof(*listed));
        if (collection->visible_count != 0U && listed == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        for (size_t i = 0; i < collection->visible_count; ++i) {
            listed[i] = store->entries[collection->visible[i].entry].item.id;
        }
        status = write_ids(listed, collection->visible_count, ids, capacity, count);
        free(listed);
        return status;
    }
    if (store->count == 0U) {
        return write_ids(NULL, 0U, ids, capacity, count);
    }
    size_t *heads = malloc((store->length + 1U) * sizeof(*heads));
    size_t *siblings = malloc(store->length * sizeof(*siblings));
    uint64_t *listed = malloc(store->count * sizeof(*listed));
    if (heads == NULL || siblings == NULL || listed == NULL) {
        free(heads);
        free(siblings);
        free(listed);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0; i <= store->length; ++i) {
        heads[i] = NO_ITEM;
    }
    for (size_t i = store->count; i > 0U; --i) {
        const size_t index = store->order[i - 1U];
        const size_t parent = lookup(store, store->entries[index].item.parent_id);
        const size_t slot = parent == NO_ITEM ? store->length : parent;
        siblings[index] = heads[slot];
        heads[slot] = index;
    }
    size_t total = 0U;
    size_t current = heads[store->length];
    while (current != NO_ITEM) {
        listed[total++] = store->entries[current].item.id;
        if (heads[current] != NO_ITEM) {
            current = heads[current];
            continue;
        }
        while (siblings[current] == NO_ITEM) {
            const size_t parent = lookup(store, store->entries[current].item.parent_id);
            if (parent == NO_ITEM) {
                break;
            }
            current = parent;
        }
        current = siblings[current];
    }
    const sulfur_status status = write_ids(listed, total, ids, capacity, count);
    free(heads);
    free(siblings);
    free(listed);
    return status;
}

sulfur_status sulfur_ui_collection_get_children(const sulfur_ui_collection *collection, uint64_t parent_id,
    uint64_t *ids, size_t capacity, size_t *count)
{
    if (collection == NULL || count == NULL || (ids == NULL && capacity != 0U) ||
        (parent_id != 0U && lookup(&collection->store, parent_id) == NO_ITEM)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const collection_storage *store = &collection->store;
    size_t total = 0U;
    for (size_t i = 0; i < store->count; ++i) {
        const sulfur_ui_collection_item *item = &store->entries[store->order[i]].item;
        const bool root = lookup(store, item->parent_id) == NO_ITEM;
        if (parent_id == 0U ? root : item->parent_id == parent_id) {
            if (total < capacity) {
                ids[total] = item->id;
            }
            ++total;
        }
    }
    *count = total;
    return total > capacity && !(ids == NULL && capacity == 0U) ? SULFUR_STATUS_INVALID_RANGE : SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_collection_get_item(const sulfur_ui_collection *collection, uint64_t id,
    sulfur_ui_collection_item *item)
{
    if (collection == NULL || item == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t index = lookup(&collection->store, id);
    if (index == NO_ITEM) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *item = collection->store.entries[index].item;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct table_interval {
    double first, end;
} table_interval;

typedef struct table_track {
    sulfur_ui_table_track track;
    sulfur_pane_axis_dimension dimension;
    double resize;
    size_t position;
    uint64_t headers_drawn[3];
    table_interval header[3];
    unsigned band;
    bool resized, summary_hidden;
} table_track;

typedef struct table_band {
    size_t begin, count;
    double extent, origin, clip, scroll;
} table_band;

typedef struct table_axis {
    sulfur_ui_collection model;
    sulfur_ui_table *table;
    sulfur_ui_table_axis axis;
    sulfur_ui_table_filter_function filter;
    void *filter_user;
    sulfur_ui_table_compare_function compare;
    void *compare_user;
    sulfur_ui_table_sort_key *keys;
    size_t key_count;
    visible_item *ordered;
    size_t capacity;
    table_band bands[3];
    size_t depth;
    double total;
} table_axis;

typedef struct table_cell {
    sulfur_ui_table_cell cell;
    uint64_t *rows, *columns;
    table_interval spans[2][3];
} table_cell;

typedef struct table_position {
    uint64_t row, column;
} table_position;

typedef struct table_mount {
    struct table_mount *next;
    sulfur_pane *slot, *body;
    sulfur_ui_table_content content;
    uint64_t generation, layout_revision;
} table_mount;

typedef struct table_model_cell {
    table_position position;
    sulfur_ui_table_content content;
    sulfur_ui_table_style style;
    char *text;
    const char *provided_text;
    uint64_t generation;
} table_model_cell;

struct sulfur_ui_table {
    sulfur_ui_binary binary;
    sulfur_ui_table_configuration config;
    table_axis axes[2];
    table_cell **cells, **spans;
    size_t count, capacity, span_count, span_capacity;
    sulfur_ui_table_cell_model_function cell_model;
    sulfur_ui_table_release_cell_function cell_release;
    void *cell_user;
    table_model_cell *materialized;
    size_t model_count, model_capacity;
    sulfur_pane *viewport;
    table_mount *mounts;
    uint64_t generation, heading_pass;
    sulfur_pane_scroll scroll;
    sulfur_ui_rect bounds, data;
    sulfur_ui_insets padding;
    sulfur_ui_theme theme;
    table_position focused, hovered, anchor, editing, pressed;
    sulfur_ui_selected_ids rows, columns, cell_ids, deselected;
    table_position *selection;
    size_t selection_count, selection_capacity;
    uint64_t drag_id, drag_parent;
    sulfur_ui_table_axis drag_axis;
    double drag_origin, drag_extent;
    bool dirty, busy, sizing, dragging, mount_scope_changed;
};

const sulfur_event_type sulfur_ui_table_event_type = {.size = sizeof(sulfur_ui_table_event)};

static table_axis *get_axis(sulfur_ui_table *table, sulfur_ui_table_axis axis)
{
    return table == NULL || axis < SULFUR_UI_TABLE_ROWS || axis > SULFUR_UI_TABLE_COLUMNS
        ? NULL : &table->axes[axis];
}

static table_track *get_track(const table_axis *axis, uint64_t id)
{
    size_t index = lookup(&axis->model.store, id);
    return index == NO_ITEM ? NULL : axis->model.store.entries[index].item.user_data;
}

static bool valid_table_number(double value)
{
    return isfinite(value) && value >= 0.0 && value <= INT32_MAX;
}

static bool valid_table_content(const sulfur_ui_table_content *content)
{
    return content->control == NULL || content->pane == NULL;
}

static bool valid_track(const sulfur_ui_table_track *track)
{
    if (track == NULL || track->id == 0U || track->id == track->parent_id) {
        return false;
    }
    const sulfur_ui_table_track_definition *d = &track->definition;
    return d->frozen >= SULFUR_UI_TABLE_SCROLLING && d->frozen <= SULFUR_UI_TABLE_FROZEN_TRAILING &&
        d->size.mode >= SULFUR_LAYOUT_SIZE_CONTENT && d->size.mode <= SULFUR_LAYOUT_SIZE_FILL &&
        valid_table_number(d->size.value) && (d->size.mode != SULFUR_LAYOUT_SIZE_FILL || d->size.value > 0.0) &&
        (d->size.mode != SULFUR_LAYOUT_SIZE_PERCENT || d->size.value <= 100.0) &&
        valid_table_number(d->minimum) && valid_table_number(d->maximum) && valid_table_number(d->preferred) &&
        (d->maximum == 0.0 || d->minimum <= d->maximum) &&
        valid_table_content(&d->header) && valid_table_content(&d->footer);
}

static void release_table_track(void *data)
{
    table_track *track = data;
    if (track != NULL) {
        free((void *)track->track.definition.header.text);
        free((void *)track->track.definition.footer.text);
        free(track);
    }
}

static table_track *copy_track(const sulfur_ui_table_track *source)
{
    table_track *track = calloc(1U, sizeof(*track));
    if (track == NULL) {
        return NULL;
    }
    track->track = *source;
    const char *header = source->definition.header.text, *footer = source->definition.footer.text;
    track->track.definition.header.text = header == NULL ? NULL : strdup(header);
    track->track.definition.footer.text = footer == NULL ? NULL : strdup(footer);
    if ((header != NULL && track->track.definition.header.text == NULL) ||
        (footer != NULL && track->track.definition.footer.text == NULL)) {
        release_table_track(track);
        return NULL;
    }
    return track;
}

static sulfur_ui_collection_item track_item(table_track *track)
{
    uint32_t flags = track->track.definition.flags;
    return (sulfur_ui_collection_item){
        .id = track->track.id, .parent_id = track->track.parent_id, .user_data = track,
        .flags = ((flags & SULFUR_UI_TABLE_TRACK_BRANCH) != 0U ? SULFUR_UI_ITEM_BRANCH : 0U) |
            ((flags & SULFUR_UI_TABLE_TRACK_LAZY) != 0U ? SULFUR_UI_ITEM_LAZY : 0U) |
            ((flags & SULFUR_UI_TABLE_TRACK_DISABLED) != 0U ? SULFUR_UI_ITEM_DISABLED : 0U),
    };
}

static sulfur_status store_track(collection_storage *store, const sulfur_ui_table_track *source)
{
    if (!valid_track(source) || lookup(store, source->id) != NO_ITEM ||
        (source->parent_id != 0U && lookup(store, source->parent_id) == NO_ITEM)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    table_track *record = copy_track(source);
    if (record == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_ui_collection_item item = track_item(record);
    sulfur_status status = add_item(store, &item);
    if (status != SULFUR_STATUS_SUCCESS) {
        release_table_track(record);
    } else {
        store->entries[store->length - 1U].expanded = (source->definition.flags & SULFUR_UI_TABLE_TRACK_EXPANDED) != 0U;
    }
    return status;
}

static sulfur_status table_event(sulfur_ui_table *table, sulfur_ui_table_event event)
{
    sulfur_ui_control *control = &table->binary.control;
    event.context_id = control->context->config.context_id;
    event.control_id = control->id;
    return sulfur_event_enqueue(control->context->config.events, &sulfur_ui_table_event_type, &event);
}

static sulfur_status track_event(table_axis *axis, uint64_t id, sulfur_ui_table_event_kind kind,
    sulfur_ui_activation_source source, uint64_t parent, double extent, bool state)
{
    return table_event(axis->table, (sulfur_ui_table_event){
        .axis = axis->axis, .kind = kind, .source = source, .parent_id = parent, .extent = extent,
        .row_id = axis->axis == SULFUR_UI_TABLE_ROWS ? id : 0U,
        .column_id = axis->axis == SULFUR_UI_TABLE_COLUMNS ? id : 0U,
        .visible = kind == SULFUR_UI_TABLE_VISIBILITY_CHANGED && state,
        .selected = kind == SULFUR_UI_TABLE_SELECTION_CHANGED && state,
    });
}

static sulfur_status forward_table_axis(void *user, const sulfur_ui_collection_event *event)
{
    table_axis *axis = user;
    sulfur_ui_table_event_kind kind;
    switch (event->kind) {
    case SULFUR_UI_COLLECTION_EXPANDED: kind = SULFUR_UI_TABLE_EXPANDED; break;
    case SULFUR_UI_COLLECTION_COLLAPSED: kind = SULFUR_UI_TABLE_COLLAPSED; break;
    case SULFUR_UI_COLLECTION_REQUEST_CHILDREN: kind = SULFUR_UI_TABLE_REQUEST_CHILDREN; break;
    case SULFUR_UI_COLLECTION_REORDERED: kind = SULFUR_UI_TABLE_REORDERED; break;
    case SULFUR_UI_COLLECTION_SELECTION_CHANGED: kind = SULFUR_UI_TABLE_SELECTION_CHANGED; break;
    default: return SULFUR_STATUS_SUCCESS;
    }
    axis->table->dirty |= axis->model.dirty;
    return track_event(axis, event->item_id, kind, event->source, event->parent_id, 0, event->selected);
}

static bool filter_tracks(const sulfur_ui_collection_item *item, void *user)
{
    const table_axis *axis = user;
    const table_track *track = item->user_data;
    return (track->track.definition.flags & SULFUR_UI_TABLE_TRACK_HIDDEN) == 0U &&
        (axis->filter == NULL || axis->filter(&track->track, axis->filter_user));
}

static int compare_tracks(const sulfur_ui_collection_item *left, const sulfur_ui_collection_item *right, void *user)
{
    const table_axis *axis = user;
    const table_track *a = left->user_data, *b = right->user_data;
    for (size_t i = 0U; i < axis->key_count; ++i) {
        int comparison = axis->compare(&a->track, &b->track, axis->keys[i].column_id, axis->compare_user);
        if (comparison != 0) {
            return ((comparison < 0) != axis->keys[i].descending) ? -1 : 1;
        }
    }
    return 0;
}

static sulfur_status table_dirty(sulfur_ui_table *table, sulfur_status status)
{
    table->dirty = true;
    sulfur_ui_control_redraw(&table->binary.control);
    sulfur_ui_notify_dirty(table->binary.control.context);
    return status;
}

sulfur_status sulfur_ui_table_insert_track(sulfur_ui_table *table, sulfur_ui_table_axis which,
    const sulfur_ui_table_track *track, uint64_t before_id)
{
    table_axis *axis = get_axis(table, which);
    if (axis == NULL || track == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (table->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    table_track *before = get_track(axis, before_id);
    if (before_id != 0U && (before == NULL || before->track.parent_id != track->parent_id)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = store_track(&axis->model.store, track);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    axis->model.dirty = true;
    if (before_id != 0U) {
        status = move_entry(&axis->model, lookup(&axis->model.store, track->id), track->parent_id, before_id,
            SULFUR_UI_SOURCE_PROGRAMMATIC);
    }
    return table_dirty(table, status);
}

sulfur_status sulfur_ui_table_get_track(const sulfur_ui_table *table, sulfur_ui_table_axis which, uint64_t id,
    sulfur_ui_table_track *track)
{
    if (table == NULL || track == NULL || which < SULFUR_UI_TABLE_ROWS || which > SULFUR_UI_TABLE_COLUMNS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const table_axis *axis = &table->axes[which];
    size_t index = lookup(&axis->model.store, id);
    if (index == NO_ITEM) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const collection_entry *entry = &axis->model.store.entries[index];
    const table_track *record = entry->item.user_data;
    *track = record->track;
    track->definition.flags &= ~SULFUR_UI_TABLE_TRACK_EXPANDED;
    if (entry->expanded) {
        track->definition.flags |= SULFUR_UI_TABLE_TRACK_EXPANDED;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_table_update_track(sulfur_ui_table *table, sulfur_ui_table_axis which,
    const sulfur_ui_table_track *track)
{
    table_axis *axis = get_axis(table, which);
    if (axis == NULL || !valid_track(track)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (table->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    size_t index = lookup(&axis->model.store, track->id);
    if (index == NO_ITEM || axis->model.store.entries[index].item.parent_id != track->parent_id) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    table_track *replacement = copy_track(track);
    if (replacement == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    collection_entry *entry = &axis->model.store.entries[index];
    table_track *previous = entry->item.user_data;
    replacement->resized = previous->resized;
    replacement->resize = previous->resize;
    bool visibility_changed = ((track->definition.flags ^ previous->track.definition.flags) &
        SULFUR_UI_TABLE_TRACK_HIDDEN) != 0U;
    release_table_track(previous);
    entry->item = track_item(replacement);
    axis->model.dirty = true;
    bool expanded = (track->definition.flags & SULFUR_UI_TABLE_TRACK_EXPANDED) != 0U;
    sulfur_status status = sulfur_ui_expansion_set(&entry->expanded, expanded)
        ? track_event(axis, track->id, expanded ? SULFUR_UI_TABLE_EXPANDED : SULFUR_UI_TABLE_COLLAPSED,
            SULFUR_UI_SOURCE_PROGRAMMATIC, track->parent_id, 0, expanded)
        : SULFUR_STATUS_SUCCESS;
    if (visibility_changed) {
        sulfur_status changed = track_event(axis, track->id, SULFUR_UI_TABLE_VISIBILITY_CHANGED,
            SULFUR_UI_SOURCE_PROGRAMMATIC, track->parent_id, 0,
            (track->definition.flags & SULFUR_UI_TABLE_TRACK_HIDDEN) == 0U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = changed;
        }
    }
    return table_dirty(table, status);
}

static sulfur_status expand_table_track(table_axis *axis, uint64_t id, bool expanded, sulfur_ui_activation_source source)
{
    size_t index = lookup(&axis->model.store, id);
    if (index == NO_ITEM) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    axis->table->busy = true;
    sulfur_status status = rebuild(&axis->model);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = expand_entry(&axis->model, index, expanded, source);
    }
    axis->table->busy = false;
    return table_dirty(axis->table, status);
}

sulfur_status sulfur_ui_table_set_track_expanded(sulfur_ui_table *table, sulfur_ui_table_axis which, uint64_t id,
    bool expanded)
{
    table_axis *axis = get_axis(table, which);
    if (axis == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return table->busy ? SULFUR_STATUS_RESOURCE_BUSY :
        expand_table_track(axis, id, expanded, SULFUR_UI_SOURCE_PROGRAMMATIC);
}

sulfur_status sulfur_ui_table_set_track_visible(sulfur_ui_table *table, sulfur_ui_table_axis which, uint64_t id,
    bool visible)
{
    table_axis *axis = get_axis(table, which);
    table_track *track = axis == NULL ? NULL : get_track(axis, id);
    if (track == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (table->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    uint32_t *flags = &track->track.definition.flags;
    if (((*flags & SULFUR_UI_TABLE_TRACK_HIDDEN) == 0U) == visible) {
        return SULFUR_STATUS_SUCCESS;
    }
    *flags ^= SULFUR_UI_TABLE_TRACK_HIDDEN;
    axis->model.dirty = true;
    sulfur_status status = track_event(axis, id, SULFUR_UI_TABLE_VISIBILITY_CHANGED,
        SULFUR_UI_SOURCE_PROGRAMMATIC, track->track.parent_id, 0, visible);
    return table_dirty(table, status);
}

sulfur_status sulfur_ui_table_set_filter(sulfur_ui_table *table, sulfur_ui_table_axis which,
    sulfur_ui_table_filter_function filter, void *user)
{
    table_axis *axis = get_axis(table, which);
    if (axis == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (table->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    axis->filter = filter;
    axis->filter_user = user;
    axis->model.dirty = true;
    return table_dirty(table, track_event(axis, 0U, SULFUR_UI_TABLE_FILTER_CHANGED, SULFUR_UI_SOURCE_PROGRAMMATIC,
        0U, 0.0, true));
}

sulfur_status sulfur_ui_table_set_sort(sulfur_ui_table *table, sulfur_ui_table_axis which,
    const sulfur_ui_table_sort_key *keys, size_t count, sulfur_ui_table_compare_function compare, void *user)
{
    table_axis *axis = get_axis(table, which);
    if (axis == NULL || (count != 0U && (keys == NULL || compare == NULL)) ||
        count > SIZE_MAX / sizeof(*keys)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (table->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_ui_table_sort_key *copy = count == 0U ? NULL : malloc(count * sizeof(*copy));
    if (count != 0U && copy == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (copy != NULL) {
        memcpy(copy, keys, count * sizeof(*copy));
    }
    free(axis->keys);
    axis->keys = copy;
    axis->key_count = count;
    axis->compare = compare;
    axis->compare_user = user;
    axis->model.compare = count == 0U ? NULL : compare_tracks;
    axis->model.dirty = true;
    return table_dirty(table, track_event(axis, 0U, SULFUR_UI_TABLE_SORT_CHANGED,
        SULFUR_UI_SOURCE_PROGRAMMATIC, 0U, 0.0, true));
}

static sulfur_status resize_table_track(table_axis *axis, table_track *track, double extent, bool overridden,
    sulfur_ui_activation_source source)
{
    const sulfur_ui_table_track_definition *definition = &track->track.definition;
    if ((definition->flags & SULFUR_UI_TABLE_TRACK_RESIZABLE) == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    double resolved = sulfur_pane_axis_extent((sulfur_pane_axis_dimension){
        .size = {SULFUR_LAYOUT_SIZE_FIXED, extent},
        .minimum = definition->minimum, .maximum = definition->maximum,
    }, 0.0, true);
    if (track->resized == overridden && (!overridden || track->resize == resolved)) {
        return SULFUR_STATUS_SUCCESS;
    }
    track->resized = overridden;
    track->resize = resolved;
    return table_dirty(axis->table, track_event(axis, track->track.id, SULFUR_UI_TABLE_RESIZED,
        source, track->track.parent_id, resolved, overridden));
}

sulfur_status sulfur_ui_table_resize_track(sulfur_ui_table *table, sulfur_ui_table_axis which, uint64_t id, double extent)
{
    table_axis *axis = get_axis(table, which);
    table_track *track = axis == NULL ? NULL : get_track(axis, id);
    if (track == NULL || !valid_table_number(extent)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return table->busy ? SULFUR_STATUS_RESOURCE_BUSY :
        resize_table_track(axis, track, extent, true, SULFUR_UI_SOURCE_PROGRAMMATIC);
}

sulfur_status sulfur_ui_table_reset_track_size(sulfur_ui_table *table, sulfur_ui_table_axis which, uint64_t id)
{
    table_axis *axis = get_axis(table, which);
    table_track *track = axis == NULL ? NULL : get_track(axis, id);
    if (track == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return table->busy ? SULFUR_STATUS_RESOURCE_BUSY :
        resize_table_track(axis, track, track->track.definition.preferred, false, SULFUR_UI_SOURCE_PROGRAMMATIC);
}

sulfur_status sulfur_ui_table_move_track(sulfur_ui_table *table, sulfur_ui_table_axis which,
    uint64_t id, uint64_t parent_id, uint64_t before_id)
{
    table_axis *axis = get_axis(table, which);
    if (axis == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t index = lookup(&axis->model.store, id);
    if (index == NO_ITEM) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (table->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = move_entry(&axis->model, index, parent_id, before_id, SULFUR_UI_SOURCE_PROGRAMMATIC);
    table_track *track = axis->model.store.entries[index].item.user_data;
    track->track.parent_id = axis->model.store.entries[index].item.parent_id;
    return table_dirty(table, status);
}

static size_t cell_position(const sulfur_ui_table *table, uint64_t row, uint64_t column)
{
    size_t first = 0U, end = table->count;
    while (first < end) {
        size_t middle = first + (end - first) / 2U;
        const sulfur_ui_table_cell *item = &table->cells[middle]->cell;
        if (item->row_id < row || (item->row_id == row && item->column_id < column)) {
            first = middle + 1U;
        } else {
            end = middle;
        }
    }
    return first;
}

static int compare_ids(const void *left, const void *right)
{
    uint64_t a = *(const uint64_t *)left, b = *(const uint64_t *)right;
    return (a > b) - (a < b);
}

static bool cell_span(const sulfur_ui_table_cell *cell)
{
    return cell->full_height || cell->full_width || cell->row_count > 1U || cell->column_count > 1U;
}

static bool span_member(const sulfur_ui_table_cell *cell, sulfur_ui_table_axis axis, uint64_t id)
{
    bool all = axis == SULFUR_UI_TABLE_ROWS ? cell->full_height : cell->full_width;
    if (all) {
        return true;
    }
    size_t count = axis == SULFUR_UI_TABLE_ROWS ? cell->row_count : cell->column_count;
    const uint64_t *ids = axis == SULFUR_UI_TABLE_ROWS ? cell->rows : cell->columns;
    if (count == 0U) {
        return id == (axis == SULFUR_UI_TABLE_ROWS ? cell->row_id : cell->column_id);
    }
    return bsearch(&id, ids, count, sizeof(*ids), compare_ids) != NULL;
}

static bool span_intersects(const sulfur_ui_table_cell *a, const sulfur_ui_table_cell *b, sulfur_ui_table_axis axis)
{
    if (axis == SULFUR_UI_TABLE_ROWS ? (a->full_height || b->full_height) : (a->full_width || b->full_width)) {
        return true;
    }
    size_t count = axis == SULFUR_UI_TABLE_ROWS ? a->row_count : a->column_count;
    if (count == 0U) {
        return span_member(b, axis, axis == SULFUR_UI_TABLE_ROWS ? a->row_id : a->column_id);
    }
    const uint64_t *ids = axis == SULFUR_UI_TABLE_ROWS ? a->rows : a->columns;
    for (size_t i = 0U; i < count; ++i) {
        if (span_member(b, axis, ids[i])) {
            return true;
        }
    }
    return false;
}

static void free_cell(table_cell *cell)
{
    free((void *)cell->cell.content.text);
    free(cell->rows);
    free(cell->columns);
    free(cell);
}

static sulfur_status copy_span(const table_axis *axis, const uint64_t *ids, size_t count, uint64_t anchor, uint64_t **copy)
{
    if (count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (ids == NULL || count > SIZE_MAX / sizeof(**copy)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *copy = malloc(count * sizeof(**copy));
    if (*copy == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(*copy, ids, count * sizeof(**copy));
    qsort(*copy, count, sizeof(**copy), compare_ids);
    for (size_t i = 0U; i < count; ++i) {
        if (get_track(axis, (*copy)[i]) == NULL || (i != 0U && (*copy)[i - 1U] == (*copy)[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return bsearch(&anchor, *copy, count, sizeof(**copy), compare_ids) == NULL
        ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
}

static void detach_table_mount(sulfur_ui_table *table, const sulfur_ui_table_content *content);
static void evict_model_cells(sulfur_ui_table *table, bool all);
static bool same_content(const sulfur_ui_table_content *a, const sulfur_ui_table_content *b);
static sulfur_status ensure_table_mount(sulfur_ui_table *table, const sulfur_ui_table_content *content,
    table_mount **result);

sulfur_status sulfur_ui_table_set_cell(sulfur_ui_table *table, const sulfur_ui_table_cell *cell)
{
    if (table == NULL || cell == NULL || !valid_table_content(&cell->content) ||
        get_track(&table->axes[SULFUR_UI_TABLE_ROWS], cell->row_id) == NULL ||
        get_track(&table->axes[SULFUR_UI_TABLE_COLUMNS], cell->column_id) == NULL ||
        (cell->full_height && cell->row_count != 0U) || (cell->full_width && cell->column_count != 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (table->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    size_t at = cell_position(table, cell->row_id, cell->column_id);
    table_cell *old = at < table->count && table->cells[at]->cell.row_id == cell->row_id &&
        table->cells[at]->cell.column_id == cell->column_id ? table->cells[at] : NULL;
    table_cell *copy = calloc(1U, sizeof(*copy));
    if (copy == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    copy->cell = *cell;
    copy->cell.content.text = cell->content.text == NULL ? NULL : strdup(cell->content.text);
    sulfur_status status = cell->content.text != NULL && copy->cell.content.text == NULL
        ? SULFUR_STATUS_ALLOCATION_FAILED : copy_span(&table->axes[SULFUR_UI_TABLE_ROWS],
            cell->rows, cell->row_count, cell->row_id, &copy->rows);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = copy_span(&table->axes[SULFUR_UI_TABLE_COLUMNS],
            cell->columns, cell->column_count, cell->column_id, &copy->columns);
    }
    copy->cell.rows = copy->rows;
    copy->cell.columns = copy->columns;
    table_cell **candidates = cell_span(cell) ? table->cells : table->spans;
    size_t count = cell_span(cell) ? table->count : table->span_count;
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < count; ++i) {
        if (candidates[i] != old && span_intersects(&copy->cell, &candidates[i]->cell, SULFUR_UI_TABLE_ROWS) &&
            span_intersects(&copy->cell, &candidates[i]->cell, SULFUR_UI_TABLE_COLUMNS)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && old == NULL && table->count == table->capacity) {
        size_t capacity = table->capacity == 0U ? 16U : table->capacity * 2U;
        if (capacity <= table->capacity || capacity > SIZE_MAX / sizeof(*table->cells)) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else {
            table_cell **grown = realloc(table->cells, capacity * sizeof(*grown));
            if (grown == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            } else {
                table->cells = grown;
                table->capacity = capacity;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && cell_span(cell) && table->span_count == table->span_capacity) {
        size_t capacity = table->span_capacity == 0U ? 8U : table->span_capacity * 2U;
        if (capacity <= table->span_capacity || capacity > SIZE_MAX / sizeof(*table->spans)) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else {
            table_cell **grown = realloc(table->spans, capacity * sizeof(*grown));
            if (grown == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            } else {
                table->spans = grown;
                table->span_capacity = capacity;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (cell->content.pane != NULL || cell->content.control != NULL)) {
        for (const table_mount *existing = table->mounts; existing != NULL; existing = existing->next) {
            if (same_content(&existing->content, &cell->content) &&
                (old == NULL || !same_content(&old->cell.content, &cell->content))) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
        }
    }
    sulfur_ui_context *context = table->binary.control.context;
    if (status == SULFUR_STATUS_SUCCESS && (cell->content.pane != NULL || cell->content.control != NULL)) {
        table_mount *mount;
        ++context->operation_depth;
        status = ensure_table_mount(table, &cell->content, &mount);
        --context->operation_depth;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free_cell(copy);
        return status;
    }
    if (old == NULL) {
        memmove(table->cells + at + 1U, table->cells + at, (table->count++ - at) * sizeof(*table->cells));
    } else {
        if (cell_span(&old->cell)) {
            size_t i = 0U;
            while (table->spans[i] != old) {
                ++i;
            }
            table->spans[i] = table->spans[--table->span_count];
        }
        if (old->cell.content.pane != cell->content.pane || old->cell.content.control != cell->content.control) {
            detach_table_mount(table, &old->cell.content);
        }
        free_cell(old);
    }
    table->cells[at] = copy;
    if (cell_span(cell)) {
        table->spans[table->span_count++] = copy;
    }
    if (table->mount_scope_changed) {
        sulfur_ui_resort(context);
        table->mount_scope_changed = false;
    }
    return table_dirty(table, SULFUR_STATUS_SUCCESS);
}

sulfur_status sulfur_ui_table_set_text(sulfur_ui_table *table, uint64_t row_id, uint64_t column_id, const char *text)
{
    return sulfur_ui_table_set_cell(table, &(sulfur_ui_table_cell){
        .row_id = row_id, .column_id = column_id, .content = {.text = text},
    });
}

static void remove_cell_at(sulfur_ui_table *table, size_t at)
{
    table_cell *old = table->cells[at];
    if (cell_span(&old->cell)) {
        size_t i = 0U;
        while (table->spans[i] != old) {
            ++i;
        }
        table->spans[i] = table->spans[--table->span_count];
    }
    detach_table_mount(table, &old->cell.content);
    free_cell(old);
    memmove(table->cells + at, table->cells + at + 1U, (--table->count - at) * sizeof(*table->cells));
}

sulfur_status sulfur_ui_table_remove_cell(sulfur_ui_table *table, uint64_t row, uint64_t column)
{
    if (table == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (table->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    size_t at = cell_position(table, row, column);
    if (at == table->count || table->cells[at]->cell.row_id != row || table->cells[at]->cell.column_id != column) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    remove_cell_at(table, at);
    return table_dirty(table, SULFUR_STATUS_SUCCESS);
}

static const table_cell *find_cell(const sulfur_ui_table *table, uint64_t row, uint64_t column)
{
    size_t at = cell_position(table, row, column);
    if (at < table->count && table->cells[at]->cell.row_id == row && table->cells[at]->cell.column_id == column) {
        return table->cells[at];
    }
    for (size_t i = 0U; i < table->span_count; ++i) {
        const table_cell *span = table->spans[i];
        if (span_member(&span->cell, SULFUR_UI_TABLE_ROWS, row) &&
            span_member(&span->cell, SULFUR_UI_TABLE_COLUMNS, column)) {
            return span;
        }
    }
    return NULL;
}

static void prune_table_cells(sulfur_ui_table *table)
{
    size_t keep = 0U;
    table->span_count = 0U;
    for (size_t i = 0U; i < table->count; ++i) {
        table_cell *cell = table->cells[i];
        if (get_track(&table->axes[SULFUR_UI_TABLE_ROWS], cell->cell.row_id) == NULL ||
            get_track(&table->axes[SULFUR_UI_TABLE_COLUMNS], cell->cell.column_id) == NULL) {
            detach_table_mount(table, &cell->cell.content);
            free_cell(cell);
        } else {
            size_t members = 0U;
            for (size_t j = 0U; j < cell->cell.row_count; ++j) {
                if (get_track(&table->axes[SULFUR_UI_TABLE_ROWS], cell->rows[j]) != NULL) {
                    cell->rows[members++] = cell->rows[j];
                }
            }
            cell->cell.row_count = members;
            members = 0U;
            for (size_t j = 0U; j < cell->cell.column_count; ++j) {
                if (get_track(&table->axes[SULFUR_UI_TABLE_COLUMNS], cell->columns[j]) != NULL) {
                    cell->columns[members++] = cell->columns[j];
                }
            }
            cell->cell.column_count = members;
            table->cells[keep++] = cell;
            if (cell_span(&cell->cell)) {
                table->spans[table->span_count++] = cell;
            }
        }
    }
    table->count = keep;
    sulfur_ui_selected_ids *axis_selection[] = {&table->rows, &table->columns};
    for (size_t axis = 0U; axis < 2U; ++axis) {
        sulfur_ui_selected_ids *ids = axis_selection[axis];
        keep = 0U;
        for (size_t i = 0U; i < ids->count; ++i) {
            if (get_track(&table->axes[axis], ids->ids[i]) != NULL) ids->ids[keep++] = ids->ids[i];
        }
        ids->count = keep;
    }
    sulfur_ui_selected_ids *cell_selection[] = {&table->cell_ids, &table->deselected};
    for (size_t i = 0U; i < 2U; ++i) {
        sulfur_ui_selected_ids *ids = cell_selection[i];
        keep = 0U;
        for (size_t j = 0U; j < ids->count; ++j) {
            table_position pos = table->selection[ids->ids[j] - 1U];
            if (get_track(&table->axes[0], pos.row) != NULL && get_track(&table->axes[1], pos.column) != NULL) {
                ids->ids[keep++] = ids->ids[j];
            }
        }
        ids->count = keep;
    }
    if (get_track(&table->axes[0], table->editing.row) == NULL || get_track(&table->axes[1], table->editing.column) == NULL) {
        table->editing = (table_position){0};
    }
}

sulfur_status sulfur_ui_table_remove_track(sulfur_ui_table *table, sulfur_ui_table_axis which, uint64_t id)
{
    table_axis *axis = get_axis(table, which);
    if (axis == NULL || get_track(axis, id) == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (table->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_ui_context *context = table->binary.control.context;
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_collection_remove(&axis->model, id);
    prune_table_cells(table);
    --context->operation_depth;
    return table_dirty(table, status);
}

sulfur_status sulfur_ui_table_set_track_model(sulfur_ui_table *table, sulfur_ui_table_axis which, size_t count,
    sulfur_ui_table_track_model_function model, void *user)
{
    table_axis *axis = get_axis(table, which);
    if (axis == NULL || (count != 0U && model == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (table->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    collection_storage replacement = {.release_data = release_table_track};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    table->busy = true;
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < count; ++i) {
        sulfur_ui_table_track track = {0};
        status = model(i, &track, user);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        size_t previous = lookup(&axis->model.store, track.id);
        status = store_track(&replacement, &track);
        if (status == SULFUR_STATUS_SUCCESS && previous != NO_ITEM) {
            const collection_entry *old = &axis->model.store.entries[previous];
            collection_entry *new = &replacement.entries[replacement.length - 1U];
            table_track *data = new->item.user_data;
            const table_track *stored = old->item.user_data;
            data->resize = stored->resize;
            data->resized = stored->resized;
            data->track.definition.flags &= ~SULFUR_UI_TABLE_TRACK_HIDDEN;
            data->track.definition.flags |= stored->track.definition.flags & SULFUR_UI_TABLE_TRACK_HIDDEN;
            new->expanded = old->expanded;
            new->requested = old->requested;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free_storage(&replacement);
        table->busy = false;
        return status;
    }
    free_storage(&axis->model.store);
    axis->model.store = replacement;
    axis->model.dirty = true;
    sulfur_ui_selected_ids *selection = &axis->model.selection;
    size_t keep = 0U;
    for (size_t i = 0U; i < selection->count; ++i) {
        if (lookup(&replacement, selection->ids[i]) != NO_ITEM) {
            selection->ids[keep++] = selection->ids[i];
        }
    }
    selection->count = keep;
    prune_table_cells(table);
    table->busy = false;
    return table_dirty(table, SULFUR_STATUS_SUCCESS);
}

sulfur_status sulfur_ui_table_set_cell_model(sulfur_ui_table *table, sulfur_ui_table_cell_model_function model,
    sulfur_ui_table_release_cell_function release, void *user)
{
    if (table == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (table->busy) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    table->busy = true;
    evict_model_cells(table, true);
    table->busy = false;
    table->cell_model = model;
    table->cell_release = release;
    table->cell_user = user;
    return table_dirty(table, SULFUR_STATUS_SUCCESS);
}

static void override_cell_style(sulfur_ui_table_style *result, const sulfur_ui_table_style *style)
{
    if (style == NULL) return;
    if ((style->fields & SULFUR_UI_TABLE_CELL_LAYOUT) != 0U) result->layout = style->layout;
    if ((style->fields & SULFUR_UI_TABLE_CELL_APPEARANCE) != 0U) result->appearance = style->appearance;
    if ((style->fields & SULFUR_UI_TABLE_CELL_STYLE) != 0U) result->style = style->style;
    if ((style->fields & SULFUR_UI_TABLE_CELL_SKIN) != 0U) result->skin = style->skin;
    result->fields |= style->fields;
}

static sulfur_ui_table_style cell_style(const sulfur_ui_table *table, const table_track *row,
    const table_track *column, const sulfur_ui_table_style *cell)
{
    sulfur_ui_table_style result = table->config.style;
    if (column != NULL) override_cell_style(&result, &column->track.definition.style);
    if (row != NULL) override_cell_style(&result, &row->track.definition.style);
    override_cell_style(&result, cell);
    if (result.style == NULL) result.style = table->binary.control.style;
    return result;
}

static sulfur_ui_table_style track_style(const sulfur_ui_table *table, const table_track *track,
    bool footer, bool group)
{
    sulfur_ui_table_style style = table->config.style;
    override_cell_style(&style, footer ? &table->config.footer_style : &table->config.header_style);
    if (group) override_cell_style(&style, &table->config.group_style);
    override_cell_style(&style, &track->track.definition.style);
    override_cell_style(&style, footer ? &track->track.definition.footer_style : &track->track.definition.header_style);
    if (style.style == NULL) style.style = table->binary.control.style;
    return style;
}

static sulfur_ui_insets table_content_insets(const sulfur_ui_table_style *style)
{
    sulfur_ui_insets p = style->layout.padding, b = style->layout.border, m = style->layout.margin;
    return (sulfur_ui_insets){p.left + b.left + m.left, p.top + b.top + m.top,
        p.right + b.right + m.right, p.bottom + b.bottom + m.bottom};
}

static sulfur_status measure_table_content(sulfur_ui_table *table, const sulfur_ui_table_content *content,
    const sulfur_ui_table_style *style, double available_width, double *width, double *height)
{
    sulfur_ui_control *control = &table->binary.control;
    sulfur_ui_insets insets = table_content_insets(style);
    double available = fmax(0.0, available_width - insets.left - insets.right);
    sulfur_status status;
    if (content->pane != NULL) {
        status = sulfur_pane_measure(content->pane, width, height);
        if (status == SULFUR_STATUS_SUCCESS && available_width > 0.0) {
            sulfur_layout_rect previous = content->pane->layout_outer;
            status = sulfur_pane_arrange_decoration_child(content->pane,
                (sulfur_layout_rect){previous.x, previous.y, available, *height});
            if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_layout_rect inner = content->pane->layout_content;
                double insets = fmax(0.0, *height - inner.height);
                *height = fmax(*height, content->pane->scroll.content_height + insets);
            }
        }
    } else if (content->control != NULL) {
        status = sulfur_ui_control_measure(content->control, width, height);
        if (status == SULFUR_STATUS_SUCCESS && available_width > 0.0 && content->control->ops->height_for_width != NULL) {
            status = content->control->ops->height_for_width(content->control, available, height);
        }
    } else {
        sulfur_ui_visual visual = {.enabled = true};
        sulfur_ui_style_values values;
        sulfur_ui_style_resolve(control->context->theme, style->style, &visual, &values);
        sulfur_ui_content label = {.text = (char *)content->text, .image_texture = content->image,
            .image_region = content->region, .icon_svg = content->icon};
        status = sulfur_ui_content_measure(control, &label, &values, width, height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *width = fmax(*width + insets.left + insets.right, style->layout.min_width);
        *height = fmax(*height + insets.top + insets.bottom, style->layout.min_height);
    }
    return status;
}

static table_track *visible_track(const table_axis *axis, size_t index)
{
    return axis->model.store.entries[axis->model.visible[index].entry].item.user_data;
}

static sulfur_pane_axis_dimension table_dimension(const void *items, size_t index)
{
    return visible_track(items, index)->dimension;
}

static void initialize_axis(table_axis *axis)
{
    axis->depth = 0U;
    for (size_t i = 0U; i < axis->model.visible_count; ++i) {
        const collection_entry *entry = &axis->model.store.entries[axis->model.visible[i].entry];
        table_track *track = entry->item.user_data;
        const sulfur_ui_table_track_definition *definition = &track->track.definition;
        if (entry->depth > axis->depth) {
            axis->depth = entry->depth;
        }
        track->dimension = (sulfur_pane_axis_dimension){
            .size = track->resized ? (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, track->resize} : definition->size,
            .minimum = definition->minimum, .maximum = definition->maximum,
            .preferred = definition->preferred,
        };
        track->summary_hidden = entry->expanded && entry->first_child != NO_ITEM &&
            (definition->flags & SULFUR_UI_TABLE_TRACK_SUMMARY_ONLY) != 0U;
        if (track->summary_hidden && axis->axis == SULFUR_UI_TABLE_COLUMNS) {
            track->dimension = (sulfur_pane_axis_dimension){.size = {SULFUR_LAYOUT_SIZE_FIXED, 0.0}};
        }
    }
}

static void size_axis(table_axis *axis, double available)
{
    double used = 0.0;
    size_t count = axis->model.visible_count;
    for (size_t i = 0U; i < count; ++i) {
        sulfur_pane_axis_dimension dimension = table_dimension(axis, i);
        double extent = dimension.size.mode == SULFUR_LAYOUT_SIZE_FILL
            ? dimension.minimum : sulfur_pane_axis_extent(dimension, available, true);
        axis->model.visible[i].extent = extent;
        if (dimension.size.mode != SULFUR_LAYOUT_SIZE_FILL) {
            used += extent;
        }
    }
    double unit = sulfur_pane_axis_fill_unit(count, fmax(0.0, available - used), table_dimension, axis);
    for (size_t i = 0U; i < count; ++i) {
        sulfur_pane_axis_dimension dimension = table_dimension(axis, i);
        if (dimension.size.mode == SULFUR_LAYOUT_SIZE_FILL) {
            dimension.size = (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, unit * dimension.size.value};
            axis->model.visible[i].extent = sulfur_pane_axis_extent(dimension, available, true);
        }
    }
}

static unsigned track_band(const table_track *track)
{
    sulfur_ui_table_frozen frozen = track->track.definition.frozen;
    return frozen == SULFUR_UI_TABLE_FROZEN_LEADING ? 0U : frozen == SULFUR_UI_TABLE_FROZEN_TRAILING ? 2U : 1U;
}

static sulfur_status place_axis(table_axis *axis)
{
    size_t count = axis->model.visible_count;
    if (axis->capacity < count) {
        if (count > SIZE_MAX / sizeof(*axis->ordered)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        visible_item *items = realloc(axis->ordered, count * sizeof(*items));
        if (items == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        axis->ordered = items;
        axis->capacity = count;
    }
    memset(axis->bands, 0, sizeof(axis->bands));
    for (size_t i = 0U; i < count; ++i) {
        ++axis->bands[track_band(visible_track(axis, i))].count;
    }
    axis->bands[1].begin = axis->bands[0].count;
    axis->bands[2].begin = axis->bands[1].begin + axis->bands[1].count;
    size_t next[] = {0U, axis->bands[1].begin, axis->bands[2].begin};
    for (size_t i = 0U; i < count; ++i) {
        table_track *track = visible_track(axis, i);
        for (unsigned j = 0U; j < 3U; ++j) {
            track->header[j] = (table_interval){INFINITY, -INFINITY};
        }
        unsigned band = track_band(track);
        track->position = next[band]++;
        track->band = band;
        visible_item item = axis->model.visible[i];
        item.offset = axis->bands[band].extent;
        axis->ordered[track->position] = item;
        axis->bands[band].extent += item.extent;
        if (item.extent > 0.0) {
            track->header[band] = (table_interval){item.offset, item.offset + item.extent};
        }
    }
    for (size_t i = count; i > 0U; --i) {
        table_track *track = visible_track(axis, i - 1U);
        table_track *parent = get_track(axis, track->track.parent_id);
        if (parent != NULL) {
            for (unsigned j = 0U; j < 3U; ++j) {
                parent->header[j].first = fmin(parent->header[j].first, track->header[j].first);
                parent->header[j].end = fmax(parent->header[j].end, track->header[j].end);
            }
        }
    }
    axis->total = axis->bands[0].extent + axis->bands[1].extent + axis->bands[2].extent;
    return SULFUR_STATUS_SUCCESS;
}

static void resolve_spans(sulfur_ui_table *table)
{
    for (size_t i = 0U; i < table->span_count; ++i) {
        table_cell *cell = table->spans[i];
        for (size_t j = 0U; j < 2U; ++j) {
            const table_axis *axis = &table->axes[j];
            table_interval *span = cell->spans[j];
            bool all = j == 0U ? cell->cell.full_height : cell->cell.full_width;
            for (unsigned band = 0U; band < 3U; ++band) {
                span[band] = all ? (table_interval){0.0, axis->bands[band].extent} :
                    (table_interval){INFINITY, -INFINITY};
            }
            if (all) continue;
            const uint64_t *ids = j == 0U ? cell->cell.rows : cell->cell.columns;
            size_t count = j == 0U ? cell->cell.row_count : cell->cell.column_count;
            uint64_t anchor = j == 0U ? cell->cell.row_id : cell->cell.column_id;
            if (count == 0U) {
                count = 1U;
                ids = &anchor;
            }
            for (size_t k = 0U; k < count; ++k) {
                size_t index = lookup(&axis->model.store, ids[k]);
                if (index == NO_ITEM || axis->model.store.entries[index].visible == NO_ITEM) continue;
                const table_track *track = axis->model.store.entries[index].item.user_data;
                visible_item item = axis->ordered[track->position];
                table_interval *band = &span[track->band];
                band->first = fmin(band->first, item.offset);
                band->end = fmax(band->end, item.offset + item.extent);
            }
        }
    }
}

typedef struct table_span_tracks {
    const table_axis *axis;
    const uint64_t *ids;
    uint64_t anchor;
    size_t count;
    bool all;
} table_span_tracks;

static table_span_tracks span_tracks(const table_axis *axis, const sulfur_ui_table_cell *cell)
{
    bool row = axis->axis == SULFUR_UI_TABLE_ROWS;
    bool all = row ? cell->full_height : cell->full_width;
    size_t count = row ? cell->row_count : cell->column_count;
    return (table_span_tracks){.axis = axis, .ids = count == 0U ? NULL : row ? cell->rows : cell->columns,
        .anchor = row ? cell->row_id : cell->column_id, .all = all,
        .count = all ? axis->model.visible_count : count == 0U ? 1U : count};
}

static size_t span_track_position(const table_span_tracks *span, size_t index)
{
    if (span->all) return index;
    size_t entry = lookup(&span->axis->model.store, span->ids == NULL ? span->anchor : span->ids[index]);
    return entry == NO_ITEM ? NO_ITEM : span->axis->model.store.entries[entry].visible;
}

static double span_extent(const table_axis *axis, const sulfur_ui_table_cell *cell)
{
    table_span_tracks span = span_tracks(axis, cell);
    double total = 0.0;
    for (size_t i = 0U; i < span.count; ++i) {
        size_t position = span_track_position(&span, i);
        if (position != NO_ITEM) total += axis->model.visible[position].extent;
    }
    return total;
}

static bool span_has_visible_tracks(const table_axis *axis, const sulfur_ui_table_cell *cell)
{
    table_span_tracks span = span_tracks(axis, cell);
    for (size_t i = 0U; i < span.count; ++i) {
        size_t position = span_track_position(&span, i);
        if (position != NO_ITEM && !visible_track(axis, position)->summary_hidden) return true;
    }
    return false;
}

static sulfur_pane_axis_dimension span_growth(const void *items, size_t index)
{
    const table_span_tracks *span = items;
    size_t position = span_track_position(span, index);
    if (position == NO_ITEM) return (sulfur_pane_axis_dimension){0};
    sulfur_pane_axis_dimension track = visible_track(span->axis, position)->dimension;
    double used = sulfur_pane_axis_extent(track, 0.0, false);
    if (track.size.mode != SULFUR_LAYOUT_SIZE_CONTENT || (track.maximum > 0.0 && track.maximum <= used)) {
        return (sulfur_pane_axis_dimension){0};
    }
    return (sulfur_pane_axis_dimension){.size = {SULFUR_LAYOUT_SIZE_FILL, 1},
        .maximum = track.maximum == 0.0 ? 0.0 : track.maximum - used};
}

static void account_cell_extent(table_axis *axis, const sulfur_ui_table_cell *cell, double extent)
{
    table_span_tracks span = span_tracks(axis, cell);
    if (span.count == 1U) {
        size_t position = span_track_position(&span, 0U);
        if (position != NO_ITEM) {
            table_track *track = visible_track(axis, position);
            track->dimension.preferred = fmax(track->dimension.preferred, extent);
        }
        return;
    }
    double allocated = 0.0;
    for (size_t i = 0U; i < span.count; ++i) {
        size_t position = span_track_position(&span, i);
        if (position != NO_ITEM) {
            allocated += sulfur_pane_axis_extent(visible_track(axis, position)->dimension, 0.0, false);
        }
    }
    if (extent <= allocated) return;
    double share = sulfur_pane_axis_fill_unit(span.count, extent - allocated, span_growth, &span);
    for (size_t i = 0U; share > 0.0 && i < span.count; ++i) {
        sulfur_pane_axis_dimension growth = span_growth(&span, i);
        if (growth.size.mode == SULFUR_LAYOUT_SIZE_FILL) {
            table_track *track = visible_track(axis, span_track_position(&span, i));
            track->dimension.preferred = sulfur_pane_axis_extent(track->dimension, 0.0, false) +
                (growth.maximum > 0.0 ? fmin(growth.maximum, share) : share);
        }
    }
}

static sulfur_status measure_table_axis(sulfur_ui_table *table, table_axis *axis)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < axis->model.visible_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        size_t index = axis->model.visible[i].entry;
        const collection_entry *entry = &axis->model.store.entries[index];
        if (entry->expanded && !entry->requested && entry->first_child == NO_ITEM &&
            (entry->item.flags & SULFUR_UI_ITEM_LAZY) != 0U) {
            status = expand_entry(&axis->model, index, true, SULFUR_UI_SOURCE_PROGRAMMATIC);
        }
        table_track *track = visible_track(axis, i);
        const sulfur_ui_table_track_definition *definition = &track->track.definition;
        const sulfur_ui_table_content *headers[] = {&definition->header, &definition->footer};
        for (size_t j = 0U; j < 2U && status == SULFUR_STATUS_SUCCESS; ++j) {
            const sulfur_ui_table_content *content = headers[j];
            if (content->text != NULL || content->icon != NULL || content->image != NULL ||
                content->pane != NULL || content->control != NULL) {
                bool group = j == 0U && expandable(&axis->model.store.entries[axis->model.visible[i].entry]);
                sulfur_ui_table_style style = track_style(table, track, j != 0U, group);
                double width = 0.0, height = 0.0;
                status = measure_table_content(table, content, &style, 0.0, &width, &height);
                track->dimension.preferred = fmax(track->dimension.preferred,
                    axis->axis == SULFUR_UI_TABLE_ROWS ? height : width);
            }
        }
    }
    for (size_t i = 0U; i < table->count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_ui_table_cell *cell = &table->cells[i]->cell;
        table_axis *rows = &table->axes[SULFUR_UI_TABLE_ROWS], *columns = &table->axes[SULFUR_UI_TABLE_COLUMNS];
        size_t row = lookup(&rows->model.store, cell->row_id), column = lookup(&columns->model.store, cell->column_id);
        if (!span_has_visible_tracks(rows, cell) || !span_has_visible_tracks(columns, cell)) {
            continue;
        }
        sulfur_ui_table_style style = cell_style(table, rows->model.store.entries[row].item.user_data,
            columns->model.store.entries[column].item.user_data, &cell->style);
        double width = 0.0, height = 0.0;
        double available = axis->axis == SULFUR_UI_TABLE_ROWS ? span_extent(columns, cell) : 0.0;
        status = measure_table_content(table, &cell->content, &style, available, &width, &height);
        if (status == SULFUR_STATUS_SUCCESS) {
            account_cell_extent(axis, cell, axis->axis == SULFUR_UI_TABLE_ROWS ? height : width);
        }
    }
    for (size_t i = 0U; i < axis->model.visible_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        table_track *track = visible_track(axis, i);
        if (!track->summary_hidden && track->dimension.preferred == 0.0) {
            track->dimension.preferred = axis->model.config.item_extent;
        }
    }
    return status;
}

static void frame_axis(table_axis *axis, double origin, double available, double offset)
{
    table_band *leading = &axis->bands[0], *scrolling = &axis->bands[1], *trailing = &axis->bands[2];
    leading->origin = origin;
    leading->scroll = 0.0;
    leading->clip = fmin(leading->extent, available);
    trailing->clip = fmin(trailing->extent, available - leading->clip);
    trailing->origin = origin + available - trailing->clip;
    trailing->scroll = trailing->extent - trailing->clip;
    scrolling->origin = origin + leading->clip;
    scrolling->clip = available - leading->clip - trailing->clip;
    scrolling->scroll = offset;
}

static sulfur_status table_layout(sulfur_ui_table *table)
{
    sulfur_ui_control *control = &table->binary.control;
    sulfur_ui_insets p = sulfur_ui_control_padding(control);
    sulfur_ui_rect bounds = control->bounds;
    table_axis *rows = &table->axes[SULFUR_UI_TABLE_ROWS], *columns = &table->axes[SULFUR_UI_TABLE_COLUMNS];
    if (table->dirty || rows->model.dirty || columns->model.dirty ||
        bounds.width != table->bounds.width || bounds.height != table->bounds.height ||
        p.left != table->padding.left || p.right != table->padding.right ||
        p.top != table->padding.top || p.bottom != table->padding.bottom || control->context->theme != table->theme) {
        sulfur_status status = rebuild(&rows->model);
        if (status == SULFUR_STATUS_SUCCESS) status = rebuild(&columns->model);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        initialize_axis(rows);
        initialize_axis(columns);
        double width = fmax(0.0, bounds.width - p.left - p.right -
            table->config.row_header_width - table->config.row_footer_width);
        double height = fmax(0.0, bounds.height - p.top - p.bottom -
            table->config.column_header_height * (double)(columns->depth + 1U) - table->config.column_footer_height);
        status = measure_table_axis(table, columns);
        if (status == SULFUR_STATUS_SUCCESS) {
            size_axis(columns, width);
            status = measure_table_axis(table, rows);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            size_axis(rows, height);
            status = place_axis(columns);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = place_axis(rows);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        resolve_spans(table);
        if (table->viewport->layout.preferred_width != columns->total ||
            table->viewport->layout.preferred_height != rows->total) {
            sulfur_pane_layout layout = table->viewport->layout;
            layout.preferred_width = columns->total;
            layout.preferred_height = rows->total;
            status = sulfur_pane_set_layout(table->viewport, &layout);
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        table->dirty = false;
        table->padding = p;
        table->theme = control->context->theme;
    }
    table->bounds = bounds;
    double top = p.top + table->config.column_header_height * (double)(columns->depth + 1U);
    double left = p.left + table->config.row_header_width;
    sulfur_status status = sulfur_pane_arrange(table->viewport, (sulfur_layout_rect){
        bounds.x + left, bounds.y + top, fmax(0.0, bounds.width - left - p.right - table->config.row_footer_width),
        fmax(0.0, bounds.height - top - p.bottom - table->config.column_footer_height),
    });
    sulfur_layout_rect content;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_get_layout_bounds(table->viewport, NULL, &content);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_get_scroll(table->viewport, &table->scroll);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    table->data = (sulfur_ui_rect){content.x, content.y, content.width, content.height};
    frame_axis(rows, content.y, content.height, table->scroll.y);
    frame_axis(columns, content.x, content.width, table->scroll.x);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_ui_rect intersect_rect(sulfur_ui_rect a, sulfur_ui_rect b)
{
    double x = fmax(a.x, b.x), y = fmax(a.y, b.y);
    return (sulfur_ui_rect){x, y, fmax(0.0, fmin(a.x + a.width, b.x + b.width) - x),
        fmax(0.0, fmin(a.y + a.height, b.y + b.height) - y)};
}

static sulfur_status table_clip(sulfur_graphics_target *target, sulfur_ui_rect rect, float previous[4])
{
    sulfur_status status = sulfur_graphics_get_clip_mapped(target, previous, previous + 1, previous + 2, previous + 3);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_rect clipped = intersect_rect(rect,
        (sulfur_ui_rect){previous[0], previous[1], previous[2], previous[3]});
    return sulfur_graphics_set_clip_mapped(target, (float)clipped.x, (float)clipped.y,
        (float)clipped.width, (float)clipped.height);
}

static bool same_content(const sulfur_ui_table_content *a, const sulfur_ui_table_content *b)
{
    return a->pane != NULL ? a->pane == b->pane : a->control != NULL && a->control == b->control;
}

static void detach_table_mount(sulfur_ui_table *table, const sulfur_ui_table_content *content)
{
    table_mount **slot = &table->mounts;
    while (*slot != NULL && !same_content(content, &(*slot)->content)) {
        slot = &(*slot)->next;
    }
    if (*slot != NULL) {
        table_mount *mount = *slot;
        *slot = mount->next;
        scope_content(mount->slot, NULL);
        sulfur_pane_destroy(mount->body);
        sulfur_pane_destroy(mount->slot);
        free(mount);
        table->mount_scope_changed = true;
    }
}

static void evict_model_cells(sulfur_ui_table *table, bool all)
{
    size_t kept = 0U;
    for (size_t i = 0U; i < table->model_count; ++i) {
        table_model_cell item = table->materialized[i];
        bool editing = table->editing.row == item.position.row && table->editing.column == item.position.column;
        if (all || (!editing && item.generation != table->generation)) {
            detach_table_mount(table, &item.content);
            if (table->cell_release != NULL) {
                item.content.text = item.provided_text;
                table->cell_release(item.position.row, item.position.column, &item.content, table->cell_user);
            }
            free(item.text);
        } else {
            table->materialized[kept++] = item;
        }
    }
    table->model_count = kept;
}

static size_t model_cell_position(const sulfur_ui_table *table, table_position position)
{
    size_t first = 0U, end = table->model_count;
    while (first < end) {
        size_t middle = first + (end - first) / 2U;
        table_position item = table->materialized[middle].position;
        if (item.row < position.row || (item.row == position.row && item.column < position.column)) {
            first = middle + 1U;
        } else {
            end = middle;
        }
    }
    return first;
}

static table_model_cell *get_model_cell(sulfur_ui_table *table, table_position position)
{
    size_t index = model_cell_position(table, position);
    table_model_cell *item = index < table->model_count ? &table->materialized[index] : NULL;
    return item != NULL && item->position.row == position.row && item->position.column == position.column ? item : NULL;
}

static sulfur_status materialize_cell(sulfur_ui_table *table, table_position position, table_model_cell **cell)
{
    if (table->model_count == table->model_capacity) {
        size_t capacity = table->model_capacity == 0U ? 32U : table->model_capacity * 2U;
        if (capacity <= table->model_capacity || capacity > SIZE_MAX / sizeof(*table->materialized)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        table_model_cell *grown = realloc(table->materialized, capacity * sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        table->materialized = grown;
        table->model_capacity = capacity;
    }
    table_model_cell item = {.position = position, .generation = table->generation};
    sulfur_status status = table->cell_model(position.row, position.column, &item.content, &item.style, table->cell_user);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (item.style.fields == 0U && item.content.text == NULL && item.content.image == NULL &&
        item.content.icon == NULL && item.content.control == NULL && item.content.pane == NULL && item.content.draw == NULL) {
        if (table->cell_release != NULL) table->cell_release(position.row, position.column, &item.content, table->cell_user);
        return SULFUR_STATUS_SUCCESS;
    }
    if (!valid_table_content(&item.content) ||
        ((item.content.pane != NULL || item.content.control != NULL) && table->cell_release == NULL)) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status == SULFUR_STATUS_SUCCESS && item.content.text != NULL) {
        item.text = strdup(item.content.text);
        if (item.text == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (table->cell_release != NULL) table->cell_release(position.row, position.column, &item.content, table->cell_user);
        return status;
    }
    item.provided_text = item.content.text;
    item.content.text = item.text;
    size_t index = model_cell_position(table, position);
    table_model_cell *slot = &table->materialized[index];
    memmove(slot + 1U, slot, (table->model_count++ - index) * sizeof(*slot));
    *slot = item;
    *cell = slot;
    return SULFUR_STATUS_SUCCESS;
}

static bool table_owns_content(const sulfur_ui_table *table, const sulfur_ui_table_content *content)
{
    for (const sulfur_ui_control *owner = &table->binary.control; owner != NULL; owner = owner->viewport_owner) {
        if (owner == content->control) return true;
        for (const sulfur_pane *pane = owner->layout_parent; pane != NULL; pane = pane->parent) {
            if (pane == content->pane) return true;
        }
    }
    return false;
}

static sulfur_status ensure_table_mount(sulfur_ui_table *table, const sulfur_ui_table_content *content,
    table_mount **result)
{
    table_mount *mount = table->mounts;
    while (mount != NULL && !same_content(content, &mount->content)) {
        mount = mount->next;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (mount == NULL) {
        if ((content->pane != NULL && (content->pane->parent != NULL || content->pane->layout_modal != NULL ||
                    content->pane->window != NULL || content->pane->virtual_target != NULL)) ||
            (content->control != NULL && (content->control->context != table->binary.control.context ||
                content->control->layout_parent != NULL || content->control->modal != NULL ||
                content->control->viewport_owner != NULL || content->control == &table->binary.control))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (table_owns_content(table, content)) return SULFUR_STATUS_INVALID_ARGUMENT;
        mount = calloc(1U, sizeof(*mount));
        if (mount == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        status = sulfur_pane_create_detached(&mount->slot);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_create_detached(&mount->body);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_set_layout(mount->slot, &(sulfur_pane_layout){.overflow = SULFUR_LAYOUT_CLIP});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_insert_pane(mount->slot, mount->body, 0U, &(sulfur_layout_item){.absolute = true});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_layout_item item = {
                .width = {.mode = SULFUR_LAYOUT_SIZE_FILL, .value = 1.0},
                .height = {.mode = SULFUR_LAYOUT_SIZE_FILL, .value = 1.0},
            };
            status = content->pane != NULL ? sulfur_pane_insert_pane(mount->body, content->pane, 0U, &item) :
                sulfur_pane_insert_control(mount->body, content->control, 0U, &item);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_pane_destroy(mount->body);
            sulfur_pane_destroy(mount->slot);
            free(mount);
            return status;
        }
        mount->content = *content;
        mount->next = table->mounts;
        table->mounts = mount;
        scope_content(mount->slot, &table->binary.control);
        sulfur_pane_set_tab_inactive(mount->slot, true);
        table->mount_scope_changed = true;
    }
    *result = mount;
    return status;
}

static sulfur_status mount_table_content(sulfur_ui_table *table, const sulfur_ui_table_content *content,
    const sulfur_ui_table_style *style, sulfur_ui_rect bounds, sulfur_ui_rect clip)
{
    if (content->pane == NULL && content->control == NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_layout_insets margin = style->layout.margin;
    bounds.x += margin.left;
    bounds.y += margin.top;
    bounds.width = fmax(0.0, bounds.width - margin.left - margin.right);
    bounds.height = fmax(0.0, bounds.height - margin.top - margin.bottom);
    clip = intersect_rect(bounds, clip);
    if (clip.width == 0.0 || clip.height == 0.0) return SULFUR_STATUS_SUCCESS;
    table_mount *mount;
    sulfur_status status = ensure_table_mount(table, content, &mount);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (mount->generation == table->generation) {
        return SULFUR_STATUS_SUCCESS;
    }
    mount->generation = table->generation;
    sulfur_pane *body = mount->body;
    sulfur_pane_layout layout = style->layout;
    layout.margin = (sulfur_layout_insets){0};
    if (memcmp(&layout, &body->layout, sizeof(layout)) != 0) {
        status = sulfur_pane_set_layout(body, &layout);
    }
    sulfur_layout_item item = {
        .absolute = true, .x = bounds.x - clip.x, .y = bounds.y - clip.y,
        .width = {SULFUR_LAYOUT_SIZE_FIXED, bounds.width}, .height = {SULFUR_LAYOUT_SIZE_FIXED, bounds.height},
    };
    if (status == SULFUR_STATUS_SUCCESS &&
        memcmp(&item, &mount->slot->children[0].child.item, sizeof(item)) != 0) {
        status = sulfur_pane_insert_pane(mount->slot, body, 0U, &item);
    }
    sulfur_pane_set_tab_inactive(mount->slot, false);
    return status == SULFUR_STATUS_SUCCESS
        ? sulfur_pane_arrange(mount->slot, (sulfur_layout_rect){clip.x, clip.y, clip.width, clip.height}) : status;
}

static sulfur_ui_alignment table_alignment(int alignment)
{
    return alignment == 1 ? SULFUR_UI_ALIGN_CENTER : alignment == 2 ? SULFUR_UI_ALIGN_END : SULFUR_UI_ALIGN_START;
}

static sulfur_status draw_table_pane(sulfur_pane *pane, sulfur_graphics_target *target)
{
    if (!sulfur_pane_layout_visible(pane)) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = sulfur_pane_draw_background(pane, target);
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < pane->child_count; ++i) {
        sulfur_pane *child = pane->children[i].child.pane;
        if (child != NULL) status = draw_table_pane(child, target);
    }
    return status;
}

static sulfur_status draw_table_content(sulfur_ui_table *table, const sulfur_ui_table_content *content,
    const sulfur_ui_table_style *style, sulfur_ui_rect bounds, sulfur_ui_visual visual,
    sulfur_graphics_target *target, double scale, bool shaded)
{
    if (bounds.width <= 0.0 || bounds.height <= 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_style_values values;
    sulfur_ui_style_resolve(table->binary.control.context->theme, style->style, &visual, &values);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (style->skin != NULL) {
        status = sulfur_graphics_draw_svg(target, style->skin, NULL,
            (float)bounds.x, (float)bounds.y, (float)bounds.width, (float)bounds.height);
    } else if ((style->fields & SULFUR_UI_TABLE_CELL_APPEARANCE) != 0U) {
        sulfur_graphics_color color = style->appearance.background;
        color.alpha *= style->appearance.opacity;
        status = sulfur_graphics_fill_rounded_rect(target, (float)bounds.x, (float)bounds.y,
            (float)bounds.width, (float)bounds.height, style->appearance.radius, color);
        if (status == SULFUR_STATUS_SUCCESS && style->appearance.border.alpha > 0.0f) {
            sulfur_graphics_color border = style->appearance.border;
            border.alpha *= style->appearance.opacity;
            status = sulfur_graphics_stroke_rect(target, (float)bounds.x, (float)bounds.y,
                (float)bounds.width, (float)bounds.height, 1.0f, border);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && (visual.hovered || visual.selected ||
        (shaded && style->skin == NULL && (style->fields & SULFUR_UI_TABLE_CELL_APPEARANCE) == 0U))) {
        sulfur_graphics_color color = visual.selected ? values.focus : visual.hovered ? values.background : values.border;
        color.alpha *= (float)values.opacity * (visual.selected ? 0.42f : shaded ? 0.26f : 1.0f);
        status = sulfur_graphics_fill_rect(target, (float)bounds.x, (float)bounds.y,
            (float)bounds.width, (float)bounds.height, color);
    }
    if (status == SULFUR_STATUS_SUCCESS && (content->text != NULL || content->image != NULL || content->icon != NULL)) {
        sulfur_ui_content label = {
            .text = (char *)content->text, .image_texture = content->image, .image_region = content->region,
            .icon_svg = content->icon, .content_layout = SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT,
            .horizontal_alignment = table_alignment(style->layout.horizontal),
            .vertical_alignment = table_alignment(style->layout.vertical),
        };
        status = sulfur_ui_content_draw(&table->binary.control, &label, bounds,
            table_content_insets(style), target, scale, &values);
        sulfur_ui_content_release_texture(&label);
    }
    if (status == SULFUR_STATUS_SUCCESS && content->pane != NULL) {
        status = draw_table_pane(content->pane, target);
    }
    if (status == SULFUR_STATUS_SUCCESS && content->draw != NULL) {
        status = content->draw(target, bounds, scale, content->user);
    }
    if (status == SULFUR_STATUS_SUCCESS && table->config.separators) {
        sulfur_graphics_color separator = table->config.separator_color.alpha > 0.0f
            ? table->config.separator_color : values.border;
        status = sulfur_graphics_stroke_rect(target, (float)bounds.x, (float)bounds.y,
            (float)bounds.width, (float)bounds.height,
            (float)(table->config.separator_width > 0.0 ? table->config.separator_width : 1.0), separator);
    }
    if (status == SULFUR_STATUS_SUCCESS && visual.focus_visible) {
        status = sulfur_graphics_stroke_rect(target, (float)bounds.x + 1.0f, (float)bounds.y + 1.0f,
            (float)fmax(0.0, bounds.width - 2.0), (float)fmax(0.0, bounds.height - 2.0), 1.0f, values.focus);
    }
    return status;
}

static visible_item table_item(const table_axis *axis, size_t position)
{
    visible_item item = axis->ordered[position];
    const table_track *track = axis->model.store.entries[item.entry].item.user_data;
    const table_band *band = &axis->bands[track->band];
    item.offset += band->origin - band->scroll;
    return item;
}

static size_t band_begin(const table_axis *axis, unsigned group)
{
    const table_band *band = &axis->bands[group];
    return band->count == 0U || band->clip <= 0.0 ? band->begin + band->count :
        band->begin + find_interval(axis->ordered + band->begin, band->count, band->scroll);
}

static sulfur_ui_rect band_rect(const table_axis *rows, unsigned r, const table_axis *columns, unsigned c)
{
    return (sulfur_ui_rect){columns->bands[c].origin, rows->bands[r].origin,
        columns->bands[c].clip, rows->bands[r].clip};
}

static void span_axis_bounds(const table_axis *axis, const table_cell *cell, double *start, double *extent)
{
    bool full = axis->axis == SULFUR_UI_TABLE_ROWS ? cell->cell.full_height : cell->cell.full_width;
    if (full) {
        *start = axis->bands[0].origin;
        *extent = axis->bands[0].clip + axis->bands[1].clip + axis->bands[2].clip;
        return;
    }
    double first = INFINITY, last = -INFINITY;
    for (unsigned i = 0U; i < 3U; ++i) {
        table_interval interval = cell->spans[axis->axis][i];
        const table_band *band = &axis->bands[i];
        if (interval.first < interval.end) {
            first = fmin(first, interval.first + band->origin - band->scroll);
            last = fmax(last, interval.end + band->origin - band->scroll);
        }
    }
    if (first < last) {
        *start = first;
        *extent = last - first;
    }
}

static table_interval span_mount_interval(const table_axis *axis, const table_track *track, const table_cell *cell)
{
    const table_band *band = &axis->bands[track->band];
    size_t low = track->position, high = low;
    bool full = axis->axis == SULFUR_UI_TABLE_ROWS ? cell->cell.full_height : cell->cell.full_width;
    if (full) return (table_interval){axis->bands[0].origin, axis->bands[2].origin + axis->bands[2].clip};
    while (low > band->begin) {
        const collection_entry *entry = &axis->model.store.entries[axis->ordered[low - 1U].entry];
        if (!span_member(&cell->cell, axis->axis, entry->item.id)) break;
        --low;
    }
    while (high + 1U < band->begin + band->count) {
        const collection_entry *entry = &axis->model.store.entries[axis->ordered[high + 1U].entry];
        if (!span_member(&cell->cell, axis->axis, entry->item.id)) break;
        ++high;
    }
    visible_item first = table_item(axis, low), last = table_item(axis, high);
    return (table_interval){fmax(first.offset, band->origin), fmin(last.offset + last.extent, band->origin + band->clip)};
}

static sulfur_status visit_cell(sulfur_ui_table *table, const table_track *row, const table_track *column,
    sulfur_ui_rect bounds, sulfur_ui_rect clip, sulfur_graphics_target *target, double scale)
{
    uint64_t r = row->track.id, c = column->track.id;
    const table_cell *stored = find_cell(table, r, c);
    sulfur_ui_table_content content = {0};
    sulfur_ui_table_style overrides = {0};
    sulfur_ui_rect mount_clip = clip;
    if (stored != NULL) {
        content = stored->cell.content;
        overrides = stored->cell.style;
        if (cell_span(&stored->cell)) {
            if (target == NULL && (content.pane != NULL || content.control != NULL)) {
                table_interval y = span_mount_interval(&table->axes[SULFUR_UI_TABLE_ROWS], row, stored);
                table_interval x = span_mount_interval(&table->axes[SULFUR_UI_TABLE_COLUMNS], column, stored);
                mount_clip = (sulfur_ui_rect){x.first, y.first, x.end - x.first, y.end - y.first};
            }
            span_axis_bounds(&table->axes[SULFUR_UI_TABLE_ROWS], stored, &bounds.y, &bounds.height);
            span_axis_bounds(&table->axes[SULFUR_UI_TABLE_COLUMNS], stored, &bounds.x, &bounds.width);
            const table_track *anchor_row = get_track(&table->axes[SULFUR_UI_TABLE_ROWS], stored->cell.row_id);
            const table_track *anchor_col = get_track(&table->axes[SULFUR_UI_TABLE_COLUMNS], stored->cell.column_id);
            row = anchor_row == NULL ? row : anchor_row;
            column = anchor_col == NULL ? column : anchor_col;
        }
    } else if (table->cell_model != NULL) {
        table_position position = {r, c};
        table_model_cell *item = get_model_cell(table, position);
        if (item == NULL && target == NULL) {
            sulfur_status status = materialize_cell(table, position, &item);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (item != NULL) {
            item->generation = table->generation;
            content = item->content;
            overrides = item->style;
        }
    }
    sulfur_ui_table_style style = cell_style(table, row, column, &overrides);
    if (target == NULL) {
        return mount_table_content(table, &content, &style, bounds, mount_clip);
    }
    sulfur_ui_visual visual = sulfur_ui_control_visual(&table->binary.control, false,
        sulfur_ui_table_is_selected(table, row->track.id, column->track.id));
    visual.enabled &= ((row->track.definition.flags | column->track.definition.flags) &
        SULFUR_UI_TABLE_TRACK_DISABLED) == 0U;
    visual.hovered = table->hovered.row == row->track.id && table->hovered.column == column->track.id;
    visual.focus_visible &= table->focused.row == row->track.id && table->focused.column == column->track.id;
    bool shaded = (table->config.alternating_rows && (row->position & 1U) != 0U) ||
        (table->config.alternating_columns && (column->position & 1U) != 0U);
    float previous[4];
    sulfur_status status = table_clip(target, clip, previous);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = draw_table_content(table, &content, &style, bounds, visual, target, scale, shaded);
    sulfur_status restored = sulfur_graphics_set_clip_mapped(target, previous[0], previous[1], previous[2], previous[3]);
    return status == SULFUR_STATUS_SUCCESS ? restored : status;
}

static sulfur_status visit_cells(sulfur_ui_table *table, sulfur_graphics_target *target, double scale)
{
    table_axis *rows = &table->axes[SULFUR_UI_TABLE_ROWS], *columns = &table->axes[SULFUR_UI_TABLE_COLUMNS];
    for (unsigned rb = 0U; rb < 3U; ++rb) {
        const table_band *r = &rows->bands[rb];
        for (size_t ri = band_begin(rows, rb); ri < r->begin + r->count; ++ri) {
            visible_item y = table_item(rows, ri);
            if (y.offset >= r->origin + r->clip) break;
            const table_track *row = rows->model.store.entries[y.entry].item.user_data;
            if (row->summary_hidden) continue;
            for (unsigned cb = 0U; cb < 3U; ++cb) {
                const table_band *c = &columns->bands[cb];
                sulfur_ui_rect band = band_rect(rows, rb, columns, cb);
                for (size_t ci = band_begin(columns, cb); ci < c->begin + c->count; ++ci) {
                    visible_item x = table_item(columns, ci);
                    if (x.offset >= c->origin + c->clip) break;
                    const table_track *column = columns->model.store.entries[x.entry].item.user_data;
                    sulfur_ui_rect bounds = {x.offset, y.offset, x.extent, y.extent};
                    sulfur_ui_rect clip = intersect_rect(bounds, band);
                    if (clip.width == 0.0 || clip.height == 0.0) continue;
                    sulfur_status status = visit_cell(table, row, column, bounds, clip, target, scale);
                    if (status != SULFUR_STATUS_SUCCESS) return status;
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status visit_track_content(sulfur_ui_table *table, table_axis *axis, const table_track *track,
    const collection_entry *entry, sulfur_ui_rect bounds, sulfur_ui_rect clip, bool footer,
    sulfur_graphics_target *target, double scale)
{
    bool row = axis->axis == SULFUR_UI_TABLE_ROWS;
    const sulfur_ui_table_content *content = footer ? &track->track.definition.footer : &track->track.definition.header;
    double indent = row ? table->config.indentation * (double)entry->depth : 0.0;
    bool disclosure = !footer && expandable(entry);
    sulfur_ui_table_style style = track_style(table, track, footer, disclosure);
    double indicator_width = table->config.indentation;
    if (!footer) {
        style.layout.padding.left += indent + (disclosure ? indicator_width : 0.0);
    }
    if (target == NULL) {
        return mount_table_content(table, content, &style, bounds, clip);
    }
    sulfur_ui_visual visual = sulfur_ui_control_visual(&table->binary.control, false,
        sulfur_ui_collection_is_selected(&axis->model, track->track.id));
    visual.enabled &= eligible(entry);
    visual.hovered = row ? table->hovered.row == track->track.id && table->hovered.column == 0U :
        table->hovered.column == track->track.id && table->hovered.row == 0U;
    visual.focus_visible = false;
    float previous[4];
    sulfur_status status = table_clip(target, clip, previous);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = draw_table_content(table, content, &style, bounds, visual, target, scale, true);
    if (status == SULFUR_STATUS_SUCCESS && disclosure && indicator_width > 0.0) {
        sulfur_ui_style_values values;
        sulfur_ui_style_resolve(table->binary.control.context->theme, style.style, &visual, &values);
        double height = fmin(indicator_width, bounds.height);
        status = sulfur_ui_draw_disclosure(target, (sulfur_ui_rect){bounds.x + indent,
            bounds.y + (bounds.height - height) * 0.5, indicator_width, height}, entry->expanded ? 1.0 : 0.0, values.text);
    }
    sulfur_status restored = sulfur_graphics_set_clip_mapped(target, previous[0], previous[1], previous[2], previous[3]);
    return status == SULFUR_STATUS_SUCCESS ? restored : status;
}

static sulfur_status visit_headings(sulfur_ui_table *table, table_axis *axis,
    sulfur_graphics_target *target, double scale)
{
    bool row = axis->axis == SULFUR_UI_TABLE_ROWS;
    sulfur_ui_rect data = table->data;
    double header = row ? table->config.row_header_width : table->config.column_header_height;
    double footer = row ? table->config.row_footer_width : table->config.column_footer_height;
    if (header == 0.0 && footer == 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint64_t pass = ++table->heading_pass;
    for (unsigned b = 0U; b < 3U; ++b) {
        const table_band *band = &axis->bands[b];
        size_t first = band_begin(axis, b);
        double last = band->origin + band->clip;
        for (size_t i = first; i < band->begin + band->count; ++i) {
            visible_item item = table_item(axis, i);
            if (item.offset >= last) break;
            const collection_entry *entry = &axis->model.store.entries[item.entry];
            const table_track *track = entry->item.user_data;
            double begin = fmax(item.offset, band->origin);
            double end = fmin(item.offset + item.extent, last);
            if (!row && header > 0.0) {
                size_t index = item.entry;
                while (index != NO_ITEM) {
                    const collection_entry *heading = &axis->model.store.entries[index];
                    table_track *group = heading->item.user_data;
                    if (group->headers_drawn[b] == pass) break;
                    group->headers_drawn[b] = pass;
                    double start = group->header[b].first + band->origin - band->scroll;
                    double finish = group->header[b].end + band->origin - band->scroll;
                    double x = fmax(start, band->origin);
                    double width = fmin(finish, last) - x;
                    if (width > 0.0) {
                        double y = data.y - header * (double)(axis->depth + 1U - heading->depth);
                        sulfur_status status = visit_track_content(table, axis, group, heading,
                            (sulfur_ui_rect){start, y, finish - start, header}, (sulfur_ui_rect){x, y, width, header},
                            false, target, scale);
                        if (status != SULFUR_STATUS_SUCCESS) return status;
                    }
                    index = lookup(&axis->model.store, heading->item.parent_id);
                }
            }
            for (unsigned edge = 0U; edge < 2U; ++edge) {
                if (!row && edge == 0U) continue;
                double extent = edge == 0U ? header : footer;
                if (extent <= 0.0 || end <= begin) continue;
                double cross = row ? (edge == 0U ? data.x - header : data.x + data.width) :
                    (edge == 0U ? data.y - header * (double)(axis->depth + 1U - entry->depth) : data.y + data.height);
                sulfur_ui_rect bounds = row ? (sulfur_ui_rect){cross, item.offset, extent, item.extent} :
                    (sulfur_ui_rect){item.offset, cross, item.extent, extent};
                sulfur_ui_rect clip = row ? (sulfur_ui_rect){cross, begin, extent, end - begin} :
                    (sulfur_ui_rect){begin, cross, end - begin, extent};
                sulfur_status status = visit_track_content(table, axis, track, entry, bounds, clip, edge != 0U,
                    target, scale);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_table(sulfur_ui_control *control)
{
    sulfur_ui_table *table = (sulfur_ui_table *)control->binary;
    if (table->busy) return SULFUR_STATUS_SUCCESS;
    ++control->context->operation_depth;
    sulfur_pane_scroll before = table->scroll;
    sulfur_ui_rect bounds = table->bounds;
    for (const table_mount *mount = table->mounts; mount != NULL; mount = mount->next) {
        if (mount->layout_revision != mount->slot->layout_revision) {
            table->dirty = true;
            break;
        }
    }
    sulfur_ui_insets padding = table->padding;
    sulfur_ui_theme theme = table->theme;
    bool changed = table->dirty || table->generation == 0U;
    table->busy = true;
    sulfur_status status = table_layout(table);
    changed |= before.x != table->scroll.x || before.y != table->scroll.y ||
        bounds.x != table->bounds.x || bounds.y != table->bounds.y ||
        bounds.width != table->bounds.width || bounds.height != table->bounds.height ||
        padding.left != table->padding.left || padding.right != table->padding.right ||
        padding.top != table->padding.top || padding.bottom != table->padding.bottom || theme != table->theme;
    if (status == SULFUR_STATUS_SUCCESS && changed) {
        ++table->generation;
        status = visit_cells(table, NULL, 1.0);
        if (status == SULFUR_STATUS_SUCCESS) status = visit_headings(table, &table->axes[0], NULL, 1.0);
        if (status == SULFUR_STATUS_SUCCESS) status = visit_headings(table, &table->axes[1], NULL, 1.0);
        evict_model_cells(table, false);
        for (table_mount *mount = table->mounts; mount != NULL; mount = mount->next) {
            sulfur_pane_set_tab_inactive(mount->slot, mount->generation != table->generation);
            mount->layout_revision = mount->slot->layout_revision;
        }
    }
    if (table->mount_scope_changed) {
        sulfur_ui_resort(control->context);
        table->mount_scope_changed = false;
    }
    if (status != SULFUR_STATUS_SUCCESS) table->dirty = true;
    table->busy = false;
    --control->context->operation_depth;
    return status;
}

static sulfur_status render_table(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_table *table = (sulfur_ui_table *)control->binary;
    sulfur_status status = prepare_table(control);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_ui_visual visual = sulfur_ui_control_visual(control, false, false);
    sulfur_ui_style_values values;
    sulfur_ui_style_resolve(control->context->theme, control->style, &visual, &values);
    bool painted;
    status = sulfur_ui_artwork_draw(&table->binary, SULFUR_UI_ARTWORK_BACKGROUND, &visual,
        table->bounds, target, scale, values.opacity, &painted);
    if (status == SULFUR_STATUS_SUCCESS && !painted) {
        status = sulfur_ui_indicator_draw_surface(table->bounds, values.radius, 1.0, &values, target);
    }
    table->busy = true;
    if (status == SULFUR_STATUS_SUCCESS) status = visit_cells(table, target, scale);
    if (status == SULFUR_STATUS_SUCCESS) status = visit_headings(table, &table->axes[0], target, scale);
    if (status == SULFUR_STATUS_SUCCESS) status = visit_headings(table, &table->axes[1], target, scale);
    table->busy = false;
    return status;
}

sulfur_status sulfur_ui_table_set_scroll(sulfur_ui_table *table, double x, double y)
{
    if (table == NULL || !isfinite(x) || !isfinite(y)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (table->busy) return SULFUR_STATUS_RESOURCE_BUSY;
    sulfur_status status = prepare_table(&table->binary.control);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_set_scroll(table->viewport, x, y);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_control_redraw(&table->binary.control);
        sulfur_ui_notify_dirty(table->binary.control.context);
    }
    return status;
}

sulfur_status sulfur_ui_table_get_scroll(sulfur_ui_table *table, sulfur_pane_scroll *scroll)
{
    if (table == NULL || scroll == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_status status = prepare_table(&table->binary.control);
    if (status == SULFUR_STATUS_SUCCESS) *scroll = table->scroll;
    return status;
}

static bool same_position(table_position a, table_position b)
{
    return a.row == b.row && a.column == b.column;
}

static bool available_track(const table_axis *axis, uint64_t id)
{
    size_t index = lookup(&axis->model.store, id);
    return index != NO_ITEM && eligible(&axis->model.store.entries[index]);
}

bool sulfur_ui_table_is_selected(const sulfur_ui_table *table, uint64_t row, uint64_t column)
{
    if (table == NULL) return false;
    if (table->config.selection == SULFUR_UI_TABLE_SELECT_ROW) {
        return sulfur_ui_collection_is_selected(&table->axes[0].model, row);
    }
    if (table->config.selection == SULFUR_UI_TABLE_SELECT_COLUMN) {
        return sulfur_ui_collection_is_selected(&table->axes[1].model, column);
    }
    if (sulfur_ui_selection_ids_contains(&table->rows, row) &&
        sulfur_ui_selection_ids_contains(&table->columns, column)) {
        for (size_t i = 0U; i < table->deselected.count; ++i) {
            if (same_position(table->selection[table->deselected.ids[i] - 1U], (table_position){row, column})) {
                return false;
            }
        }
        return true;
    }
    for (size_t i = 0U; i < table->cell_ids.count; ++i) {
        if (same_position(table->selection[table->cell_ids.ids[i] - 1U], (table_position){row, column})) {
            return true;
        }
    }
    return false;
}

static sulfur_status select_table(sulfur_ui_table *table, table_position position, bool selected, bool exclusive,
    sulfur_ui_activation_source source)
{
    if (table->config.selection != SULFUR_UI_TABLE_SELECT_CELL) {
        table_axis *axis = &table->axes[table->config.selection == SULFUR_UI_TABLE_SELECT_ROW ? 0 : 1];
        size_t index = lookup(&axis->model.store, axis->axis == SULFUR_UI_TABLE_ROWS ? position.row : position.column);
        return index == NO_ITEM ? SULFUR_STATUS_INVALID_ARGUMENT :
            select_entry(&axis->model, index, selected, exclusive, source);
    }
    if (!available_track(&table->axes[0], position.row) || !available_track(&table->axes[1], position.column)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool range = sulfur_ui_selection_ids_contains(&table->rows, position.row) &&
        sulfur_ui_selection_ids_contains(&table->columns, position.column);
    size_t index = table->selection_count;
    for (size_t i = 0U; i < table->selection_count; ++i) {
        if (same_position(table->selection[i], position)) {
            index = i;
            break;
        }
    }
    if (index == table->selection_count) {
        if (!selected && !range) return SULFUR_STATUS_SUCCESS;
        if (table->selection_count == table->selection_capacity) {
            size_t capacity = table->selection_capacity == 0U ? 8U : table->selection_capacity * 2U;
            if (capacity <= table->selection_capacity || capacity > SIZE_MAX / sizeof(*table->selection)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            table_position *grown = realloc(table->selection, capacity * sizeof(*grown));
            if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            table->selection = grown;
            table->selection_capacity = capacity;
        }
        table->selection[table->selection_count++] = position;
    }
    bool changed;
    sulfur_status status = sulfur_ui_selection_ids_set(range && !exclusive ? &table->deselected : &table->cell_ids,
        index + 1U, range && !exclusive ? !selected : selected, exclusive || !table->config.multiple, &changed);
    if (status == SULFUR_STATUS_SUCCESS && (exclusive || !table->config.multiple)) {
        changed |= table->rows.count != 0U || table->columns.count != 0U;
        table->rows.count = table->columns.count = 0U;
        table->deselected.count = 0U;
        if (selected) {
            table->selection[0] = position;
            table->selection_count = 1U;
            table->cell_ids.ids[0] = 1U;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && changed) {
        sulfur_ui_control_redraw(&table->binary.control);
        status = table_event(table, (sulfur_ui_table_event){.kind = SULFUR_UI_TABLE_SELECTION_CHANGED,
            .source = source, .row_id = position.row, .column_id = position.column, .selected = selected});
    }
    return status;
}

sulfur_status sulfur_ui_table_select(sulfur_ui_table *table, uint64_t row, uint64_t column, bool selected)
{
    if (table == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (table->busy) return SULFUR_STATUS_RESOURCE_BUSY;
    sulfur_status status = select_table(table, (table_position){row, column}, selected, false,
        SULFUR_UI_SOURCE_PROGRAMMATIC);
    sulfur_ui_notify_dirty(table->binary.control.context);
    return status;
}

static sulfur_status range_ids(const table_axis *axis, uint64_t a, uint64_t b, uint64_t **ids, size_t *count)
{
    size_t start = lookup(&axis->model.store, a), end = lookup(&axis->model.store, b);
    if (start == NO_ITEM || end == NO_ITEM) return SULFUR_STATUS_INVALID_ARGUMENT;
    start = axis->model.store.entries[start].visible;
    end = axis->model.store.entries[end].visible;
    if (start == NO_ITEM || end == NO_ITEM) return SULFUR_STATUS_INVALID_ARGUMENT;
    size_t first = start < end ? start : end, last = start < end ? end : start;
    *ids = malloc((last - first + 1U) * sizeof(**ids));
    if (*ids == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *count = 0U;
    for (size_t i = first; i <= last; ++i) {
        const collection_entry *entry = &axis->model.store.entries[axis->model.visible[i].entry];
        if (eligible(entry)) (*ids)[(*count)++] = entry->item.id;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status select_table_range(sulfur_ui_table *table, table_position first, table_position last,
    sulfur_ui_activation_source source)
{
    if (!table->config.multiple) return select_table(table, last, true, true, source);
    sulfur_status status = prepare_table(&table->binary.control);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    bool cell = table->config.selection == SULFUR_UI_TABLE_SELECT_CELL;
    uint64_t *rows = NULL, *columns = NULL;
    size_t row_count = 0U, column_count = 0U;
    if (cell || table->config.selection == SULFUR_UI_TABLE_SELECT_ROW) {
        status = range_ids(&table->axes[0], first.row, last.row, &rows, &row_count);
    }
    if (status == SULFUR_STATUS_SUCCESS && (cell || table->config.selection == SULFUR_UI_TABLE_SELECT_COLUMN)) {
        status = range_ids(&table->axes[1], first.column, last.column, &columns, &column_count);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(rows);
        free(columns);
        return status;
    }
    bool changed;
    if (rows != NULL) {
        sulfur_ui_selected_ids *selection = cell ? &table->rows : &table->axes[0].model.selection;
        sulfur_ui_selection_ids_replace(selection, rows, row_count, &changed);
    }
    if (columns != NULL) {
        sulfur_ui_selected_ids *selection = cell ? &table->columns : &table->axes[1].model.selection;
        sulfur_ui_selection_ids_replace(selection, columns, column_count, &changed);
    }
    table->cell_ids.count = 0U;
    table->deselected.count = 0U;
    table->selection_count = 0U;
    sulfur_ui_control_redraw(&table->binary.control);
    return table_event(table, (sulfur_ui_table_event){.kind = SULFUR_UI_TABLE_SELECTION_CHANGED, .source = source,
        .row_id = last.row, .column_id = last.column, .selected = true});
}

sulfur_status sulfur_ui_table_select_range(sulfur_ui_table *table, uint64_t first_row, uint64_t first_column,
    uint64_t last_row, uint64_t last_column)
{
    if (table == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (table->busy) return SULFUR_STATUS_RESOURCE_BUSY;
    sulfur_status status = select_table_range(table, (table_position){first_row, first_column},
        (table_position){last_row, last_column}, SULFUR_UI_SOURCE_PROGRAMMATIC);
    sulfur_ui_notify_dirty(table->binary.control.context);
    return status;
}

sulfur_status sulfur_ui_table_autosize_track(sulfur_ui_table *table, sulfur_ui_table_axis which, uint64_t id)
{
    table_axis *axis = get_axis(table, which);
    table_track *track = axis == NULL ? NULL : get_track(axis, id);
    if (track == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (table->busy) return SULFUR_STATUS_RESOURCE_BUSY;
    sulfur_status status = prepare_table(&table->binary.control);
    return status == SULFUR_STATUS_SUCCESS ? resize_table_track(axis, track, track->dimension.preferred, true,
        SULFUR_UI_SOURCE_PROGRAMMATIC) : status;
}

static table_track *hit_track(const table_axis *axis, double coordinate)
{
    for (unsigned group = 0U; group < 3U; ++group) {
        const table_band *band = &axis->bands[group];
        if (coordinate < band->origin || coordinate >= band->origin + band->clip || band->count == 0U) continue;
        size_t position = find_interval(axis->ordered + band->begin, band->count,
            coordinate - band->origin + band->scroll);
        if (position < band->count) {
            return axis->model.store.entries[axis->ordered[band->begin + position].entry].item.user_data;
        }
    }
    return NULL;
}

typedef struct table_hit {
    table_position position;
    table_axis *axis;
    table_track *track;
    double coordinate;
    bool disclosure, resize;
} table_hit;

static table_hit hit_table(sulfur_ui_table *table, double x, double y)
{
    table_hit hit = {0};
    sulfur_ui_rect data = table->data;
    table_axis *rows = &table->axes[0], *columns = &table->axes[1];
    table_track *row = hit_track(rows, y), *column = hit_track(columns, x);
    if (row != NULL && column != NULL) {
        if (row->summary_hidden) return hit;
        const table_cell *cell = find_cell(table, row->track.id, column->track.id);
        hit.position = cell == NULL ? (table_position){row->track.id, column->track.id} :
            (table_position){cell->cell.row_id, cell->cell.column_id};
        return hit;
    }
    double leading_y = data.y - table->config.column_header_height * (double)(columns->depth + 1U);
    if (row != NULL && x >= data.x - table->config.row_header_width && x < data.x) {
        hit.axis = rows;
        hit.track = row;
        hit.position.row = row->track.id;
        hit.coordinate = y;
    } else if (column != NULL && y >= leading_y && y < data.y) {
        size_t depth = (size_t)((y - leading_y) / table->config.column_header_height);
        size_t index = lookup(&columns->model.store, column->track.id);
        while (index != NO_ITEM && columns->model.store.entries[index].depth > depth) {
            index = lookup(&columns->model.store, columns->model.store.entries[index].item.parent_id);
        }
        if (index != NO_ITEM && columns->model.store.entries[index].depth == depth) {
            hit.axis = columns;
            hit.track = columns->model.store.entries[index].item.user_data;
            hit.position.column = hit.track->track.id;
        }
        hit.coordinate = x;
    }
    if (hit.track != NULL) {
        visible_item item = table_item(hit.axis, hit.track->position);
        const collection_entry *entry = &hit.axis->model.store.entries[item.entry];
        if (!eligible(entry)) return (table_hit){0};
        double distance = item.offset + item.extent - hit.coordinate;
        hit.resize = distance >= 0.0 && distance < 5.0 &&
            (hit.track->track.definition.flags & SULFUR_UI_TABLE_TRACK_RESIZABLE) != 0U;
        unsigned group = column == NULL ? 0U : column->band;
        const table_band *band = &columns->bands[group];
        double left = hit.axis == rows ? data.x - table->config.row_header_width +
            table->config.indentation * (double)entry->depth :
            hit.track->header[group].first + band->origin - band->scroll;
        hit.disclosure = !hit.resize && expandable(entry) && x >= left && x < left + table->config.indentation;
    }
    return hit;
}

static void table_pointer_moved(sulfur_ui_control *control, double x, double y)
{
    sulfur_ui_table *table = (sulfur_ui_table *)control->binary;
    table_position next = hit_table(table, x, y).position;
    if (!same_position(next, table->hovered)) {
        table->hovered = next;
        sulfur_ui_control_redraw(control);
    }
}

static void table_pointer_left(sulfur_ui_control *control)
{
    sulfur_ui_table *table = (sulfur_ui_table *)control->binary;
    table->hovered = (table_position){0};
    sulfur_ui_control_redraw(control);
}

static sulfur_status table_activation(sulfur_ui_table *table, table_position position, sulfur_ui_activation_source source)
{
    return table_event(table, (sulfur_ui_table_event){.kind = SULFUR_UI_TABLE_ACTIVATED,
        .source = source, .row_id = position.row, .column_id = position.column});
}

static sulfur_status table_interact(sulfur_ui_control *control, const sulfur_ui_interaction *event, bool *handled)
{
    sulfur_ui_table *table = (sulfur_ui_table *)control->binary;
    *handled = true;
    if (event->kind == SULFUR_UI_INTERACTION_CANCEL || event->kind == SULFUR_UI_INTERACTION_CONTACT_CANCEL) {
        table->drag_id = 0U;
        table->sizing = table->dragging = false;
        table->pressed = (table_position){0};
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = prepare_table(control);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    table_hit hit = hit_table(table, event->x, event->y);
    if (event->kind == SULFUR_UI_INTERACTION_BEGIN) {
        table->pressed = hit.position;
        if (hit.axis != NULL) {
            table->drag_axis = hit.axis->axis;
            table->drag_id = hit.track->track.id;
            table->drag_parent = hit.track->track.parent_id;
            table->drag_origin = hit.coordinate;
            table->drag_extent = hit.axis->ordered[hit.track->position].extent;
            table->sizing = hit.resize;
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (event->kind == SULFUR_UI_INTERACTION_MOVE) {
        table_axis *axis = &table->axes[table->drag_axis];
        table_track *track = get_track(axis, table->drag_id);
        if (track != NULL) {
            double coordinate = axis->axis == SULFUR_UI_TABLE_ROWS ? event->y : event->x;
            double delta = coordinate - table->drag_origin;
            if (table->sizing) {
                return resize_table_track(axis, track, fmax(0.0, table->drag_extent + delta), true, event->source);
            }
            table->dragging |= fabs(delta) >= 6.0 &&
                (track->track.definition.flags & SULFUR_UI_TABLE_TRACK_REORDERABLE) != 0U;
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (table->sizing || table->dragging) {
        bool reorder = table->dragging && hit.axis == &table->axes[table->drag_axis] &&
            hit.track != NULL && hit.track->track.parent_id == table->drag_parent && hit.track->track.id != table->drag_id;
        uint64_t id = table->drag_id;
        table->drag_id = 0U;
        table->sizing = table->dragging = false;
        if (reorder) {
            collection_storage *store = &hit.axis->model.store;
            size_t index = lookup(store, id);
            if (index != NO_ITEM) {
                uint64_t before = hit.track->track.id;
                visible_item item = table_item(hit.axis, hit.track->position);
                if (hit.coordinate >= item.offset + item.extent * 0.5) {
                    size_t next = store->entries[item.entry].next;
                    if (next == index) next = store->entries[next].next;
                    before = next == NO_ITEM ? 0U : store->entries[next].item.id;
                }
                status = move_entry(&hit.axis->model, index, table->drag_parent, before, event->source);
                return table_dirty(table, status);
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    table->drag_id = 0U;
    if (!same_position(table->pressed, hit.position)) return SULFUR_STATUS_SUCCESS;
    if (hit.axis != NULL) {
        if (hit.disclosure) {
            size_t index = lookup(&hit.axis->model.store, hit.track->track.id);
            return expand_table_track(hit.axis, hit.track->track.id, !hit.axis->model.store.entries[index].expanded, event->source);
        }
        bool select = hit.axis->axis == SULFUR_UI_TABLE_ROWS
            ? table->config.selection == SULFUR_UI_TABLE_SELECT_ROW : table->config.selection == SULFUR_UI_TABLE_SELECT_COLUMN;
        if (select) status = select_table(table, hit.position, true, true, event->source);
        if (status == SULFUR_STATUS_SUCCESS) status = track_event(hit.axis, hit.track->track.id,
            SULFUR_UI_TABLE_HEADER_ACTIVATED, event->source, hit.track->track.parent_id, 0.0, true);
        return status;
    }
    if (hit.position.row == 0U || hit.position.column == 0U) return SULFUR_STATUS_SUCCESS;
    if (!available_track(&table->axes[0], hit.position.row) ||
        !available_track(&table->axes[1], hit.position.column)) return SULFUR_STATUS_SUCCESS;
    table->focused = hit.position;
    if (control->context->shift_down && table->anchor.row != 0U && table->anchor.column != 0U) {
        status = select_table_range(table, table->anchor, hit.position, event->source);
    } else {
        table->anchor = hit.position;
        bool toggle = table->config.multiple && sulfur_ui_table_is_selected(table, hit.position.row, hit.position.column);
        status = select_table(table, hit.position, !toggle, !table->config.multiple, event->source);
    }
    return status == SULFUR_STATUS_SUCCESS ? table_activation(table, hit.position, event->source) : status;
}

static uint64_t next_table_id(const table_axis *axis, uint64_t id, int step)
{
    size_t index = lookup(&axis->model.store, id);
    size_t position = index == NO_ITEM ? NO_ITEM : axis->model.store.entries[index].visible;
    if (position == NO_ITEM) {
        position = 0U;
        step = 0;
    }
    while (position < axis->model.visible_count) {
        if (step < 0 && position == 0U) break;
        position = step < 0 ? position - 1U : position + (size_t)step;
        if (position >= axis->model.visible_count) break;
        const collection_entry *entry = &axis->model.store.entries[axis->model.visible[position].entry];
        if (eligible(entry) && axis->model.visible[position].extent > 0.0 &&
            !visible_track(axis, position)->summary_hidden) return entry->item.id;
        if (step == 0) step = 1;
    }
    return id;
}

static double table_reveal(const table_axis *axis, uint64_t id)
{
    const table_track *track = get_track(axis, id);
    const table_band *band = &axis->bands[1];
    if (track == NULL || track->band != 1U ||
        axis->model.store.entries[lookup(&axis->model.store, id)].visible == NO_ITEM) {
        return band->scroll;
    }
    visible_item item = axis->ordered[track->position];
    return item.offset < band->scroll || item.extent > band->clip ? item.offset :
        fmax(band->scroll, item.offset + item.extent - band->clip);
}

static sulfur_status table_input(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    sulfur_ui_table *table = (sulfur_ui_table *)control->binary;
    sulfur_status status = prepare_table(control);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (event->kind == SULFUR_INPUT_SCROLLED && isfinite(event->value)) {
        bool vertical = event->control_index != 1U && (event->modifiers & SULFUR_INPUT_MOD_SHIFT) == 0U;
        double delta = event->value * table->axes[vertical ? 0 : 1].model.config.item_extent;
        *handled = sulfur_pane_scroll_by(table->viewport, vertical, delta) != delta;
        if (*handled) sulfur_ui_control_redraw(control);
        return SULFUR_STATUS_SUCCESS;
    }
    bool controller = source == SULFUR_UI_SOURCE_CONTROLLER;
    if (controller ? event->kind != SULFUR_INPUT_BUTTON_PRESSED :
        (event->kind != SULFUR_INPUT_KEY_PRESSED && event->kind != SULFUR_INPUT_KEY_REPEATED)) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_ui_input_bindings *keys = &control->context->config.bindings;
    int vertical = (code == (controller ? BTN_DPAD_DOWN : keys->down)) - (code == (controller ? BTN_DPAD_UP : keys->up));
    int horizontal = (code == (controller ? BTN_DPAD_RIGHT : keys->right)) - (code == (controller ? BTN_DPAD_LEFT : keys->left));
    bool activate = code == (controller ? (keys->controller_activate == 0U ? BTN_SOUTH : keys->controller_activate) :
        keys->enter);
    bool select = !controller && code == keys->space;
    if (vertical == 0 && horizontal == 0 && !activate && !select) return SULFUR_STATUS_SUCCESS;
    table_position position = {
        .row = next_table_id(&table->axes[0], table->focused.row, vertical),
        .column = next_table_id(&table->axes[1], table->focused.column, horizontal),
    };
    if (position.row == 0U || position.column == 0U) return SULFUR_STATUS_SUCCESS;
    table->focused = position;
    *handled = true;
    if (activate) return table_activation(table, position, source);
    if (control->context->shift_down && table->anchor.row != 0U && table->anchor.column != 0U) {
        status = select_table_range(table, table->anchor, position, source);
    } else {
        table->anchor = position;
        bool toggle = select && table->config.multiple && sulfur_ui_table_is_selected(table, position.row, position.column);
        status = select_table(table, position, !toggle, !select || !table->config.multiple, source);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_scroll(table->viewport, table_reveal(&table->axes[1], position.column),
            table_reveal(&table->axes[0], position.row));
    }
    sulfur_ui_control_redraw(control);
    return status;
}

sulfur_status sulfur_ui_table_edit(sulfur_ui_table *table, uint64_t row, uint64_t column,
    sulfur_ui_table_event_kind action)
{
    if (table == NULL || !available_track(&table->axes[0], row) || !available_track(&table->axes[1], column) ||
        action < SULFUR_UI_TABLE_EDIT_STARTED || action > SULFUR_UI_TABLE_EDIT_CANCELLED) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (table->busy) return SULFUR_STATUS_RESOURCE_BUSY;
    table_position position = {row, column};
    if (action == SULFUR_UI_TABLE_EDIT_STARTED ? table->editing.row != 0U : !same_position(position, table->editing)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *context = table->binary.control.context;
    ++context->operation_depth;
    sulfur_status status = table->config.edit == NULL ? SULFUR_STATUS_SUCCESS :
        table->config.edit(row, column, action, table->config.edit_user);
    if (status == SULFUR_STATUS_SUCCESS) {
        table->editing = action == SULFUR_UI_TABLE_EDIT_STARTED ? position : (table_position){0};
        status = table_event(table, (sulfur_ui_table_event){.kind = action, .source = SULFUR_UI_SOURCE_PROGRAMMATIC,
            .row_id = row, .column_id = column});
        if (action != SULFUR_UI_TABLE_EDIT_STARTED) {
            table->dirty = true;
            sulfur_ui_control_redraw(&table->binary.control);
        }
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_table_get_accessibility(sulfur_ui_table *table, uint64_t row, uint64_t column,
    sulfur_ui_accessibility *info)
{
    if (table == NULL || info == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (row == 0U && column == 0U) return sulfur_ui_control_get_accessibility(&table->binary.control, info);
    table_axis *rows = &table->axes[0], *columns = &table->axes[1];
    size_t ri = lookup(&rows->model.store, row), ci = lookup(&columns->model.store, column);
    if ((row != 0U && ri == NO_ITEM) || (column != 0U && ci == NO_ITEM)) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_status status = prepare_table(&table->binary.control);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const collection_entry *re = ri == NO_ITEM ? NULL : &rows->model.store.entries[ri];
    const collection_entry *ce = ci == NO_ITEM ? NULL : &columns->model.store.entries[ci];
    const table_track *rt = re == NULL ? NULL : re->item.user_data;
    const table_track *ct = ce == NULL ? NULL : ce->item.user_data;
    const table_cell *cell = rt != NULL && ct != NULL ? find_cell(table, row, column) : NULL;
    const table_model_cell *model = cell == NULL && rt != NULL && ct != NULL
        ? get_model_cell(table, (table_position){row, column}) : NULL;
    sulfur_ui_rect bounds = table->data;
    if (re != NULL && re->visible != NO_ITEM) {
        visible_item item = table_item(rows, rt->position);
        bounds.y = item.offset;
        bounds.height = item.extent;
    }
    if (ce != NULL && ce->visible != NO_ITEM) {
        visible_item item = table_item(columns, ct->position);
        bounds.x = item.offset;
        bounds.width = item.extent;
    }
    if (cell != NULL && cell_span(&cell->cell)) {
        span_axis_bounds(rows, cell, &bounds.y, &bounds.height);
        span_axis_bounds(columns, cell, &bounds.x, &bounds.width);
    }
    if (row == 0U) {
        bounds.y = table->data.y - table->config.column_header_height * (double)(columns->depth + 1U - ce->depth);
        bounds.height = table->config.column_header_height;
    } else if (column == 0U) {
        bounds.x = table->data.x - table->config.row_header_width;
        bounds.width = table->config.row_header_width;
    }
    const collection_entry *entry = row == 0U ? ce : column == 0U ? re : NULL;
    size_t index = row == 0U ? ci : ri;
    const table_axis *axis = row == 0U ? columns : rows;
    bool visible = (re == NULL || re->visible != NO_ITEM) && (ce == NULL || ce->visible != NO_ITEM) &&
        (row != 0U || table->config.column_header_height > 0.0) &&
        (column != 0U || table->config.row_header_width > 0.0);
    if (visible && rt != NULL && ct != NULL) visible = !rt->summary_hidden && !ct->summary_hidden;
    if (visible && row == 0U) {
        double first = INFINITY, end = -INFINITY;
        for (unsigned i = 0U; i < 3U; ++i) {
            const table_band *band = &columns->bands[i];
            double start = fmax(band->origin, ct->header[i].first + band->origin - band->scroll);
            double finish = fmin(band->origin + band->clip, ct->header[i].end + band->origin - band->scroll);
            if (start < finish) {
                first = fmin(first, start);
                end = fmax(end, finish);
            }
        }
        if (first < end) {
            bounds.x = first;
            bounds.width = end - first;
        } else {
            visible = false;
        }
    }
    if (visible && re != NULL) {
        const table_band *band = &rows->bands[rt->band];
        visible = bounds.y < band->origin + band->clip && bounds.y + bounds.height > band->origin;
    }
    if (visible && row != 0U && ce != NULL) {
        const table_band *band = &columns->bands[ct->band];
        visible = bounds.x < band->origin + band->clip && bounds.x + bounds.width > band->origin;
    }
    *info = (sulfur_ui_accessibility){
        .role = row == 0U ? SULFUR_UI_ROLE_COLUMN_HEADER : column == 0U ? SULFUR_UI_ROLE_ROW : SULFUR_UI_ROLE_CELL,
        .name = row == 0U ? ct->track.definition.header.text : column == 0U ? rt->track.definition.header.text :
            cell != NULL ? cell->cell.content.text : model != NULL ? model->content.text : NULL,
        .description = entry == NULL || !expandable(entry) ? NULL : entry->expanded ? "Expanded" : "Collapsed",
        .bounds = bounds, .enabled = (re == NULL || eligible(re)) && (ce == NULL || eligible(ce)),
        .visible = visible && sulfur_ui_control_visible(&table->binary.control),
        .focused = table->binary.control.focused && same_position(table->focused, (table_position){row, column}),
        .selected = sulfur_ui_table_is_selected(table, row, column), .can_activate = true,
        .group_id = entry == NULL ? 0U : entry->item.parent_id,
        .position_in_group = entry == NULL || entry->visible == NO_ITEM ? 0U : entry->visible + 1U,
        .group_size = index == NO_ITEM || entry == NULL ? 0U : axis->model.visible_count,
    };
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status measure_table(const sulfur_ui_control *control, double *width, double *height)
{
    const sulfur_ui_table *table = (const sulfur_ui_table *)control->binary;
    *width = table->config.column_extent * 3.0 + table->config.row_header_width;
    *height = table->config.row_extent * 6.0 + table->config.column_header_height;
    return SULFUR_STATUS_SUCCESS;
}

static void destroy_table(sulfur_ui_control *control)
{
    sulfur_ui_table *table = (sulfur_ui_table *)control->binary;
    table->busy = true;
    evict_model_cells(table, true);
    while (table->mounts != NULL) {
        detach_table_mount(table, &table->mounts->content);
    }
    for (size_t i = 0U; i < table->count; ++i) free_cell(table->cells[i]);
    for (size_t i = 0U; i < 2U; ++i) {
        table_axis *axis = &table->axes[i];
        free_storage(&axis->model.store);
        free(axis->model.visible);
        free(axis->model.selection.ids);
        free(axis->ordered);
        free(axis->keys);
    }
    free(table->cells);
    free(table->spans);
    free(table->materialized);
    free(table->selection);
    free(table->cell_ids.ids);
    free(table->rows.ids);
    free(table->columns.ids);
    free(table->deselected.ids);
    sulfur_pane_destroy(table->viewport);
    sulfur_ui_binary_destroy(control);
}

static const sulfur_ui_control_ops table_ops = {
    .destroy = destroy_table, .release_graphics = sulfur_ui_binary_release_graphics,
    .measure = measure_table, .prepare_layout = prepare_table, .render = render_table,
    .interact = table_interact, .input = table_input, .pointer_moved = table_pointer_moved, .pointer_left = table_pointer_left,
};

sulfur_status sulfur_ui_table_create(sulfur_ui_context *context, const sulfur_ui_table_configuration *config,
    sulfur_ui_table **table)
{
    if (context == NULL || table == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *table = NULL;
    sulfur_ui_table_configuration values = config == NULL ? (sulfur_ui_table_configuration){0} : *config;
    if (values.selection < SULFUR_UI_TABLE_SELECT_CELL || values.selection > SULFUR_UI_TABLE_SELECT_COLUMN ||
        !valid_table_number(values.row_extent) || !valid_table_number(values.column_extent) ||
        !valid_table_number(values.row_header_width) || !valid_table_number(values.column_header_height) ||
        !valid_table_number(values.row_footer_width) || !valid_table_number(values.column_footer_height) ||
        !valid_table_number(values.indentation) || !valid_table_number(values.separator_width)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_table *created = calloc(1U, sizeof(*created));
    if (created == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (values.row_extent == 0.0) values.row_extent = 30.0;
    if (values.column_extent == 0.0) values.column_extent = 112.0;
    if (values.indentation == 0.0) values.indentation = 16.0;
    created->config = values;
    created->dirty = true;
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_binary_init(context, &created->binary, &table_ops, SULFUR_UI_ROLE_TABLE,
        (sulfur_ui_indicator){0}, 0U);
    if (status != SULFUR_STATUS_SUCCESS) {
        --context->operation_depth;
        free(created);
        return status;
    }
    sulfur_ui_control *control = &created->binary.control;
    control->touch_scrolls_on_drag = true;
    for (size_t i = 0U; i < 2U; ++i) {
        table_axis *axis = &created->axes[i];
        axis->table = created;
        axis->axis = (sulfur_ui_table_axis)i;
        axis->model.binary.control.context = context;
        axis->model.model_owner = control;
        axis->model.model_event = forward_table_axis;
        axis->model.model_user = axis;
        axis->model.store.release_data = release_table_track;
        axis->model.config = (sulfur_ui_collection_configuration){.tree = true, .allow_empty = true,
            .multiple = values.multiple, .item_extent = i == 0U ? values.row_extent : values.column_extent};
        axis->model.filter = filter_tracks;
        axis->model.view_user = axis;
        axis->model.dirty = true;
    }
    status = sulfur_pane_create_detached(&created->viewport);
    for (size_t i = 0U; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_scrollbar *bar = NULL;
        status = sulfur_ui_scrollbar_create(context, created->viewport, i == 0U, NULL, &bar);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_ui_control *scrollbar = sulfur_ui_scrollbar_control(bar);
            scrollbar->viewport_owner = control;
            scrollbar->focusable = false;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *table = created;
        sulfur_ui_resort(context);
    } else {
        sulfur_ui_control_destroy(control);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

void sulfur_ui_table_destroy(sulfur_ui_table *table)
{
    if (table != NULL && !table->busy) sulfur_ui_control_destroy(&table->binary.control);
}

sulfur_ui_control *sulfur_ui_table_control(sulfur_ui_table *table)
{
    return table == NULL ? NULL : &table->binary.control;
}

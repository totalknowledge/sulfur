#define _POSIX_C_SOURCE 200809L

#include "ui/ui_internal.h"

#include <limits.h>
#include <linux/input-event-codes.h>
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
} collection_storage;

struct sulfur_ui_collection {
    sulfur_ui_binary binary;
    sulfur_ui_collection_config config;
    collection_storage store;
    sulfur_ui_selected_ids selection;
    sulfur_pane *viewport;
    sulfur_ui_collection_filter_fn filter;
    sulfur_ui_collection_compare_fn compare;
    void *view_user;
    char *empty_text;
    visible_item *visible;
    size_t visible_count, visible_capacity;
    double extent;
    uint64_t focused, highlighted, anchor, captured, last_click, last_click_time;
    double press_x, press_y;
    sulfur_ui_content labels[32];
    struct collection_content *custom;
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
    *store = (collection_storage){entries, order, buckets, count, count, capacity, capacity * 2U};
    for (size_t i = 0; i < count; ++i) {
        index_item(store, i);
    }
    return SULFUR_STATUS_SUCCESS;
}

static void free_storage(collection_storage *store)
{
    for (size_t i = 0; i < store->length; ++i) {
        free((void *)store->entries[i].item.text);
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
    sulfur_ui_control *control = &collection->binary.control;
    sulfur_ui_collection_event event = {.context_id = control->context->config.context_id, .control_id = control->id,
        .item_id = entry == NULL ? 0 : entry->item.id, .parent_id = entry == NULL ? 0 : entry->item.parent_id,
        .value = entry == NULL ? 0 : entry->item.value, .kind = kind, .source = source,
        .checked = entry != NULL && (entry->item.flags & SULFUR_UI_ITEM_CHECKED) != 0,
        .selected = entry != NULL && sulfur_ui_selection_ids_contains(&collection->selection, entry->item.id)};
    return sulfur_event_enqueue(control->context->config.events, &sulfur_ui_collection_event_type, &event);
}

static void mark_collection(sulfur_ui_collection *collection, bool reshape)
{
    collection->dirty |= reshape;
    sulfur_ui_control_redraw(&collection->binary.control);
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

static size_t find_visible(const sulfur_ui_collection *collection, double offset)
{
    size_t first = 0, end = collection->visible_count;
    while (first < end) {
        size_t middle = first + (end - first) / 2U;
        visible_item item = collection->visible[middle];
        if (item.offset + item.extent <= offset) {
            first = middle + 1U;
        } else {
            end = middle;
        }
    }
    return first;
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
        .watch = {item->content->lifetime, content_destroyed, created}};
    item->content->lifetime = &created->watch;
    scope_content(created->pane, &collection->binary.control);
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
    if (entry->expanded != expanded) {
        entry->expanded = expanded;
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
        if (code == keys->home || position == NO_ITEM) {
            position = 0;
            prev = false;
        } else if (code == keys->end) {
            position = count - 1U;
            prev = true;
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
                float x = (float)start + 3;
                float points[] = {x, center - 4, x + 7, center, x, center + 4};
                if (entry->expanded) {
                    points[1] = center - 3;
                    points[2] = x + 8;
                    points[3] = center - 3;
                    points[4] = x + 4;
                }
                sulfur_graphics_path_contour contour = {points, 3};
                status = sulfur_graphics_fill_path(target, &contour, 1, SULFUR_GRAPHICS_FILL_NONZERO, color);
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
        status = sulfur_graphics_get_clip(target, previous, previous + 1, previous + 2, previous + 3);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        double x = fmax(rect.x, previous[0]), y = fmax(rect.y, previous[1]);
        status = sulfur_graphics_set_clip(target, (float)x, (float)y,
            (float)fmax(0, fmin(rect.x + rect.width, previous[0] + previous[2]) - x),
            (float)fmax(0, fmin(rect.y + rect.height, previous[1] + previous[3]) - y));
        if (status == SULFUR_STATUS_SUCCESS) {
            status = collection->config.render_item(item, target, rect, scale, collection->config.render_user);
        }
        sulfur_status restored = sulfur_graphics_set_clip(target, previous[0], previous[1], previous[2], previous[3]);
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
        status = sulfur_graphics_get_clip(target, old, old + 1, old + 2, old + 3);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_rect bounds = viewport_bounds(collection);
    double x = fmax(bounds.x, old[0]), y = fmax(bounds.y, old[1]);
    status = sulfur_graphics_set_clip(target, (float)x, (float)y,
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
    sulfur_status restored = sulfur_graphics_set_clip(target, old[0], old[1], old[2], old[3]);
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
    const sulfur_ui_collection_config *config, sulfur_ui_collection **collection)
{
    if (context == NULL || collection == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *collection = NULL;
    sulfur_ui_collection_config values = config == NULL ? (sulfur_ui_collection_config){0} : *config;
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
    sulfur_ui_collection_model_fn model, void *user)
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

sulfur_status sulfur_ui_collection_set_view(sulfur_ui_collection *collection, sulfur_ui_collection_filter_fn filter,
    sulfur_ui_collection_compare_fn compare, void *user)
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

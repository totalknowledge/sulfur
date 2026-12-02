#define _GNU_SOURCE
#include "fields_internal.h"
#include "../asset_io_internal.h"

#include <expat.h>
#include <limits.h>
#include <stdio.h>

typedef union allocation allocation;
union allocation {
    max_align_t alignment;
    allocation *next;
    size_t bytes;
};

typedef struct parser_memory {
    size_t bytes, allocations, max_bytes, max_allocations;
    bool limited;
} parser_memory;

static thread_local parser_memory *active_memory;

static void *xml_resize(void *data, size_t size)
{
    parser_memory *memory = active_memory;
    allocation *block = data == NULL ? NULL : (allocation *)data - 1;
    size_t previous = block == NULL ? 0 : block->bytes;
    if (size > SIZE_MAX - sizeof(*block)) {
        memory->limited = true;
        return NULL;
    }
    size_t bytes = size + sizeof(*block);
    if (bytes > memory->max_bytes - (memory->bytes - previous) ||
        memory->allocations == memory->max_allocations) {
        memory->limited = true;
        return NULL;
    }
    ++memory->allocations;
    block = realloc(block, bytes);
    if (block == NULL) {
        return NULL;
    }
    memory->bytes = memory->bytes - previous + bytes;
    block->bytes = bytes;
    return block + 1;
}

static void *xml_allocate(size_t size)
{
    return xml_resize(NULL, size);
}

static void xml_release(void *data)
{
    if (data != NULL) {
        allocation *block = (allocation *)data - 1;
        active_memory->bytes -= block->bytes;
        free(block);
    }
}

typedef struct node_record {
    sulfur_x3d_node node;
    uint32_t last_child;
    size_t text_length, text_capacity;
} node_record;

typedef struct def_entry {
    uint64_t hash;
    uint32_t node;
} def_entry;

struct sulfur_x3d_document {
    sulfur_x3d_config config;
    sulfur_x3d_info info;
    node_record *nodes;
    sulfur_x3d_field *fields;
    sulfur_x3d_metadata *metadata;
    def_entry *defs;
    allocation *owned;
    size_t node_capacity, field_capacity, field_count, metadata_capacity;
    size_t def_capacity, def_count, retained;
};

typedef struct parse_state {
    XML_Parser parser;
    sulfur_x3d_document *document;
    sulfur_x3d_document_diagnostic *diagnostic;
    sulfur_status status;
    locale_t locale;
    uint32_t depth, current, last_root;
    bool head, scene;
    const char *node, *field;
} parse_state;

void sulfur_x3d_config_default(sulfur_x3d_config *config)
{
    if (config != NULL) {
        *config = (sulfur_x3d_config){.limits = {
            .max_bytes = 16U << 20, .max_parser_bytes = 32U << 20, .max_parser_allocations = 2000000,
            .max_retained_bytes = 128U << 20, .max_depth = 256, .max_nodes = 100000,
            .max_attributes = 128, .max_attribute_bytes = 8U << 20, .max_field_values = 2000000,
        }, .composition = {
            .max_inline_depth = 16, .max_documents = 64, .max_requests = 256,
            .max_nodes = 100000, .max_definitions = 100000, .max_occurrences = 1048576,
            .max_transfer_bytes = 64U << 20, .max_image_bytes = 128U << 20,
            .max_geometry_bytes = 128U << 20, .max_duration_ms = 30000,
        }};
    }
}

static sulfur_x3d_config effective_config(const sulfur_x3d_config *requested)
{
    sulfur_x3d_config config;
    sulfur_x3d_config_default(&config);
    if (requested != NULL) {
#define APPLY(member) if (requested->limits.member != 0) config.limits.member = requested->limits.member
        APPLY(max_bytes);
        APPLY(max_parser_bytes);
        APPLY(max_parser_allocations);
        APPLY(max_retained_bytes);
        APPLY(max_depth);
        APPLY(max_nodes);
        APPLY(max_attributes);
        APPLY(max_attribute_bytes);
        APPLY(max_field_values);
#undef APPLY
        config.resolve = requested->resolve;
        config.resolve_user = requested->resolve_user;
        config.resolve_relative = requested->resolve_relative;
        config.cancelled = requested->cancelled;
        config.cancel_user = requested->cancel_user;
        config.skip_invalid_polygon_faces = requested->skip_invalid_polygon_faces;
#define APPLY(member) if (requested->composition.member != 0) config.composition.member = requested->composition.member
        APPLY(max_inline_depth);
        APPLY(max_documents);
        APPLY(max_requests);
        APPLY(max_nodes);
        APPLY(max_definitions);
        APPLY(max_occurrences);
        APPLY(max_transfer_bytes);
        APPLY(max_image_bytes);
        APPLY(max_geometry_bytes);
        APPLY(max_duration_ms);
#undef APPLY
        if (config.composition.max_inline_depth > config.limits.max_depth) {
            config.composition.max_inline_depth = config.limits.max_depth;
        }
    }
    return config;
}

static void diagnostic(sulfur_x3d_document_diagnostic *out, sulfur_x3d_diagnostic_kind kind,
    size_t line, size_t column, const char *node, const char *field, const char *reason)
{
    if (out == NULL) {
        return;
    }
    *out = (sulfur_x3d_document_diagnostic){.kind = kind, .line = line, .column = column};
    if (node != NULL) {
        snprintf(out->node, sizeof(out->node), "%s", node);
    }
    if (field != NULL) {
        snprintf(out->field, sizeof(out->field), "%s", field);
    }
    snprintf(out->reason, sizeof(out->reason), "%s", reason);
}

static void fail(parse_state *state, sulfur_status status, sulfur_x3d_diagnostic_kind kind,
    const char *field, const char *reason)
{
    if (state->status != SULFUR_STATUS_SUCCESS) {
        return;
    }
    state->status = status;
    diagnostic(state->diagnostic, kind, XML_GetCurrentLineNumber64(state->parser),
        XML_GetCurrentColumnNumber64(state->parser) + 1, state->node, field == NULL ? state->field : field, reason);
    XML_StopParser(state->parser, XML_FALSE);
}

static void limit(parse_state *state, const char *field, const char *reason)
{
    fail(state, SULFUR_STATUS_INVALID_RANGE, SULFUR_X3D_DIAGNOSTIC_LIMIT, field, reason);
}

static void invalid(parse_state *state, sulfur_x3d_diagnostic_kind kind, const char *field, const char *reason)
{
    fail(state, SULFUR_STATUS_INVALID_ARGUMENT, kind, field, reason);
}

static bool can_retain(parse_state *state, size_t bytes)
{
    sulfur_x3d_document *document = state->document;
    if (bytes <= document->config.limits.max_retained_bytes - document->retained) {
        return true;
    }
    limit(state, NULL, "Retained document memory limit exceeded");
    return false;
}

static void *retain(void *user, size_t bytes)
{
    parse_state *state = user;
    if (bytes > SIZE_MAX - sizeof(allocation)) {
        limit(state, NULL, "Retained document size overflow");
        return NULL;
    }
    bytes += sizeof(allocation);
    if (!can_retain(state, bytes)) {
        return NULL;
    }
    allocation *block = malloc(bytes);
    if (block == NULL) {
        fail(state, SULFUR_STATUS_ALLOCATION_FAILED, SULFUR_X3D_DIAGNOSTIC_LIMIT, NULL,
            "Could not allocate document storage");
        return NULL;
    }
    block->next = state->document->owned;
    state->document->owned = block;
    state->document->retained += bytes;
    return block + 1;
}

static const char *copy_string(parse_state *state, const char *text)
{
    if (text == NULL) {
        return NULL;
    }
    const size_t bytes = strlen(text) + 1;
    char *copy = retain(state, bytes);
    if (copy != NULL) {
        memcpy(copy, text, bytes);
    }
    return copy;
}

static void *grow(parse_state *state, void *data, size_t *capacity, size_t needed, size_t stride)
{
    if (needed <= *capacity) {
        return data;
    }
    if (needed > SIZE_MAX / stride) {
        limit(state, NULL, "Document array size overflow");
        return NULL;
    }
    sulfur_x3d_document *document = state->document;
    size_t available = (document->config.limits.max_retained_bytes - document->retained) / stride;
    if (needed - *capacity > available) {
        limit(state, NULL, "Retained document memory limit exceeded");
        return NULL;
    }
    size_t extra = *capacity < 8 ? 8 : *capacity / 2;
    if (extra > available) {
        extra = available;
    }
    size_t next = *capacity + extra;
    if (next < needed || next > SIZE_MAX / stride) {
        next = needed;
    }
    void *resized = realloc(data, next * stride);
    if (resized == NULL) {
        fail(state, SULFUR_STATUS_ALLOCATION_FAILED, SULFUR_X3D_DIAGNOSTIC_LIMIT, NULL,
            "Could not grow document storage");
        return NULL;
    }
    document->retained += (next - *capacity) * stride;
    *capacity = next;
    return resized;
}

static uint64_t def_hash(const char *name)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (const unsigned char *p = (const unsigned char *)name; *p != 0; ++p) {
        hash = (hash ^ *p) * UINT64_C(1099511628211);
    }
    return hash;
}

static def_entry *def_slot(const sulfur_x3d_document *document, const char *name, uint64_t hash)
{
    size_t index = (size_t)hash & (document->def_capacity - 1);
    while (document->defs[index].node != 0) {
        const def_entry entry = document->defs[index];
        if (entry.hash == hash && strcmp(document->nodes[entry.node - 1].node.def, name) == 0) {
            break;
        }
        index = (index + 1) & (document->def_capacity - 1);
    }
    return &document->defs[index];
}

static bool reserve_def(parse_state *state)
{
    sulfur_x3d_document *document = state->document;
    const size_t previous = document->def_capacity;
    if (previous != 0 && document->def_count < previous / 2) {
        return true;
    }
    if (previous > SIZE_MAX / (2 * sizeof(def_entry))) {
        limit(state, "DEF", "DEF table size overflow");
        return false;
    }
    const size_t next = previous == 0 ? 16 : previous * 2;
    if (!can_retain(state, next * sizeof(def_entry))) {
        return false;
    }
    def_entry *defs = calloc(next, sizeof(*defs));
    if (defs == NULL) {
        fail(state, SULFUR_STATUS_ALLOCATION_FAILED, SULFUR_X3D_DIAGNOSTIC_LIMIT, "DEF",
            "Could not allocate DEF table");
        return false;
    }
    def_entry *old = document->defs;
    document->defs = defs;
    document->def_capacity = next;
    for (size_t i = 0; i < previous; ++i) {
        if (old[i].node != 0) {
            const sulfur_x3d_node *node = &document->nodes[old[i].node - 1].node;
            *def_slot(document, node->def, old[i].hash) = old[i];
        }
    }
    free(old);
    document->retained += (next - previous) * sizeof(*defs);
    return true;
}

const sulfur_x3d_node *sulfur_x3d_find_def(const sulfur_x3d_document *document, const char *name)
{
    if (document == NULL || name == NULL || document->def_capacity == 0) {
        return NULL;
    }
    const uint32_t index = def_slot(document, name, def_hash(name))->node;
    return index == 0 ? NULL : &document->nodes[index - 1].node;
}

static bool is_url_field(const char *name)
{
    const size_t length = strlen(name);
    return strcmp(name, "url") == 0 || (length > 3 && strcmp(name + length - 3, "Url") == 0);
}

static bool append_fields(parse_state *state, const char **attributes, size_t count, bool node)
{
    sulfur_x3d_document *document = state->document;
    if (count > SIZE_MAX - document->field_count) {
        limit(state, NULL, "Field array size overflow");
        return false;
    }
    if (count == 0) {
        return true;
    }
    sulfur_x3d_field *fields = grow(state, document->fields, &document->field_capacity,
        document->field_count + count, sizeof(*fields));
    if (fields == NULL) {
        return false;
    }
    document->fields = fields;
    for (size_t i = 0; i < count && state->status == SULFUR_STATUS_SUCCESS; ++i) {
        const char *name = attributes[2 * i], *raw = attributes[2 * i + 1];
        state->field = name;
        sulfur_x3d_field *field = &fields[document->field_count++];
        sulfur_x3d_field_type type = node ? x3d_attribute_type(state->node, name) : SULFUR_X3D_RAW;
        if (node && type == SULFUR_X3D_RAW && is_url_field(name)) {
            type = SULFUR_X3D_MFSTRING;
        }
        const sulfur_x3d_field_definition *definition = node ?
            sulfur_x3d_find_field_definition(state->node, name, 0) : NULL;
        if (definition != NULL && (definition->access == SULFUR_X3D_INPUT_ONLY || definition->access == SULFUR_X3D_OUTPUT_ONLY)) {
            invalid(state,SULFUR_X3D_DIAGNOSTIC_FIELD,name,"An event-only field cannot be initialized by an XML attribute");
            break;
        }
        *field = (sulfur_x3d_field){.type = type, .access = definition != NULL ? definition->access : SULFUR_X3D_INITIALIZE_ONLY,
            .name = copy_string(state, name), .raw = copy_string(state, raw)};
        if (state->status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        sulfur_status status = x3d_field_decode(field, document->config.limits.max_field_values,
            state->locale, retain, state);
        if (status == SULFUR_STATUS_INVALID_RANGE) {
            limit(state, name, "Typed field value limit exceeded");
        } else if (status != SULFUR_STATUS_SUCCESS && state->status == SULFUR_STATUS_SUCCESS) {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_FIELD, name, "Invalid typed field value");
        } else if (type == SULFUR_X3D_MFSTRING && is_url_field(name)) {
            if (field->count > SIZE_MAX - document->info.resource_count) {
                limit(state, name, "Resource count overflow");
            } else {
                document->info.resource_count += field->count;
            }
        } else if (node && type == SULFUR_X3D_RAW && strchr(name, ':') == NULL) {
            ++document->info.unsupported_fields;
        }
    }
    state->field = NULL;
    return state->status == SULFUR_STATUS_SUCCESS;
}

static bool valid_name(const char *name)
{
    if (name == NULL || *name == '\0' || strspn(name, "0123456789+-") != 0) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)name; *p != 0; ++p) {
        if (*p <= 32 || *p == 127 || strchr("\"#',.[]\\{}", *p) != NULL) {
            return false;
        }
    }
    return true;
}

static void append_node(parse_state *state, const char *name, const char **attributes, size_t count)
{
    sulfur_x3d_document *document = state->document;
    const uint32_t id = document->info.node_count;
    if (id >= document->config.limits.max_nodes || id == SULFUR_X3D_NO_NODE) {
        limit(state, NULL, "Node count limit exceeded");
        return;
    }
    const uint32_t parent = state->current;
    if (parent != SULFUR_X3D_NO_NODE && document->nodes[parent].node.use != NULL) {
        invalid(state, SULFUR_X3D_DIAGNOSTIC_REFERENCE, "USE", "A USE node cannot have children");
        return;
    }
    node_record *nodes = grow(state, document->nodes, &document->node_capacity, (size_t)id + 1, sizeof(*nodes));
    if (nodes == NULL) {
        return;
    }
    document->nodes = nodes;
    const size_t first_field = document->field_count;
    if (!append_fields(state, attributes, count, true)) {
        return;
    }
    const char *container = NULL;
    const bool recognized = x3d_node_types(name, &container);
    nodes[id] = (node_record){.node = {
        .type = copy_string(state, name), .container_field = container, .id = id, .parent = parent,
        .first_child = SULFUR_X3D_NO_NODE, .next_sibling = SULFUR_X3D_NO_NODE, .use_target = SULFUR_X3D_NO_NODE,
        .depth = state->depth - 3, .line = XML_GetCurrentLineNumber64(state->parser),
        .column = XML_GetCurrentColumnNumber64(state->parser) + 1, .first_field = first_field,
        .field_count = count, .recognized = recognized,
    }, .last_child = SULFUR_X3D_NO_NODE};
    if (state->status != SULFUR_STATUS_SUCCESS) {
        return;
    }
    sulfur_x3d_node *node = &nodes[id].node;
    const char *additional = NULL;
    for (size_t i = first_field; i < first_field + count; ++i) {
        sulfur_x3d_field *field = &document->fields[i];
        if (strcmp(field->name, "DEF") == 0) {
            node->def = field->raw;
        } else if (strcmp(field->name, "USE") == 0) {
            node->use = field->raw;
        } else if (strcmp(field->name, "containerField") == 0) {
            if (!valid_name(field->raw)) {
                invalid(state, SULFUR_X3D_DIAGNOSTIC_FIELD, field->name, "Invalid containerField name");
                return;
            }
            node->container_field = field->raw;
        } else if (strcmp(field->name, "class") != 0 && strcmp(field->name, "id") != 0 &&
            strcmp(field->name, "style") != 0 && strncmp(field->name, "xmlns", 5) != 0) {
            additional = field->name;
        }
    }
    if (node->use != NULL) {
        if (!valid_name(node->use) || node->def != NULL || additional != NULL) {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_REFERENCE, additional != NULL ? additional : "USE",
                "A USE node requires a valid USE name and may only override XML attributes");
            return;
        }
        const sulfur_x3d_node *target = sulfur_x3d_find_def(document, node->use);
        if (target == NULL || strcmp(name, target->type) != 0) {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_REFERENCE, "USE", target == NULL ?
                "USE refers to an undefined DEF" : "USE node type differs from its DEF");
            return;
        }
        for (uint32_t ancestor = parent; ancestor != SULFUR_X3D_NO_NODE; ancestor = nodes[ancestor].node.parent) {
            if (ancestor == target->id) {
                invalid(state, SULFUR_X3D_DIAGNOSTIC_REFERENCE, "USE", "USE creates a circular reference");
                return;
            }
        }
        node->use_target = target->id;
    } else if (node->def != NULL) {
        if (!valid_name(node->def) || sulfur_x3d_find_def(document, node->def) != NULL) {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_REFERENCE, "DEF", "Invalid or duplicate DEF name");
            return;
        }
        if (!reserve_def(state)) {
            return;
        }
        const uint64_t hash = def_hash(node->def);
        *def_slot(document, node->def, hash) = (def_entry){hash, id + 1};
    }
    if (node->def != NULL) {
        ++document->def_count;
    }
    uint32_t *first = parent == SULFUR_X3D_NO_NODE ? &document->info.first_node : &nodes[parent].node.first_child;
    uint32_t *last = parent == SULFUR_X3D_NO_NODE ? &state->last_root : &nodes[parent].last_child;
    if (*last == SULFUR_X3D_NO_NODE) {
        *first = id;
    } else {
        nodes[*last].node.next_sibling = id;
    }
    *last = id;
    state->current = id;
    ++document->info.node_count;
    if (!recognized) {
        ++document->info.unsupported_nodes;
    }
    if (document->info.title == NULL && strcmp(name, "WorldInfo") == 0) {
        const sulfur_x3d_field *title = sulfur_x3d_find_field(document, id, "title");
        if (title != NULL) {
            document->info.title = title->value.strings[0];
        }
    }
}

static const char *field_value(const sulfur_x3d_document *document, size_t first, size_t count, const char *name)
{
    for (size_t i = first; i < first + count; ++i) {
        if (strcmp(document->fields[i].name, name) == 0) {
            return document->fields[i].raw;
        }
    }
    return NULL;
}

static void append_metadata(parse_state *state, const char *name, const char **attributes, size_t count)
{
    sulfur_x3d_document *document = state->document;
    sulfur_x3d_metadata_kind kind;
    if (strcmp(name, "meta") == 0) {
        kind = SULFUR_X3D_META;
    } else if (strcmp(name, "component") == 0) {
        kind = SULFUR_X3D_COMPONENT;
    } else if (strcmp(name, "unit") == 0) {
        kind = SULFUR_X3D_UNIT;
    } else {
        invalid(state, SULFUR_X3D_DIAGNOSTIC_STRUCTURE, NULL, "Expected component, unit or meta inside head");
        return;
    }
    const size_t first = document->field_count;
    if (!append_fields(state, attributes, count, false)) {
        return;
    }
    sulfur_x3d_metadata entry = {.kind = kind, .line = XML_GetCurrentLineNumber64(state->parser),
        .column = XML_GetCurrentColumnNumber64(state->parser) + 1, .first_field = first, .field_count = count,
        .name = field_value(document, first, count, "name")};
    if (entry.name == NULL || *entry.name == '\0') {
        invalid(state, SULFUR_X3D_DIAGNOSTIC_FIELD, "name", "A head entry requires a name");
        return;
    }
    if (kind == SULFUR_X3D_META) {
        entry.content = field_value(document, first, count, "content");
        if (entry.content == NULL) {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_FIELD, "content", "meta requires content");
            return;
        }
        if (document->info.title == NULL && strcmp(entry.name, "title") == 0) {
            document->info.title = entry.content;
        }
    } else if (kind == SULFUR_X3D_COMPONENT) {
        const char *level = field_value(document, first, count, "level");
        char *end = NULL;
        errno = 0;
        const long parsed = level == NULL ? 0 : strtol(level, &end, 10);
        if (parsed <= 0 || parsed > INT32_MAX || errno == ERANGE || *end != '\0') {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_FIELD, "level", "component requires a positive integer level");
            return;
        }
        entry.level = (int32_t)parsed;
    } else {
        entry.category = field_value(document, first, count, "category");
        const char *factor = field_value(document, first, count, "conversionFactor"), *end;
        if (entry.category == NULL || *entry.category == '\0') {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_FIELD, "category", "unit requires a category");
            return;
        }
        if (factor == NULL || !x3d_number(factor, &end, state->locale, &entry.conversion_factor) ||
            *end != '\0' || entry.conversion_factor <= 0) {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_FIELD, "conversionFactor", "unit requires a positive conversion factor");
            return;
        }
    }
    sulfur_x3d_metadata *entries = grow(state, document->metadata, &document->metadata_capacity,
        document->info.metadata_count + 1, sizeof(*entries));
    if (entries != NULL) {
        document->metadata = entries;
        entries[document->info.metadata_count++] = entry;
    }
}

static bool known_version(const char *version)
{
    return strlen(version) == 3 && version[1] == '.' &&
        ((version[0] == '3' && version[2] >= '0' && version[2] <= '3') ||
        (version[0] == '4' && version[2] == '0'));
}

static void start_element(void *user, const char *name, const char **attributes)
{
    parse_state *state = user;
    state->node = name;
    sulfur_x3d_document *document = state->document;
    if (state->depth == document->config.limits.max_depth) {
        limit(state, NULL, "XML nesting depth limit exceeded");
        return;
    }
    ++state->depth;
    size_t count = 0;
    for (; attributes[2 * count] != NULL; ++count) {
        if (count == document->config.limits.max_attributes) {
            limit(state, NULL, "Attribute count limit exceeded");
            return;
        }
        if (strlen(attributes[2 * count]) > document->config.limits.max_attribute_bytes ||
            strlen(attributes[2 * count + 1]) > document->config.limits.max_attribute_bytes) {
            limit(state, attributes[2 * count], "Attribute length limit exceeded");
            return;
        }
    }
    if (state->depth == 1) {
        if (strcmp(name, "X3D") != 0) {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_STRUCTURE, NULL, "Expected an X3D root element");
            return;
        }
        if (!append_fields(state, attributes, count, false)) {
            return;
        }
        document->info.root_field_count = count;
        document->info.profile = field_value(document, 0, count, "profile");
        document->info.version = field_value(document, 0, count, "version");
        if (document->info.profile == NULL || *document->info.profile == '\0' ||
            document->info.version == NULL || *document->info.version == '\0') {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_STRUCTURE, NULL, "X3D requires profile and version attributes");
        } else if (!known_version(document->info.version)) {
            fail(state, SULFUR_STATUS_UNSUPPORTED, SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED, "version",
                "Expected X3D version 3.0 through 3.3 or 4.0");
        }
    } else if (state->depth == 2) {
        if (strcmp(name, "head") == 0 && !state->head && !state->scene) {
            state->head = true;
            document->info.head_first_field = document->field_count;
            document->info.head_field_count = count;
            append_fields(state, attributes, count, false);
        } else if (strcmp(name, "Scene") == 0 && !state->scene) {
            state->scene = true;
            document->info.scene_first_field = document->field_count;
            document->info.scene_field_count = count;
            append_fields(state, attributes, count, false);
        } else {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_STRUCTURE, NULL, "Expected one Scene following an optional head");
        }
    } else if (!state->scene) {
        if (state->depth == 3) {
            append_metadata(state, name, attributes, count);
        } else {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_STRUCTURE, NULL, "Head entries cannot have children");
        }
    } else if (strcmp(name, "head") == 0 || strcmp(name, "Scene") == 0 || strcmp(name, "X3D") == 0 ||
        strcmp(name, "meta") == 0 || strcmp(name, "unit") == 0 || strcmp(name, "component") == 0) {
        invalid(state, SULFUR_X3D_DIAGNOSTIC_STRUCTURE, NULL, "Document element is misplaced inside Scene");
    } else {
        append_node(state, name, attributes, count);
    }
    state->node = state->current == SULFUR_X3D_NO_NODE ? NULL : document->nodes[state->current].node.type;
}

static void end_element(void *user, const char *name)
{
    parse_state *state = user;
    sulfur_x3d_document *document = state->document;
    if (state->depth == 1 && !state->scene) {
        state->node = name;
        invalid(state, SULFUR_X3D_DIAGNOSTIC_STRUCTURE, NULL, "X3D is missing its Scene");
    } else if (state->depth >= 3 && state->scene && state->current != SULFUR_X3D_NO_NODE) {
        state->current = document->nodes[state->current].node.parent;
    }
    --state->depth;
    state->node = state->current == SULFUR_X3D_NO_NODE ? NULL : document->nodes[state->current].node.type;
}

static void characters(void *user, const char *text, int length)
{
    parse_state *state = user;
    if (length <= 0 || state->status != SULFUR_STATUS_SUCCESS) {
        return;
    }
    const size_t bytes = (size_t)length;
    bool content = false;
    for (int i = 0; i < length; ++i) {
        if (strchr(" \r\n\t", text[i]) == NULL) {
            content = true;
            break;
        }
    }
    node_record *record = state->current == SULFUR_X3D_NO_NODE ? NULL : &state->document->nodes[state->current];
    if (record == NULL || record->node.recognized || record->node.use != NULL) {
        if (content) {
            invalid(state, record != NULL && record->node.use != NULL ? SULFUR_X3D_DIAGNOSTIC_REFERENCE :
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE, NULL, "Unexpected character data");
        }
        return;
    }
    if (bytes >= SIZE_MAX - record->text_length) {
        limit(state, NULL, "Node text size overflow");
        return;
    }
    char *output = grow(state, (void *)record->node.text, &record->text_capacity,
        record->text_length + bytes + 1, 1);
    if (output == NULL) {
        return;
    }
    memcpy(output + record->text_length, text, bytes);
    record->text_length += bytes;
    output[record->text_length] = '\0';
    record->node.text = output;
}

static void xml_declaration(void *user, const char *version, const char *encoding, int standalone)
{
    parse_state *state = user;
    state->document->info.xml_version = copy_string(state, version);
    state->document->info.xml_encoding = copy_string(state, encoding);
    state->document->info.xml_standalone = standalone;
}

static void doctype(void *user, const char *name, const char *system_id, const char *public_id, int internal)
{
    (void)system_id;
    (void)public_id;
    parse_state *state = user;
    if (internal || strcmp(name, "X3D") != 0) {
        invalid(state, SULFUR_X3D_DIAGNOSTIC_XML, NULL, "Only an X3D DOCTYPE without an internal subset is allowed");
    }
}

static int external_entity(XML_Parser parser, const char *context, const char *base, const char *system_id,
    const char *public_id)
{
    (void)context;
    (void)base;
    (void)system_id;
    (void)public_id;
    parse_state *state = XML_GetUserData(parser);
    invalid(state, SULFUR_X3D_DIAGNOSTIC_XML, NULL, "External entities are disabled");
    return XML_STATUS_ERROR;
}

static void skipped_entity(void *user, const char *name, int parameter_entity)
{
    (void)name;
    (void)parameter_entity;
    invalid(user, SULFUR_X3D_DIAGNOSTIC_XML, NULL, "Undeclared XML entities are disabled");
}

void sulfur_x3d_document_destroy(sulfur_x3d_document *document)
{
    if (document == NULL) {
        return;
    }
    for (uint32_t i = 0; i < document->info.node_count; ++i) {
        free((void *)document->nodes[i].node.text);
    }
    while (document->owned != NULL) {
        allocation *block = document->owned;
        document->owned = block->next;
        free(block);
    }
    free(document->nodes);
    free(document->fields);
    free(document->metadata);
    free(document->defs);
    free(document);
}

sulfur_status sulfur_x3d_document_load_memory(const void *data, size_t size, const char *source,
    const sulfur_x3d_config *requested, sulfur_x3d_document_diagnostic *out_diagnostic, sulfur_x3d_document **out)
{
    if (out_diagnostic != NULL) {
        *out_diagnostic = (sulfur_x3d_document_diagnostic){0};
    }
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (data == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_x3d_config config = effective_config(requested);
    if (size > config.limits.max_bytes || sizeof(sulfur_x3d_document) > config.limits.max_retained_bytes) {
        diagnostic(out_diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, 0, 0, NULL, NULL, "Document size limit exceeded");
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_x3d_document *document = calloc(1, sizeof(*document));
    if (document == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    document->config = config;
    document->retained = sizeof(*document);
    document->info.first_node = SULFUR_X3D_NO_NODE;
    document->info.xml_standalone = -1;
    parser_memory memory = {.max_bytes = config.limits.max_parser_bytes,
        .max_allocations = config.limits.max_parser_allocations};
    parser_memory *previous = active_memory;
    active_memory = &memory;
    const XML_Memory_Handling_Suite allocator = {xml_allocate, xml_resize, xml_release};
    XML_Parser parser = XML_ParserCreate_MM(NULL, &allocator, NULL);
    parse_state state = {.parser = parser, .document = document, .diagnostic = out_diagnostic,
        .current = SULFUR_X3D_NO_NODE, .last_root = SULFUR_X3D_NO_NODE};
    state.locale = newlocale(LC_NUMERIC_MASK, "C", NULL);
    if (parser == NULL || state.locale == NULL) {
        state.status = memory.limited ? SULFUR_STATUS_INVALID_RANGE : SULFUR_STATUS_ALLOCATION_FAILED;
        diagnostic(out_diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, 0, 0, NULL, NULL,
            memory.limited ? "Expat allocation limit exceeded" : "Could not initialize XML parser");
    } else {
        document->info.source = copy_string(&state, source);
        XML_SetUserData(parser, &state);
        XML_SetElementHandler(parser, start_element, end_element);
        XML_SetCharacterDataHandler(parser, characters);
        XML_SetXmlDeclHandler(parser, xml_declaration);
        XML_SetStartDoctypeDeclHandler(parser, doctype);
        XML_SetExternalEntityRefHandler(parser, external_entity);
        XML_SetSkippedEntityHandler(parser, skipped_entity);
        XML_SetParamEntityParsing(parser, XML_PARAM_ENTITY_PARSING_NEVER);
        size_t offset = 0;
        while (state.status == SULFUR_STATUS_SUCCESS) {
            if (config.cancelled != NULL && config.cancelled(config.cancel_user)) {
                state.status = SULFUR_STATUS_RESOURCE_BUSY;
                break;
            }
            const size_t remaining = size - offset;
            const int chunk = remaining > 65536 ? 65536 : (int)remaining;
            const bool final = (size_t)chunk == remaining;
            if (XML_Parse(parser, (const char *)data + offset, chunk, final) == XML_STATUS_ERROR) {
                if (state.status == SULFUR_STATUS_SUCCESS) {
                    const enum XML_Error error = XML_GetErrorCode(parser);
                    state.status = memory.limited ? SULFUR_STATUS_INVALID_RANGE : error == XML_ERROR_NO_MEMORY ?
                        SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_INVALID_ARGUMENT;
                    diagnostic(out_diagnostic, memory.limited ? SULFUR_X3D_DIAGNOSTIC_LIMIT : SULFUR_X3D_DIAGNOSTIC_XML,
                        XML_GetCurrentLineNumber64(parser), XML_GetCurrentColumnNumber64(parser) + 1, state.node, NULL,
                        memory.limited ? "Expat allocation limit exceeded" : XML_ErrorString(error));
                }
                break;
            }
            if (final) {
                break;
            }
            offset += (size_t)chunk;
        }
    }
    if (parser != NULL) {
        XML_ParserFree(parser);
    }
    active_memory = previous;
    if (state.locale != NULL) {
        freelocale(state.locale);
    }
    if (state.status == SULFUR_STATUS_SUCCESS) {
        document->info.retained_bytes = document->retained;
        *out = document;
    } else {
        sulfur_x3d_document_destroy(document);
    }
    return state.status;
}

sulfur_status sulfur_x3d_document_load_file(const char *path, const sulfur_x3d_config *requested,
    sulfur_x3d_document_diagnostic *out_diagnostic, sulfur_x3d_document **out)
{
    if (out_diagnostic != NULL) {
        *out_diagnostic = (sulfur_x3d_document_diagnostic){0};
    }
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (path == NULL || *path == '\0') {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_x3d_config config = effective_config(requested);
    void *bytes;
    size_t size;
    const asset_read_error error = asset_read_file(open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK),
        config.limits.max_bytes, true, &bytes, &size);
    if (error != ASSET_READ_OK) {
        diagnostic(out_diagnostic, error == ASSET_READ_LIMIT ? SULFUR_X3D_DIAGNOSTIC_LIMIT : SULFUR_X3D_DIAGNOSTIC_IO,
            0, 0, NULL, NULL, error == ASSET_READ_LIMIT ? "Input byte limit exceeded" : "Could not read X3D file");
        return error == ASSET_READ_ALLOCATE ? SULFUR_STATUS_ALLOCATION_FAILED : error == ASSET_READ_LIMIT ?
            SULFUR_STATUS_INVALID_RANGE : SULFUR_STATUS_TRANSFER_FAILED;
    }
    const sulfur_status status = sulfur_x3d_document_load_memory(bytes, size, path, &config, out_diagnostic, out);
    free(bytes);
    return status;
}

const sulfur_x3d_info *sulfur_x3d_get_info(const sulfur_x3d_document *document)
{
    return document == NULL ? NULL : &document->info;
}

const sulfur_x3d_node *sulfur_x3d_get_node(const sulfur_x3d_document *document, uint32_t id)
{
    return document == NULL || id >= document->info.node_count ? NULL : &document->nodes[id].node;
}

const sulfur_x3d_metadata *sulfur_x3d_get_metadata(const sulfur_x3d_document *document, size_t index)
{
    return document == NULL || index >= document->info.metadata_count ? NULL : &document->metadata[index];
}

const sulfur_x3d_field *sulfur_x3d_get_field(const sulfur_x3d_document *document, size_t index)
{
    return document == NULL || index >= document->field_count ? NULL : &document->fields[index];
}

const sulfur_x3d_field *sulfur_x3d_find_field(const sulfur_x3d_document *document, uint32_t id, const char *name)
{
    const sulfur_x3d_node *node = sulfur_x3d_get_node(document, id);
    if (node == NULL || name == NULL) {
        return NULL;
    }
    for (size_t i = node->first_field; i < node->first_field + node->field_count; ++i) {
        if (strcmp(document->fields[i].name, name) == 0) {
            return &document->fields[i];
        }
    }
    return NULL;
}

sulfur_status sulfur_x3d_resolve_resource(const sulfur_x3d_document *document, uint32_t id, size_t url_index,
    size_t max_bytes, sulfur_asset_resource *resource)
{
    sulfur_asset_location location;
    return sulfur_x3d_resolve_resource_at(document, id, url_index, max_bytes, resource, &location);
}

const sulfur_x3d_config *sulfur_x3d_get_config(const sulfur_x3d_document *document)
{
    return document != NULL ? &document->config : NULL;
}

sulfur_status sulfur_x3d_resolve_resource_at(const sulfur_x3d_document *document, uint32_t id, size_t url_index,
    size_t max_bytes, sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    if (resource == NULL || location == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *resource = (sulfur_asset_resource){0};
    *location = (sulfur_asset_location){0};
    const sulfur_x3d_node *node = sulfur_x3d_get_node(document, id);
    if (node == NULL || max_bytes == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (document->config.resolve == NULL && document->config.resolve_relative == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (node->use_target != SULFUR_X3D_NO_NODE) {
        node = sulfur_x3d_get_node(document, node->use_target);
    }
    for (size_t i = node->first_field; i < node->first_field + node->field_count; ++i) {
        const sulfur_x3d_field *field = &document->fields[i];
        if (field->type != SULFUR_X3D_MFSTRING || !is_url_field(field->name)) {
            continue;
        }
        if (url_index < field->count) {
            const char *reference = field->value.strings[url_index];
            sulfur_status status = document->config.resolve_relative != NULL ?
                document->config.resolve_relative(document->info.source, reference, max_bytes,
                    document->config.resolve_user, resource, location) :
                document->config.resolve(reference, max_bytes, document->config.resolve_user, resource);
            if (status == SULFUR_STATUS_SUCCESS && (resource->size > max_bytes ||
                (resource->size != 0 && resource->data == NULL))) {
                status = SULFUR_STATUS_INVALID_RANGE;
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                if (resource->release != NULL) {
                    resource->release(resource->data, resource->user);
                }
                *resource = (sulfur_asset_resource){0};
                *location = (sulfur_asset_location){0};
            }
            return status;
        }
        url_index -= field->count;
    }
    return SULFUR_STATUS_INVALID_RANGE;
}

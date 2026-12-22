#define _GNU_SOURCE
#include "platform/platform_internal.h"
#include "fields_internal.h"
#include "../asset_io_internal.h"

#include <expat.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <limits.h>
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>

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

typedef struct url_field_source {
    const struct url_field_source *next;
    const char *field, *source;
    const sulfur_x3d_node *authored;
} url_field_source;

typedef struct node_record {
    sulfur_x3d_node node;
    uint32_t last_child, scope, route_source, prototype_root, original, dependency_depth;
    size_t text_length, text_capacity;
    const sulfur_x3d_field_definition *proto_fields;
    size_t proto_field_count;
    const char *defining_source, *prototype_failure;
    const url_field_source *url_sources;
    const sulfur_x3d_document_diagnostic *prototype_diagnostics;
    size_t prototype_diagnostic_count, prototype_diagnostics_omitted;
    bool behavior_only;
} node_record;

typedef struct def_entry {
    uint64_t hash;
    uint32_t node;
} def_entry;

struct sulfur_x3d_document {
    atomic_uint references;
    sulfur_x3d_configuration config;
    sulfur_x3d_information info;
    node_record *nodes;
    sulfur_x3d_field *fields;
    sulfur_x3d_metadata *metadata;
    def_entry *defs;
    allocation *owned;
    x3d_proto_connection *proto_connections;
    size_t proto_connection_count, proto_connection_capacity;
    sulfur_x3d_document **prototype_dependencies;
    size_t prototype_dependency_count, prototype_dependency_capacity;
    size_t node_capacity, field_capacity, field_count, metadata_capacity;
    size_t def_capacity, def_count, retained;
    bool borrowed_text;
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
    const sulfur_x3d_node *location;
} parse_state;

void sulfur_x3d_configuration_default(sulfur_x3d_configuration *config)
{
    if (config != NULL) {
        *config = (sulfur_x3d_configuration){.limits = {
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

static sulfur_x3d_configuration effective_config(const sulfur_x3d_configuration *requested)
{
    sulfur_x3d_configuration config;
    sulfur_x3d_configuration_default(&config);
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
        config.allow_nonplanar_polygons = requested->allow_nonplanar_polygons;
        config.skip_invalid_interpolators = requested->skip_invalid_interpolators;
        config.recover_malformed_assets = requested->recover_malformed_assets;
        config.suppress_headlight = requested->suppress_headlight;
        config.enable_scripts = requested->enable_scripts;
        config.frame_default_viewpoint = requested->frame_default_viewpoint;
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
    *out = (sulfur_x3d_document_diagnostic){.kind = kind, .line = line, .column = column, .occurrences = 1};
    if (node != NULL) {
        snprintf(out->node, sizeof(out->node), "%s", node);
    }
    if (field != NULL) {
        snprintf(out->field, sizeof(out->field), "%s", field);
    }
    snprintf(out->reason, sizeof(out->reason), "%s", reason);
}

static void diagnostic_source(sulfur_x3d_document_diagnostic *out, const char *source)
{
    if (out == NULL || source == NULL) return;
    snprintf(out->source, sizeof(out->source), "%s", source);
    if (strncmp(source, "https://", 8) == 0 || strncmp(source, "http://", 7) == 0)
        snprintf(out->effective_url, sizeof(out->effective_url), "%s", source);
}

static void fail(parse_state *state, sulfur_status status, sulfur_x3d_diagnostic_kind kind,
    const char *field, const char *reason)
{
    if (state->status != SULFUR_STATUS_SUCCESS) {
        return;
    }
    state->status = status;
    const size_t line = state->parser != NULL ? XML_GetCurrentLineNumber64(state->parser) :
        state->location != NULL ? state->location->line : 0;
    const size_t column = state->parser != NULL ? XML_GetCurrentColumnNumber64(state->parser)+1 :
        state->location != NULL ? state->location->column : 0;
    diagnostic(state->diagnostic,kind,line,column,state->node,field != NULL ? field : state->field,reason);
    if (state->diagnostic != NULL && state->location != NULL && state->location->def != NULL)
        snprintf(state->diagnostic->def, sizeof(state->diagnostic->def), "%s", state->location->def);
    if (state->parser != NULL) XML_StopParser(state->parser, XML_FALSE);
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

static def_entry *def_slot(const sulfur_x3d_document *document, const char *name,uint32_t scope,uint64_t hash)
{
    size_t index = (size_t)hash & (document->def_capacity - 1);
    while (document->defs[index].node != 0) {
        const def_entry entry = document->defs[index];
        const node_record *record = &document->nodes[entry.node - 1];
        if (entry.hash == hash && record->scope == scope && strcmp(record->node.def, name) == 0) {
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
            const node_record *record = &document->nodes[old[i].node - 1];
            *def_slot(document,record->node.def,record->scope,old[i].hash) = old[i];
        }
    }
    free(old);
    document->retained += (next - previous) * sizeof(*defs);
    return true;
}

static const sulfur_x3d_node *scoped_def(const sulfur_x3d_document *document,uint32_t scope,const char *name)
{
    if (document == NULL || name == NULL || document->def_capacity == 0) {
        return NULL;
    }
    const uint32_t index = def_slot(document,name,scope,def_hash(name)^scope)->node;
    return index == 0 ? NULL : &document->nodes[index - 1].node;
}

const sulfur_x3d_node *x3d_document_find_def(const sulfur_x3d_document *document,uint32_t id,const char *name)
{
    const uint32_t scope = document != NULL && id < document->info.node_count ? document->nodes[id].scope : 0;
    return scoped_def(document,scope,name);
}

const sulfur_x3d_node *sulfur_x3d_find_def(const sulfur_x3d_document *document, const char *name)
{
    return x3d_document_find_def(document,SULFUR_X3D_NO_NODE,name);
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
        } else if (node && type == SULFUR_X3D_RAW && definition == NULL && strchr(name, ':') == NULL) {
            ++document->info.unsupported_fields;
        }
    }
    state->field = NULL;
    return state->status == SULFUR_STATUS_SUCCESS;
}

static bool valid_name(const char *name)
{
    if (name == NULL || *name == '\0' || strspn(name, "0123456789+-.") != 0) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)name; *p != 0; ++p) {
        if (*p <= 32 || *p == 127 || strchr("\"#',[]\\{}", *p) != NULL) {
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
    if (parent != SULFUR_X3D_NO_NODE &&
        (strcmp(document->nodes[parent].node.type,"IMPORT") == 0 ||
         strcmp(document->nodes[parent].node.type,"EXPORT") == 0)) {
        invalid(state,SULFUR_X3D_DIAGNOSTIC_STRUCTURE,NULL,"IMPORT and EXPORT cannot contain nodes");
        return;
    }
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
    const uint32_t scope = parent == SULFUR_X3D_NO_NODE ? 0 :
        strcmp(nodes[parent].node.type,"ProtoDeclare") == 0 ? parent+1 : nodes[parent].scope;
    nodes[id] = (node_record){.node = {
        .type = copy_string(state, name), .container_field = container, .id = id, .parent = parent,
        .first_child = SULFUR_X3D_NO_NODE, .next_sibling = SULFUR_X3D_NO_NODE, .use_target = SULFUR_X3D_NO_NODE,
        .depth = state->depth - 3, .line = XML_GetCurrentLineNumber64(state->parser),
        .column = XML_GetCurrentColumnNumber64(state->parser) + 1, .first_field = first_field,
        .field_count = count, .recognized = recognized,
    }, .last_child = SULFUR_X3D_NO_NODE,.scope = scope,.route_source = id,.prototype_root = SULFUR_X3D_NO_NODE,.original = id};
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
            if (strcmp(name,"ProtoInstance") != 0 || strcmp(field->name,"name") != 0) additional = field->name;
        }
    }
    if (strcmp(name,"IMPORT") == 0 || strcmp(name,"EXPORT") == 0) {
        const bool imported = strcmp(name,"IMPORT") == 0;
        for (size_t i = first_field; i < first_field + count; ++i) {
            const sulfur_x3d_field *field = &document->fields[i];
            const bool allowed = strcmp(field->name,"AS") == 0 || (imported ?
                strcmp(field->name,"inlineDEF") == 0 || strcmp(field->name,"importedDEF") == 0 ||
                strcmp(field->name,"exportedDEF") == 0 : strcmp(field->name,"localDEF") == 0);
            if (!allowed || !valid_name(field->raw)) {
                invalid(state,SULFUR_X3D_DIAGNOSTIC_FIELD,field->name,"Invalid IMPORT or EXPORT attribute");
                return;
            }
        }
    }
    if (node->use != NULL) {
        if (!valid_name(node->use) || node->def != NULL || additional != NULL) {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_REFERENCE, additional != NULL ? additional : "USE",
                "A USE node requires a valid USE name and may only override XML attributes");
            return;
        }
        const sulfur_x3d_node *target = scoped_def(document,scope,node->use);
        if (target == NULL || strcmp(name, target->type) != 0) {
            if (target == NULL) {
                for (uint32_t i = 0; i < id; ++i) {
                    if (nodes[i].scope != scope || strcmp(nodes[i].node.type,"IMPORT") != 0) continue;
                    const sulfur_x3d_field *alias = sulfur_x3d_find_field(document,i,"AS");
                    if (alias == NULL) alias = sulfur_x3d_find_field(document,i,"importedDEF");
                    if (alias == NULL) alias = sulfur_x3d_find_field(document,i,"exportedDEF");
                    if (alias != NULL && strcmp(alias->raw,node->use) == 0) {
                        invalid(state,SULFUR_X3D_DIAGNOSTIC_REFERENCE,"USE","An imported node cannot be instantiated with USE");
                        return;
                    }
                }
            }
            if (target != NULL || !document->config.recover_malformed_assets ||
                (strcmp(name,"Coordinate") != 0 && strcmp(name,"CoordinateDouble") != 0)) {
                invalid(state, SULFUR_X3D_DIAGNOSTIC_REFERENCE, "USE", target == NULL ?
                    "USE refers to an undefined DEF" : "USE node type differs from its DEF");
                return;
            }
        }
        if (target != NULL) {
            for (uint32_t ancestor = parent; ancestor != SULFUR_X3D_NO_NODE; ancestor = nodes[ancestor].node.parent) {
                if (ancestor == target->id) {
                    bool delayed = false;
                    bool audio = document->info.version != NULL && document->info.version[0] == '4';
                    for (uint32_t current = parent; audio; current = nodes[current].node.parent) {
                        const char *type = nodes[current].node.type;
                        audio = x3d_attribute_type(type,"channelCountMode") == SULFUR_X3D_SFSTRING &&
                            x3d_attribute_type(type,"children") == SULFUR_X3D_MFNODE;
                        delayed |= strcmp(type,"Delay") == 0;
                        if (current == ancestor) break;
                    }
                    if (audio && delayed && (node->container_field == NULL ||
                        strcmp(node->container_field,"children") == 0)) break;
                    invalid(state, SULFUR_X3D_DIAGNOSTIC_REFERENCE, "USE", "USE creates a circular reference");
                    return;
                }
            }
            node->use_target = target->id;
        }
    } else if (node->def != NULL) {
        if (!valid_name(node->def) || scoped_def(document,scope,node->def) != NULL) {
            invalid(state, SULFUR_X3D_DIAGNOSTIC_REFERENCE, "DEF", "Invalid or duplicate DEF name");
            return;
        }
        if (!reserve_def(state)) {
            return;
        }
        const uint64_t hash = def_hash(node->def)^scope;
        *def_slot(document,node->def,scope,hash) = (def_entry){hash,id+1};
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
        (version[0] == '4' && (version[2] == '0' || version[2] == '1')));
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
            fail(state, SULFUR_STATUS_UNSUPPORTED, SULFUR_X3D_DIAGNOSTIC_VERSION, "version",
                "Expected X3D version 3.0 through 3.3, 4.0 or 4.1");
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
        if (state->status != SULFUR_STATUS_SUCCESS && state->diagnostic != NULL) {
            for (size_t i = 0; i < count; ++i) {
                if (strcmp(attributes[2*i],"DEF") == 0) {
                    snprintf(state->diagnostic->def,sizeof(state->diagnostic->def),"%s",attributes[2*i+1]);
                    break;
                }
            }
        }
    }
    state->node = state->current == SULFUR_X3D_NO_NODE ? NULL : document->nodes[state->current].node.type;
}

static sulfur_x3d_field_type prototype_type(const char *name);
static const char *node_attribute(const sulfur_x3d_document *document,uint32_t id,const char *name);

static void parse_script_fields(parse_state *state, node_record *script)
{
    const sulfur_x3d_document *document = state->document;
    size_t count = 0;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,script->node.first_child);
        child != NULL; child = sulfur_x3d_get_node(document,child->next_sibling)) {
        count += strcmp(child->type,"field") == 0;
    }
    if (count == 0) return;
    if (count > document->config.limits.max_field_values || count > SIZE_MAX/sizeof(sulfur_x3d_field_definition)) {
        limit(state,NULL,"Script interface field limit exceeded");
        return;
    }
    sulfur_x3d_field_definition *fields = retain(state,count*sizeof(*fields));
    if (fields == NULL) return;
    size_t used = 0;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,script->node.first_child);
        child != NULL; child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (strcmp(child->type,"field") != 0) continue;
        const char *field_name = node_attribute(document,child->id,"name");
        const char *access_name = node_attribute(document,child->id,"accessType");
        const sulfur_x3d_field_type type = prototype_type(node_attribute(document,child->id,"type"));
        static const char *const access_names[] = {"initializeOnly","inputOnly","outputOnly","inputOutput"};
        size_t access = 0;
        while (access < sizeof(access_names)/sizeof(access_names[0]) &&
            (access_name == NULL || strcmp(access_name,access_names[access]) != 0)) ++access;
        bool duplicate = field_name != NULL &&
            sulfur_x3d_find_field_definition("Script",field_name,(unsigned)strtoul(document->info.version,NULL,10)) != NULL;
        const char *const reserved[] = {"Browser","X3DConstants","initialize","prepareEvents","eventsProcessed","shutdown",
            "Matrix3","Matrix4","X3DMatrix3","X3DMatrix4","VrmlMatrix","__sulfur_script","__sulfur_sai"};
        for (size_t i = 0; field_name != NULL && i < sizeof(reserved)/sizeof(*reserved); ++i)
            duplicate |= strcmp(field_name,reserved[i]) == 0;
        duplicate |= prototype_type(field_name) != SULFUR_X3D_RAW;
        for (size_t i = 0; valid_name(field_name) && i < used; ++i) duplicate |= strcmp(fields[i].name,field_name) == 0;
        if (!valid_name(field_name) || duplicate || type == SULFUR_X3D_RAW ||
            access == sizeof(access_names)/sizeof(access_names[0])) {
            if (document->config.recover_malformed_assets) continue;
            invalid(state,SULFUR_X3D_DIAGNOSTIC_FIELD,"field","Invalid or duplicate Script interface field");
            return;
        }
        const char *raw = node_attribute(document,child->id,"value");
        const sulfur_x3d_node *content = sulfur_x3d_get_node(document,child->first_child);
        const bool node_type = type == SULFUR_X3D_SFNODE || type == SULFUR_X3D_MFNODE;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (((raw != NULL || content != NULL) &&
                (access == SULFUR_X3D_INPUT_ONLY || access == SULFUR_X3D_OUTPUT_ONLY)) ||
            (content != NULL && (!node_type || raw != NULL ||
                (type == SULFUR_X3D_SFNODE && content->next_sibling != SULFUR_X3D_NO_NODE)))) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        } else if (raw != NULL) {
            sulfur_x3d_field *initial = NULL;
            status = sulfur_x3d_field_parse(type,raw,document->config.limits.max_field_values,&initial);
            sulfur_x3d_field_destroy(initial);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            if (document->config.recover_malformed_assets && status == SULFUR_STATUS_INVALID_ARGUMENT) continue;
            state->location = child;
            fail(state,status,SULFUR_X3D_DIAGNOSTIC_FIELD,field_name,"Invalid typed Script default or field access");
            state->location = NULL;
            return;
        }
        fields[used++] = (sulfur_x3d_field_definition){field_name,type,(sulfur_x3d_field_access)access,0};
    }
    script->proto_fields = fields;
    script->proto_field_count = used;
}

static void end_element(void *user, const char *name)
{
    parse_state *state = user;
    sulfur_x3d_document *document = state->document;
    if (state->depth == 1 && !state->scene) {
        state->node = name;
        invalid(state, SULFUR_X3D_DIAGNOSTIC_STRUCTURE, NULL, "X3D is missing its Scene");
    } else if (state->depth >= 3 && state->scene && state->current != SULFUR_X3D_NO_NODE) {
        if (state->status == SULFUR_STATUS_SUCCESS && strcmp(name,"Script") == 0)
            parse_script_fields(state,&document->nodes[state->current]);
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
    if (record == NULL || (record->node.recognized && strcmp(record->node.type,"Script") != 0) || record->node.use != NULL) {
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

sulfur_x3d_document *x3d_document_retain(const sulfur_x3d_document *document)
{
    sulfur_x3d_document *retained = (sulfur_x3d_document *)document;
    atomic_fetch_add_explicit(&retained->references,1,memory_order_relaxed);
    return retained;
}

void sulfur_x3d_document_destroy(sulfur_x3d_document *document)
{
    if (document == NULL || atomic_fetch_sub_explicit(&document->references,1,memory_order_acq_rel) != 1) {
        return;
    }
    for (uint32_t i = 0; !document->borrowed_text && i < document->info.node_count; ++i) {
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
    free(document->proto_connections);
    for (size_t i = 0; i < document->prototype_dependency_count; ++i)
        sulfur_x3d_document_destroy(document->prototype_dependencies[i]);
    free(document->prototype_dependencies);
    free(document);
}

enum { PROTOTYPE_FIELDS = 128, PROTOTYPE_LIMIT = 4096, PROTOTYPE_DEPTH = 64 };

typedef struct proto_library proto_library;

typedef struct proto_template {
    const char *name;
    uint32_t declaration, body;
    sulfur_x3d_field_definition *fields;
    uint32_t *defaults;
    size_t field_count;
    struct proto_template *implementation;
    proto_library *implementation_library;
    const char *unavailable;
    const sulfur_x3d_document_diagnostic *diagnostics;
    size_t diagnostic_count, diagnostics_omitted;
    bool external;
} proto_template;

struct proto_library {
    proto_library *next;
    const sulfur_x3d_document *document;
    proto_template *templates;
    size_t template_count;
    sulfur_status status;
};

typedef struct proto_value {
    const char *raw;
    const sulfur_x3d_node *authored;
    uint32_t node, scope;
    proto_library *library;
} proto_value;

typedef struct proto_frame {
    const struct proto_frame *parent;
    const proto_template *prototype, *exposed;
    uint32_t scope, interface_node, dependency_depth;
    proto_value *values;
} proto_frame;

typedef struct proto_reference {
    uint32_t source, scope, clone;
    const proto_library *library;
} proto_reference;

typedef struct proto_resource {
    const proto_library *caller;
    proto_library *library;
    const char *reference;
} proto_resource;

typedef struct proto_expansion {
    parse_state parse;
    const sulfur_x3d_document *source;
    const sulfur_x3d_document *original;
    proto_library *library, *libraries;
    x3d_proto_resolver resolve;
    void *resolve_user;
    proto_reference *references;
    size_t reference_count, reference_capacity;
    proto_resource *resources;
    size_t resource_count, resource_capacity;
    uint32_t next_scope, dependency_depth;
    struct timespec started;
    bool has_clock;
} proto_expansion;

typedef struct proto_override {
    const sulfur_x3d_field_definition *field;
    proto_value value;
    unsigned access;
} proto_override;

static const char *node_attribute(const sulfur_x3d_document *document,uint32_t id,const char *name)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(document,id,name);
    return field != NULL ? field->raw : NULL;
}

static bool prototype_node_type(sulfur_x3d_field_type type)
{
    return type == SULFUR_X3D_SFNODE || type == SULFUR_X3D_MFNODE;
}

static const char *const field_type_names[] = {NULL,"SFBool","SFInt32","SFFloat","SFDouble","SFString","SFVec2f","SFVec3f",
    "SFVec3d","SFVec4f","SFRotation","SFColor","SFColorRGBA","SFImage","MFInt32","MFFloat","MFDouble","MFString",
    "MFVec2f","MFVec3f","MFVec3d","MFColor","MFColorRGBA","MFRotation","MFVec2d","SFTime","MFTime","SFNode","MFNode","MFBool",
    "SFVec2d","SFVec4d","MFVec4f","MFVec4d","SFMatrix3f","SFMatrix3d","SFMatrix4f","SFMatrix4d",
    "MFMatrix3f","MFMatrix3d","MFMatrix4f","MFMatrix4d","MFImage"};

const char *x3d_field_type_name(sulfur_x3d_field_type type)
{
    return (unsigned)type < sizeof(field_type_names)/sizeof(*field_type_names) ? field_type_names[type] : NULL;
}

static sulfur_x3d_field_type prototype_type(const char *name)
{
    for (size_t i = 1; name != NULL && i < sizeof(field_type_names)/sizeof(*field_type_names); ++i) {
        if (strcmp(name,field_type_names[i]) == 0) return (sulfur_x3d_field_type)i;
    }
    return SULFUR_X3D_RAW;
}

static const char *prototype_default(sulfur_x3d_field_type type)
{
    switch (type) {
    case SULFUR_X3D_SFBOOL: return "false";
    case SULFUR_X3D_SFINT32: case SULFUR_X3D_SFFLOAT: case SULFUR_X3D_SFDOUBLE: return "0";
    case SULFUR_X3D_SFTIME: return "-1";
    case SULFUR_X3D_SFVEC2F: case SULFUR_X3D_SFVEC2D: return "0 0";
    case SULFUR_X3D_SFVEC3F: case SULFUR_X3D_SFVEC3D: case SULFUR_X3D_SFCOLOR: return "0 0 0";
    case SULFUR_X3D_SFVEC4F: case SULFUR_X3D_SFVEC4D: case SULFUR_X3D_SFCOLORRGBA: return "0 0 0 0";
    case SULFUR_X3D_SFMATRIX3F: case SULFUR_X3D_SFMATRIX3D: return "1 0 0 0 1 0 0 0 1";
    case SULFUR_X3D_SFMATRIX4F: case SULFUR_X3D_SFMATRIX4D: return "1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1";
    case SULFUR_X3D_SFROTATION: return "0 0 1 0";
    case SULFUR_X3D_SFIMAGE: return "0 0 0";
    case SULFUR_X3D_SFNODE: return "NULL";
    default: return "";
    }
}

static void prototype_location(proto_expansion *exp,const sulfur_x3d_node *node)
{
    exp->parse.location = node;
    exp->parse.node = node->type;
}

static bool prototype_value(proto_expansion *exp,const sulfur_x3d_node *node,
    const sulfur_x3d_field_definition *field,uint32_t scope,proto_value *value)
{
    const char *raw = node_attribute(exp->source,node->id,"value");
    const sulfur_x3d_node *child = sulfur_x3d_get_node(exp->source,node->first_child);
    *value = (proto_value){.raw = raw != NULL ? raw : prototype_default(field->type), .authored = node,
        .node = node->first_child,.scope = scope,.library = exp->library};
    if ((child != NULL && (!prototype_node_type(field->type) || raw != NULL ||
        (field->type == SULFUR_X3D_SFNODE && child->next_sibling != SULFUR_X3D_NO_NODE))) ||
        ((raw != NULL || child != NULL) &&
            (field->access == SULFUR_X3D_INPUT_ONLY || field->access == SULFUR_X3D_OUTPUT_ONLY))) {
        invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_FIELD,"value","Invalid prototype field value for type or access");
        return false;
    }
    if (raw != NULL || (child == NULL && (field->access == SULFUR_X3D_INITIALIZE_ONLY || field->access == SULFUR_X3D_INPUT_OUTPUT))) {
        sulfur_x3d_field *parsed = NULL;
        const sulfur_status status = sulfur_x3d_field_parse(field->type,value->raw,
            exp->source->config.limits.max_field_values,&parsed);
        sulfur_x3d_field_destroy(parsed);
        if (status != SULFUR_STATUS_SUCCESS) {
            fail(&exp->parse,status,SULFUR_X3D_DIAGNOSTIC_FIELD,"value","Invalid typed prototype field value");
            return false;
        }
    }
    return true;
}

static void prepare_prototype(proto_expansion *exp,const sulfur_x3d_node *declaration,proto_template *prototype)
{
    prototype_location(exp,declaration);
    const char *name = node_attribute(exp->source,declaration->id,"name");
    if (!valid_name(name)) {
        invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_FIELD,"name","Prototype requires a valid name");
        return;
    }
    for (size_t i = 0; i < exp->library->template_count; ++i) {
        const proto_template *other = &exp->library->templates[i];
        if (exp->source->nodes[declaration->id].scope == exp->source->nodes[other->declaration].scope &&
            strcmp(name,other->name) == 0) {
            invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_REFERENCE,"name","Duplicate prototype name in this scope");
            return;
        }
    }
    const bool external = strcmp(declaration->type,"ExternProtoDeclare") == 0;
    const sulfur_x3d_node *body = sulfur_x3d_get_node(exp->source,declaration->first_child);
    const sulfur_x3d_node *interface = body != NULL && strcmp(body->type,"ProtoInterface") == 0 ? body : NULL;
    if (interface != NULL) body = sulfur_x3d_get_node(exp->source,interface->next_sibling);
    if (!external && (body == NULL || strcmp(body->type,"ProtoBody") != 0 || body->next_sibling != SULFUR_X3D_NO_NODE)) {
        invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_STRUCTURE,NULL,"Prototype requires a ProtoBody after its optional ProtoInterface");
        return;
    }
    const uint32_t first = external ? declaration->first_child : interface != NULL ? interface->first_child : SULFUR_X3D_NO_NODE;
    size_t count = 0;
    for (const sulfur_x3d_node *field = sulfur_x3d_get_node(exp->source,first);
        field != NULL; field = sulfur_x3d_get_node(exp->source,field->next_sibling)) ++count;
    if (count > PROTOTYPE_FIELDS) {
        limit(&exp->parse,NULL,"Prototype field limit exceeded");
        return;
    }
    *prototype = (proto_template){.name = name,.declaration = declaration->id,
        .body = external ? SULFUR_X3D_NO_NODE : body->id,.field_count = count,.external = external};
    if (count == 0) return;
    prototype->fields = retain(&exp->parse,count*sizeof(*prototype->fields));
    prototype->defaults = retain(&exp->parse,count*sizeof(*prototype->defaults));
    if (prototype->fields == NULL || prototype->defaults == NULL) return;
    size_t at = 0;
    for (const sulfur_x3d_node *field = sulfur_x3d_get_node(exp->source,first); field != NULL;
        field = sulfur_x3d_get_node(exp->source,field->next_sibling)) {
        prototype_location(exp,field);
        const char *field_name = node_attribute(exp->source,field->id,"name");
        const char *access_name = node_attribute(exp->source,field->id,"accessType");
        const sulfur_x3d_field_type type = prototype_type(node_attribute(exp->source,field->id,"type"));
        static const char *const accesses[] = {"initializeOnly","inputOnly","outputOnly","inputOutput"};
        unsigned access = 0;
        while (access < sizeof(accesses)/sizeof(*accesses) &&
            (access_name == NULL || strcmp(accesses[access],access_name) != 0)) ++access;
        bool duplicate = false;
        for (size_t j = 0; valid_name(field_name) && j < at; ++j) duplicate |= strcmp(prototype->fields[j].name,field_name) == 0;
        if (strcmp(field->type,"field") != 0 || !valid_name(field_name) || duplicate || type == SULFUR_X3D_RAW ||
            access >= sizeof(accesses)/sizeof(*accesses)) {
            invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_FIELD,NULL,"Invalid or duplicate prototype interface field");
            return;
        }
        const char *field_copy = copy_string(&exp->parse,field_name);
        if (field_copy == NULL) return;
        prototype->fields[at] = (sulfur_x3d_field_definition){field_copy,type,(sulfur_x3d_field_access)access,0};
        prototype->defaults[at] = field->id;
        proto_value ignored;
        if (external && (field->first_child != SULFUR_X3D_NO_NODE ||
            node_attribute(exp->source,field->id,"value") != NULL)) {
            invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_FIELD,"value","ExternProtoDeclare fields obtain defaults from their implementation");
            return;
        }
        if (!external && !prototype_value(exp,field,&prototype->fields[at],0,&ignored)) return;
        ++at;
    }
}

static proto_template *find_prototype(const proto_expansion *exp,const sulfur_x3d_node *instance)
{
    const char *name = node_attribute(exp->source,instance->id,"name");
    if (name == NULL) return NULL;
    uint32_t scope = exp->source->nodes[instance->id].scope;
    for (;;) {
        for (size_t i = exp->library->template_count; i != 0; --i) {
            proto_template *candidate = &exp->library->templates[i-1];
            if (candidate->declaration < instance->id && exp->source->nodes[candidate->declaration].scope == scope &&
                strcmp(candidate->name,name) == 0) return candidate;
        }
        if (scope == 0) return NULL;
        scope = exp->source->nodes[scope-1].scope;
    }
}

static void switch_proto_library(proto_expansion *exp,proto_library *library)
{
    exp->library = library;
    exp->source = library->document;
}

static proto_library *prepare_proto_library(proto_expansion *exp,const sulfur_x3d_document *document)
{
    size_t count = 0;
    for (uint32_t i = 0; i < document->info.node_count; ++i) {
        const char *type = document->nodes[i].node.type;
        count += strcmp(type,"ProtoDeclare") == 0 || strcmp(type,"ExternProtoDeclare") == 0;
    }
    if (count > PROTOTYPE_LIMIT) {
        limit(&exp->parse,"name","Prototype declaration limit exceeded");
        return NULL;
    }
    proto_library *library = retain(&exp->parse,sizeof(*library));
    if (library == NULL) return NULL;
    *library = (proto_library){.next = exp->libraries,.document = document};
    exp->libraries = library;
    if (count == 0) return library;
    library->templates = retain(&exp->parse,count*sizeof(*library->templates));
    if (library->templates == NULL) return NULL;
    proto_library *previous = exp->library;
    switch_proto_library(exp,library);
    for (uint32_t i = 0; i < document->info.node_count && exp->parse.status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_x3d_node *node = &document->nodes[i].node;
        if (strcmp(node->type,"ProtoDeclare") == 0 || strcmp(node->type,"ExternProtoDeclare") == 0) {
            prepare_prototype(exp,node,&library->templates[library->template_count]);
            ++library->template_count;
        }
    }
    library->status = exp->parse.status;
    if (previous != NULL) switch_proto_library(exp,previous);
    return library;
}

static size_t prototype_field_index(const proto_template *prototype,const char *name)
{
    for (size_t i = 0; i < prototype->field_count; ++i) {
        if (strcmp(prototype->fields[i].name,name) == 0) return i;
    }
    return prototype->field_count;
}

static uint32_t prototype_node(proto_expansion *exp,const sulfur_x3d_node *source,uint32_t slot,uint32_t scope)
{
    sulfur_x3d_document *document = exp->parse.document;
    if (slot == SULFUR_X3D_NO_NODE) {
        slot = document->info.node_count;
        if (slot >= document->config.limits.max_nodes || slot >= document->config.composition.max_nodes) {
            limit(&exp->parse,NULL,"Expanded prototype node limit exceeded");
            return SULFUR_X3D_NO_NODE;
        }
        node_record *nodes = grow(&exp->parse,document->nodes,&document->node_capacity,(size_t)slot+1,sizeof(*nodes));
        if (nodes == NULL) return SULFUR_X3D_NO_NODE;
        document->nodes = nodes;
        ++document->info.node_count;
    }
    document->nodes[slot] = (node_record){.node = *source,.last_child = SULFUR_X3D_NO_NODE,.scope = scope,
        .route_source = slot,.prototype_root = SULFUR_X3D_NO_NODE,.original = source->id};
    if (strcmp(source->type,"Script") == 0) {
        document->nodes[slot].proto_fields = exp->source->nodes[source->id].proto_fields;
        document->nodes[slot].proto_field_count = exp->source->nodes[source->id].proto_field_count;
    }
    sulfur_x3d_node *node = &document->nodes[slot].node;
    if (exp->source != exp->original) {
        document->nodes[slot].defining_source = exp->source->info.source;
        if (source->field_count != 0) {
            const size_t first = document->field_count;
            sulfur_x3d_field *fields = grow(&exp->parse,document->fields,&document->field_capacity,
                first+source->field_count,sizeof(*fields));
            if (fields == NULL) return SULFUR_X3D_NO_NODE;
            document->fields = fields;
            memcpy(fields+first,exp->source->fields+source->first_field,source->field_count*sizeof(*fields));
            document->field_count += source->field_count;
            node->first_field = first;
        }
    }
    node->id = slot;
    node->first_child = node->next_sibling = node->parent = node->use_target = SULFUR_X3D_NO_NODE;
    return slot;
}

static void prototype_attach(proto_expansion *exp,uint32_t parent,uint32_t child)
{
    if (child == SULFUR_X3D_NO_NODE) return;
    sulfur_x3d_document *document = exp->parse.document;
    node_record *nodes = document->nodes;
    uint32_t *first = parent == SULFUR_X3D_NO_NODE ? &document->info.first_node : &nodes[parent].node.first_child;
    uint32_t *last = parent == SULFUR_X3D_NO_NODE ? &exp->parse.last_root : &nodes[parent].last_child;
    if (*last == SULFUR_X3D_NO_NODE) *first = child;
    else nodes[*last].node.next_sibling = child;
    *last = child;
    nodes[child].node.parent = parent;
}

static bool prototype_register(proto_expansion *exp,uint32_t id)
{
    const node_record *record = &exp->parse.document->nodes[id];
    if (record->node.def == NULL) return true;
    if (scoped_def(exp->parse.document,record->scope,record->node.def) != NULL) {
        invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_REFERENCE,"DEF","Duplicate DEF in expanded prototype scope");
        return false;
    }
    if (!reserve_def(&exp->parse)) return false;
    const uint64_t hash = def_hash(record->node.def)^record->scope;
    *def_slot(exp->parse.document,record->node.def,record->scope,hash) = (def_entry){hash,id+1};
    ++exp->parse.document->def_count;
    return true;
}

static bool prototype_access(sulfur_x3d_field_access outer,sulfur_x3d_field_access inner)
{
    return outer == inner || inner == SULFUR_X3D_INPUT_OUTPUT;
}

static size_t prototype_overrides(proto_expansion *exp,const proto_frame *frame,const sulfur_x3d_node *source,
    const proto_template *nested,uint32_t target,proto_override *overrides)
{
    size_t count = 0;
    const unsigned version = (unsigned)strtoul(exp->source->info.version,NULL,10);
    for (const sulfur_x3d_node *is = sulfur_x3d_get_node(exp->source,source->first_child);
        is != NULL; is = sulfur_x3d_get_node(exp->source,is->next_sibling)) {
        if (strcmp(is->type,"IS") != 0) continue;
        prototype_location(exp,is);
        if (frame == NULL) {
            invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_STRUCTURE,NULL,"IS requires an enclosing prototype body");
            return 0;
        }
        for (const sulfur_x3d_node *connect = sulfur_x3d_get_node(exp->source,is->first_child); connect != NULL;
            connect = sulfur_x3d_get_node(exp->source,connect->next_sibling)) {
            prototype_location(exp,connect);
            const char *interface_name = node_attribute(exp->source,connect->id,"protoField");
            const char *node_name = node_attribute(exp->source,connect->id,"nodeField");
            size_t index = 0;
            while (interface_name != NULL && index < frame->prototype->field_count &&
                strcmp(frame->prototype->fields[index].name,interface_name) != 0) ++index;
            if (strcmp(connect->type,"connect") != 0 || interface_name == NULL || node_name == NULL ||
                index >= frame->prototype->field_count) {
                invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_REFERENCE,"protoField","IS/connect refers to a missing interface field");
                return 0;
            }
            const sulfur_x3d_field_definition *interface = &frame->prototype->fields[index];
            const sulfur_x3d_field_definition *field = NULL;
            if (nested != NULL) {
                for (size_t i = 0; i < nested->field_count; ++i)
                    if (strcmp(nested->fields[i].name,node_name) == 0) field = &nested->fields[i];
            } else {
                field = sulfur_x3d_find_field_definition(source->type,node_name,version);
                if (field == NULL && (interface->access == SULFUR_X3D_INPUT_ONLY || interface->access == SULFUR_X3D_OUTPUT_ONLY)) {
                    field = sulfur_x3d_resolve_event_field(source->type,node_name,version,interface->access == SULFUR_X3D_OUTPUT_ONLY);
                }
                if (field == NULL && strcmp(source->type,"Script") == 0) {
                    const node_record *script = &exp->source->nodes[source->id];
                    for (size_t i = 0; i < script->proto_field_count; ++i)
                        if (strcmp(script->proto_fields[i].name,node_name) == 0) field = &script->proto_fields[i];
                }
            }
            const bool initialize = interface->access == SULFUR_X3D_INITIALIZE_ONLY || interface->access == SULFUR_X3D_INPUT_OUTPUT;
            const bool input = interface->access == SULFUR_X3D_INPUT_ONLY || interface->access == SULFUR_X3D_INPUT_OUTPUT;
            const bool output = interface->access == SULFUR_X3D_OUTPUT_ONLY || interface->access == SULFUR_X3D_INPUT_OUTPUT;
            const unsigned access = (initialize ? 1U : 0U) | (input ? 2U : 0U) | (output ? 4U : 0U);
            bool duplicate = false;
            for (size_t i = 0; i < count; ++i) duplicate |= overrides[i].field == field && (overrides[i].access & access) != 0;
            if (field == NULL || field->type != interface->type || !prototype_access(interface->access,field->access) ||
                duplicate || count == PROTOTYPE_FIELDS) {
                invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_FIELD,"nodeField","Invalid or incompatible IS/connect fields");
                return 0;
            }
            overrides[count++] = (proto_override){field,frame->values[index],access};
            const bool exposed = frame->exposed == NULL ||
                prototype_field_index(frame->exposed,interface->name) < frame->exposed->field_count;
            if ((input || output) && exposed) {
                sulfur_x3d_document *document = exp->parse.document;
                x3d_proto_connection *connections = grow(&exp->parse,document->proto_connections,
                    &document->proto_connection_capacity,document->proto_connection_count+1,sizeof(*connections));
                if (connections == NULL) return 0;
                document->proto_connections = connections;
                connections[document->proto_connection_count++] = (x3d_proto_connection){
                    frame->interface_node,target,interface->name,field->name,input,output};
            }
            if (interface->access == SULFUR_X3D_INPUT_ONLY || interface->access == SULFUR_X3D_OUTPUT_ONLY)
                overrides[count-1].value.raw = NULL;
        }
    }
    return count;
}

static uint32_t expand_scene_node(proto_expansion *exp,const proto_frame *frame,const sulfur_x3d_node *source,
    uint32_t slot,uint32_t scope,const char *container,unsigned depth);

static uint32_t expand_prototype_value_node(proto_expansion *exp,const proto_frame *frame,const sulfur_x3d_node *source,
    uint32_t scope,const char *container,unsigned depth)
{
    sulfur_x3d_document *document = exp->parse.document;
    for (size_t i = 0; i < exp->reference_count; ++i) {
        const proto_reference *reference = &exp->references[i];
        if (reference->source != source->id || reference->scope != scope || reference->library != exp->library) continue;
        const uint32_t target = reference->clone;
        const uint32_t id = prototype_node(exp,source,SULFUR_X3D_NO_NODE,scope);
        if (id == SULFUR_X3D_NO_NODE) return id;
        const sulfur_x3d_node *defined = &document->nodes[target].node;
        sulfur_x3d_node *node = &document->nodes[id].node;
        node->type = defined->type;
        node->def = NULL;
        node->use = defined->def != NULL ? defined->def : defined->type;
        node->use_target = target;
        node->container_field = container;
        node->field_count = 0;
        return id;
    }
    uint32_t id = expand_scene_node(exp,frame,source,SULFUR_X3D_NO_NODE,scope,container,depth);
    if (id != SULFUR_X3D_NO_NODE && source->use == NULL) {
        proto_reference *grown = grow(&exp->parse,exp->references,&exp->reference_capacity,exp->reference_count+1,
            sizeof(*grown));
        if (grown == NULL) return SULFUR_X3D_NO_NODE;
        exp->references = grown;
        grown[exp->reference_count++] = (proto_reference){source->id,scope,id,exp->library};
    }
    return id;
}

static bool prototype_active(const proto_frame *frame,const proto_template *prototype)
{
    for (; frame != NULL; frame = frame->parent) {
        if (frame->prototype == prototype) return true;
    }
    return false;
}

static bool prototype_compatible(const proto_template *exposed,const proto_template *implementation)
{
    for (size_t i = 0; i < exposed->field_count; ++i) {
        const sulfur_x3d_field_definition *field = &exposed->fields[i];
        const size_t match = prototype_field_index(implementation,field->name);
        if (match == implementation->field_count || field->type != implementation->fields[match].type ||
            field->access != implementation->fields[match].access) return false;
    }
    return true;
}

static proto_library *keep_proto_library(proto_expansion *exp,sulfur_x3d_document *source)
{
    if (source->info.source != NULL) {
        for (proto_library *loaded = exp->libraries; loaded != NULL; loaded = loaded->next) {
            const char *url = loaded->document->info.source;
            if (url != NULL && strcmp(url,source->info.source) == 0) {
                sulfur_x3d_document_destroy(source);
                return loaded;
            }
        }
    }
    sulfur_x3d_document *output = exp->parse.document;
    sulfur_x3d_document **grown = grow(&exp->parse,output->prototype_dependencies,&output->prototype_dependency_capacity,
        output->prototype_dependency_count+1,sizeof(*grown));
    if (grown == NULL) {
        sulfur_x3d_document_destroy(source);
        return NULL;
    }
    output->prototype_dependencies = grown;
    grown[output->prototype_dependency_count++] = source;
    return prepare_proto_library(exp,source);
}

static proto_template *select_external_prototype(proto_library *library,const char *fragment)
{
    for (size_t i = 0; i < library->template_count; ++i) {
        proto_template *candidate = &library->templates[i];
        if (candidate->external || library->document->nodes[candidate->declaration].scope != 0) continue;
        if (fragment == NULL || strcmp(candidate->name,fragment) == 0) return candidate;
    }
    return NULL;
}

static int hex_fragment(unsigned char value)
{
    if (value >= '0' && value <= '9') return value-'0';
    if (value >= 'a' && value <= 'f') return value-'a'+10;
    if (value >= 'A' && value <= 'F') return value-'A'+10;
    return -1;
}

static bool decode_prototype_fragment(const char *escaped,char *decoded,size_t capacity)
{
    size_t used = 0;
    while (*escaped != '\0' && used+1 < capacity) {
        unsigned char value = (unsigned char)*escaped++;
        if (value == '%') {
            if (escaped[0] == '\0' || escaped[1] == '\0') return false;
            const int high = hex_fragment((unsigned char)escaped[0]);
            const int low = hex_fragment((unsigned char)escaped[1]);
            if (high < 0 || low < 0 || (high == 0 && low == 0)) return false;
            value = (unsigned char)((high<<4)|low);
            escaped += 2;
        }
        decoded[used++] = (char)value;
    }
    decoded[used] = '\0';
    return *escaped == '\0' && valid_name(decoded);
}

static proto_template *resolve_external_prototype(proto_expansion *exp,const proto_frame *frame,proto_template *declared)
{
    if (declared->implementation != NULL && !prototype_active(frame,declared->implementation)) return declared->implementation;
    if (declared->unavailable != NULL) return NULL;
    proto_library *caller = exp->library;
    const sulfur_x3d_field *urls = sulfur_x3d_find_field(caller->document,declared->declaration,"url");
    char failures[192] = "";
    size_t used = 0;
    sulfur_x3d_document_diagnostic attempts[8];
    size_t count = 0, omitted = 0;
    proto_template *selected = NULL;
    for (size_t i = 0; urls != NULL && i < urls->count && i < exp->original->config.composition.max_requests; ++i) {
        const char *url = urls->value.strings[i];
        const char *fragment = strchr(url,'#');
        const size_t path_length = fragment != NULL ? (size_t)(fragment-url) : strlen(url);
        if (fragment != NULL && *++fragment == '\0') fragment = NULL;
        char decoded[1024];
        const bool valid_fragment = fragment == NULL || decode_prototype_fragment(fragment,decoded,sizeof(decoded));
        if (fragment != NULL && valid_fragment) fragment = decoded;
        proto_library *library = path_length == 0 && fragment != NULL ? caller : NULL;
        sulfur_x3d_document_diagnostic result = {0};
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        for (size_t index = 0; library == NULL && index < exp->resource_count; ++index) {
            const proto_resource *resource = &exp->resources[index];
            if (resource->caller == caller && strlen(resource->reference) == path_length &&
                memcmp(resource->reference,url,path_length) == 0) library = resource->library;
        }
        if (library == NULL && path_length != 0 && exp->resolve != NULL && valid_fragment) {
            char *reference = strndup(url,path_length);
            if (reference == NULL) {
                fail(&exp->parse,SULFUR_STATUS_ALLOCATION_FAILED,SULFUR_X3D_DIAGNOSTIC_LIMIT,"url","Could not copy prototype URL");
                return NULL;
            }
            sulfur_x3d_document *source = NULL;
            status = exp->resolve(caller->document,declared->declaration,reference,exp->resolve_user,&result,&source);
            if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_x3d_document_diagnostic *saved = exp->parse.diagnostic;
                exp->parse.diagnostic = &result;
                library = keep_proto_library(exp,source);
                status = exp->parse.status;
                exp->parse.diagnostic = saved;
                if (status == SULFUR_STATUS_INVALID_ARGUMENT) exp->parse.status = SULFUR_STATUS_SUCCESS;
                switch_proto_library(exp,caller);
                if (library != NULL && status == SULFUR_STATUS_SUCCESS) {
                    const char *key = copy_string(&exp->parse,reference);
                    proto_resource *grown = grow(&exp->parse,exp->resources,&exp->resource_capacity,
                        exp->resource_count+1,sizeof(*grown));
                    if (grown != NULL) exp->resources = grown;
                    if (grown != NULL && key != NULL) grown[exp->resource_count++] = (proto_resource){caller,library,key};
                }
            }
            free(reference);
        }
        if (status == SULFUR_STATUS_ALLOCATION_FAILED || status == SULFUR_STATUS_RESOURCE_BUSY ||
            exp->parse.status != SULFUR_STATUS_SUCCESS) {
            fail(&exp->parse,status,SULFUR_X3D_DIAGNOSTIC_REFERENCE,"url","External prototype resolution was interrupted");
            return NULL;
        }
        const char *reason = !valid_fragment ? "Invalid prototype fragment" :
            result.reason[0] != '\0' ? result.reason : "External prototype resource is unavailable";
        if (valid_fragment && status == SULFUR_STATUS_SUCCESS && library != NULL && library->status == SULFUR_STATUS_SUCCESS) {
            proto_template *implementation = select_external_prototype(library,fragment);
            if (implementation == NULL) reason = "Prototype was not found";
            else if (!prototype_compatible(declared,implementation)) reason = "External interface does not match the prototype";
            else if (prototype_active(frame,implementation)) reason = "Recursive external prototype expansion";
            else {
                declared->implementation_library = library;
                selected = implementation;
                break;
            }
        }
        if (count < sizeof(attempts)/sizeof(*attempts)) {
            if (result.kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
                diagnostic(&result,status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                    !valid_fragment || status == SULFUR_STATUS_SUCCESS ? SULFUR_X3D_DIAGNOSTIC_REFERENCE :
                        SULFUR_X3D_DIAGNOSTIC_IO,0,0,NULL,"url",reason);
            }
            if (result.effective_url[0] == '\0') {
                const char *effective = library != NULL ? sulfur_x3d_get_information(library->document)->source : NULL;
                snprintf(result.effective_url,sizeof(result.effective_url),"%s",effective != NULL ? effective : url);
            }
            const sulfur_x3d_node *declaration = sulfur_x3d_get_node(caller->document, declared->declaration);
            if (result.line == 0) {
                result.line = declaration->line;
                result.column = declaration->column;
            }
            if (result.source[0] == '\0' && caller->document->info.source != NULL)
                snprintf(result.source, sizeof(result.source), "%s", caller->document->info.source);
            if (result.node[0] == '\0') snprintf(result.node, sizeof(result.node), "%s", declaration->type);
            attempts[count++] = result;
        } else {
            ++omitted;
        }
        if (used < sizeof(failures)-1) {
            const int count = snprintf(failures+used,sizeof(failures)-used,"%s%.30s: %.70s",used == 0 ? "" : "; ",url,reason);
            if (count > 0) used += (size_t)count < sizeof(failures)-used ? (size_t)count : sizeof(failures)-used-1;
        }
    }
    if (count != 0) {
        sulfur_x3d_document_diagnostic *kept = retain(&exp->parse,count*sizeof(*kept));
        if (kept == NULL) return NULL;
        for (size_t i = 0; i < count; ++i) {
            kept[i] = attempts[i];
            kept[i].recovered = selected != NULL;
        }
        declared->diagnostics = kept;
        declared->diagnostic_count = count;
        declared->diagnostics_omitted = omitted;
    }
    if (selected != NULL) return declared->implementation = selected;
    declared->unavailable = copy_string(&exp->parse,used != 0 ? failures : "External prototype has no URL alternatives");
    return NULL;
}

static uint32_t expand_prototype(proto_expansion *exp,const proto_frame *frame,const sulfur_x3d_node *instance,
    uint32_t slot,uint32_t scope,const char *container,unsigned depth)
{
    proto_template *declared = find_prototype(exp,instance);
    if (declared == NULL) {
        invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_REFERENCE,"name","ProtoInstance requires a preceding local prototype");
        return SULFUR_X3D_NO_NODE;
    }
    proto_library *caller = exp->library;
    const uint32_t parent_depth = frame != NULL ? frame->dependency_depth : 0;
    const uint32_t dependency_limit = exp->original->config.composition.max_inline_depth;
    const char *unavailable = NULL;
    const proto_template *prototype = declared;
    if (declared->external) {
        if (exp->dependency_depth >= dependency_limit || parent_depth >= dependency_limit-exp->dependency_depth) {
            unavailable = "External prototype dependency depth exceeded";
            prototype = NULL;
        } else prototype = resolve_external_prototype(exp,frame,declared);
    }
    sulfur_x3d_document *document = exp->parse.document;
    if (prototype == NULL) {
        if (exp->parse.status != SULFUR_STATUS_SUCCESS) return SULFUR_X3D_NO_NODE;
        const uint32_t id = prototype_node(exp,instance,slot,scope);
        if (id == SULFUR_X3D_NO_NODE || !prototype_register(exp,id)) return SULFUR_X3D_NO_NODE;
        document->nodes[id].prototype_failure = unavailable != NULL ? unavailable : declared->unavailable;
        if (unavailable == NULL) {
            document->nodes[id].prototype_diagnostics = declared->diagnostics;
            document->nodes[id].prototype_diagnostic_count = declared->diagnostic_count;
            document->nodes[id].prototype_diagnostics_omitted = declared->diagnostics_omitted;
        }
        return id;
    }
    proto_library *implementation = declared->external ? declared->implementation_library : caller;
    unsigned nesting = 0;
    for (const proto_frame *ancestor = frame; ancestor != NULL; ancestor = ancestor->parent) {
        if (ancestor->prototype == prototype || ++nesting >= PROTOTYPE_DEPTH) {
            invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_REFERENCE,"name","Recursive or excessively nested prototype");
            return SULFUR_X3D_NO_NODE;
        }
    }
    const uint32_t marker = prototype_node(exp,instance,SULFUR_X3D_NO_NODE,scope);
    if (marker == SULFUR_X3D_NO_NODE || !prototype_register(exp,marker)) return SULFUR_X3D_NO_NODE;
    node_record *record = &document->nodes[marker];
    record->proto_fields = declared->fields;
    record->proto_field_count = declared->field_count;
    record->prototype_diagnostics = declared->diagnostics;
    record->prototype_diagnostic_count = declared->diagnostic_count;
    record->prototype_diagnostics_omitted = declared->diagnostics_omitted;
    if (slot != SULFUR_X3D_NO_NODE && scope == 0) record->route_source = slot;
    proto_value values[PROTOTYPE_FIELDS];
    if (exp->next_scope == UINT32_MAX) {
        limit(&exp->parse,NULL,"Prototype namespace limit exceeded");
        return SULFUR_X3D_NO_NODE;
    }
    const uint32_t inner_scope = exp->next_scope++;
    switch_proto_library(exp,implementation);
    for (size_t i = 0; i < prototype->field_count; ++i) {
        const sulfur_x3d_node *field = sulfur_x3d_get_node(exp->source,prototype->defaults[i]);
        if (!prototype_value(exp,field,&prototype->fields[i],inner_scope,&values[i])) break;
    }
    switch_proto_library(exp,caller);
    if (exp->parse.status != SULFUR_STATUS_SUCCESS) return SULFUR_X3D_NO_NODE;
    bool assigned[PROTOTYPE_FIELDS] = {false};
    for (const sulfur_x3d_node *field = sulfur_x3d_get_node(exp->source,instance->first_child); field != NULL;
        field = sulfur_x3d_get_node(exp->source,field->next_sibling)) {
        if (strcmp(field->type,"IS") == 0) continue;
        prototype_location(exp,field);
        const char *name = node_attribute(exp->source,field->id,"name");
        const size_t i = name != NULL ? prototype_field_index(prototype,name) : prototype->field_count;
        if (strcmp(field->type,"fieldValue") != 0 || i == prototype->field_count || assigned[i] ||
            prototype_field_index(declared,name) == declared->field_count ||
            prototype->fields[i].access == SULFUR_X3D_INPUT_ONLY || prototype->fields[i].access == SULFUR_X3D_OUTPUT_ONLY) {
            invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_FIELD,"name","Invalid, duplicate, or non-initializable fieldValue");
            return SULFUR_X3D_NO_NODE;
        }
        if (!prototype_value(exp,field,&prototype->fields[i],scope,&values[i])) return SULFUR_X3D_NO_NODE;
        assigned[i] = true;
    }
    proto_override overrides[PROTOTYPE_FIELDS];
    const size_t count = prototype_overrides(exp,frame,instance,declared,marker,overrides);
    if (exp->parse.status != SULFUR_STATUS_SUCCESS) return SULFUR_X3D_NO_NODE;
    for (size_t i = 0; i < count; ++i) {
        if (overrides[i].value.raw != NULL)
            values[prototype_field_index(prototype,overrides[i].field->name)] = overrides[i].value;
    }
    const proto_frame inner = {.parent = frame,.prototype = prototype,.exposed = declared->external ? declared : NULL,
        .scope = inner_scope,.interface_node = marker,.values = values,.dependency_depth = parent_depth+declared->external};
    uint32_t first = SULFUR_X3D_NO_NODE;
    if (container == NULL) container = node_attribute(exp->source,instance->id,"containerField");
    switch_proto_library(exp,implementation);
    const sulfur_x3d_node *body = sulfur_x3d_get_node(exp->source,prototype->body);
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(exp->source,body->first_child); child != NULL;
        child = sulfur_x3d_get_node(exp->source,child->next_sibling)) {
        if (strcmp(child->type,"EXPORT") == 0 || strcmp(child->type,"ProtoDeclare") == 0 ||
            strcmp(child->type,"ExternProtoDeclare") == 0) continue;
        const bool statement = strcmp(child->type,"ROUTE") == 0 || strcmp(child->type,"IMPORT") == 0;
        const bool primary = !statement && first == SULFUR_X3D_NO_NODE;
        const uint32_t generated = expand_scene_node(exp,&inner,child,primary ? slot : SULFUR_X3D_NO_NODE,
            inner_scope,primary ? container : NULL,depth+1);
        if (exp->parse.status != SULFUR_STATUS_SUCCESS) break;
        if (primary) first = generated;
        else if (generated != SULFUR_X3D_NO_NODE) {
            document->nodes[generated].behavior_only = !statement;
            prototype_attach(exp,SULFUR_X3D_NO_NODE,generated);
        }
    }
    switch_proto_library(exp,caller);
    if (exp->parse.status != SULFUR_STATUS_SUCCESS) return SULFUR_X3D_NO_NODE;
    if (first == SULFUR_X3D_NO_NODE) {
        prototype_location(exp,instance);
        invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_STRUCTURE,NULL,"Prototype body must contain a node");
    } else document->nodes[marker].prototype_root = first;
    return first;
}

static uint32_t expand_scene_node(proto_expansion *exp,const proto_frame *frame,const sulfur_x3d_node *source,
    uint32_t slot,uint32_t scope,const char *container,unsigned depth)
{
    prototype_location(exp,source);
    if (depth > exp->source->config.limits.max_depth) {
        limit(&exp->parse,NULL,"Expanded prototype depth limit exceeded");
        return SULFUR_X3D_NO_NODE;
    }
    if (exp->source->config.cancelled != NULL && exp->source->config.cancelled(exp->source->config.cancel_user)) {
        fail(&exp->parse,SULFUR_STATUS_RESOURCE_BUSY,SULFUR_X3D_DIAGNOSTIC_LIMIT,NULL,"Prototype expansion cancelled");
        return SULFUR_X3D_NO_NODE;
    }
    struct timespec now;
    if (exp->has_clock && sulfur_monotonic_time(&now) == 0) {
        const int64_t elapsed = (int64_t)(now.tv_sec-exp->started.tv_sec)*1000+(now.tv_nsec-exp->started.tv_nsec)/1000000;
        if (elapsed >= exp->source->config.composition.max_duration_ms) {
            limit(&exp->parse,NULL,"Prototype expansion duration exceeded");
            return SULFUR_X3D_NO_NODE;
        }
    }
    if (source->use == NULL && strcmp(source->type,"ProtoInstance") == 0)
        return expand_prototype(exp,frame,source,slot,scope,container,depth);
    sulfur_x3d_document *document = exp->parse.document;
    const uint32_t id = prototype_node(exp,source,slot,scope);
    if (id == SULFUR_X3D_NO_NODE) return id;
    if (frame != NULL) document->nodes[id].dependency_depth = frame->dependency_depth;
    if (slot != SULFUR_X3D_NO_NODE && frame != NULL) document->nodes[id].route_source = SULFUR_X3D_NO_NODE;
    if (source->use != NULL) {
        const sulfur_x3d_node *defined = scoped_def(document,scope,source->use);
        if (defined == NULL) {
            invalid(&exp->parse,SULFUR_X3D_DIAGNOSTIC_REFERENCE,"USE","USE has no definition in the expanded scope");
            return SULFUR_X3D_NO_NODE;
        }
        const uint32_t primary = document->nodes[defined->id].prototype_root;
        const sulfur_x3d_node *target = primary == SULFUR_X3D_NO_NODE ? defined : &document->nodes[primary].node;
        sulfur_x3d_node *node = &document->nodes[id].node;
        node->type = target->type;
        node->use_target = target->id;
        const char *authored = node_attribute(exp->source,source->id,"containerField");
        const char *implicit = strcmp(source->type,"ProtoInstance") == 0 ? target->container_field : source->container_field;
        node->container_field = container != NULL ? container : authored != NULL ? authored : implicit;
        return id;
    }
    if (container != NULL) document->nodes[id].node.container_field = container;
    if (!prototype_register(exp,id)) return SULFUR_X3D_NO_NODE;
    if (strcmp(source->type,"ProtoDeclare") == 0 || strcmp(source->type,"ExternProtoDeclare") == 0) return id;
    proto_override overrides[PROTOTYPE_FIELDS];
    const size_t count = source->recognized ? prototype_overrides(exp,frame,source,NULL,id,overrides) : 0;
    if (exp->parse.status != SULFUR_STATUS_SUCCESS) return SULFUR_X3D_NO_NODE;
    size_t scalar = 0;
    for (size_t i = 0; i < count; ++i)
        scalar += overrides[i].value.raw != NULL && !prototype_node_type(overrides[i].field->type);
    if (scalar != 0) {
        const size_t first = document->field_count;
        const size_t fields = source->field_count+scalar;
        sulfur_x3d_field *grown = grow(&exp->parse,document->fields,&document->field_capacity,first+fields,sizeof(*grown));
        if (grown == NULL) return SULFUR_X3D_NO_NODE;
        document->fields = grown;
        for (size_t j = 0; j < source->field_count; ++j) {
            const sulfur_x3d_field *field = &exp->source->fields[source->first_field+j];
            bool overridden = false;
            for (size_t k = 0; k < count; ++k) {
                overridden |= overrides[k].value.raw != NULL && !prototype_node_type(overrides[k].field->type) &&
                    strcmp(overrides[k].field->name,field->name) == 0;
            }
            if (!overridden) grown[document->field_count++] = *field;
        }
        for (size_t i = 0; i < count; ++i) {
            const proto_override *override = &overrides[i];
            if (override->value.raw == NULL || prototype_node_type(override->field->type)) continue;
            sulfur_x3d_field *field = &grown[document->field_count++];
            *field = (sulfur_x3d_field){.name = override->field->name,.type = override->field->type,
                .access = override->field->access,.raw = override->value.raw};
            const sulfur_status status = x3d_field_decode(field,document->config.limits.max_field_values,exp->parse.locale,retain,&exp->parse);
            if (status != SULFUR_STATUS_SUCCESS) {
                fail(&exp->parse,status,SULFUR_X3D_DIAGNOSTIC_FIELD,field->name,"Could not apply prototype field value");
                return SULFUR_X3D_NO_NODE;
            }
            if (field->type == SULFUR_X3D_MFSTRING && is_url_field(field->name)) {
                url_field_source *url = retain(&exp->parse, sizeof(*url));
                if (url == NULL) return SULFUR_X3D_NO_NODE;
                *url = (url_field_source){document->nodes[id].url_sources, field->name,
                    override->value.library->document->info.source, override->value.authored};
                document->nodes[id].url_sources = url;
            }
        }
        document->nodes[id].node.first_field = first;
        document->nodes[id].node.field_count = document->field_count-first;
    }
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(exp->source,source->first_child); child != NULL;
        child = sulfur_x3d_get_node(exp->source,child->next_sibling)) {
        if (strcmp(child->type,"IS") == 0) continue;
        bool replaced = false;
        for (size_t i = 0; child->container_field != NULL && i < count; ++i)
            replaced |= overrides[i].value.raw != NULL && strcmp(child->container_field,overrides[i].field->name) == 0;
        if (replaced) continue;
        const uint32_t generated = expand_scene_node(exp,frame,child,scope == 0 ? child->id : SULFUR_X3D_NO_NODE,scope,NULL,depth+1);
        if (exp->parse.status != SULFUR_STATUS_SUCCESS) return SULFUR_X3D_NO_NODE;
        prototype_attach(exp,id,generated);
    }
    for (size_t i = 0; i < count; ++i) {
        const proto_override *override = &overrides[i];
        if (override->value.raw == NULL || !prototype_node_type(override->field->type)) continue;
        proto_library *previous = exp->library;
        switch_proto_library(exp,override->value.library);
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(exp->source,override->value.node); child != NULL;
            child = sulfur_x3d_get_node(exp->source,child->next_sibling)) {
            const uint32_t generated = expand_prototype_value_node(exp,frame,child,override->value.scope,override->field->name,depth+1);
            if (exp->parse.status != SULFUR_STATUS_SUCCESS) break;
            prototype_attach(exp,id,generated);
        }
        switch_proto_library(exp,previous);
        if (exp->parse.status != SULFUR_STATUS_SUCCESS) return SULFUR_X3D_NO_NODE;
    }
    return id;
}

sulfur_status x3d_document_expand_prototypes(const sulfur_x3d_document *source,uint32_t dependency_depth,
    x3d_proto_resolver resolve,void *user,
    sulfur_x3d_document_diagnostic *out_diagnostic,sulfur_x3d_document **expanded)
{
    *expanded = NULL;
    size_t count = 0;
    for (uint32_t i = 0; i < source->info.node_count; ++i) {
        const char *type = source->nodes[i].node.type;
        count += strcmp(type,"ProtoDeclare") == 0 || strcmp(type,"ExternProtoDeclare") == 0;
    }
    if (count == 0) return SULFUR_STATUS_SUCCESS;
    if (count > PROTOTYPE_LIMIT || source->info.node_count >= UINT32_MAX/2 ||
        source->retained >= source->config.limits.max_retained_bytes-sizeof(sulfur_x3d_document))
        return SULFUR_STATUS_INVALID_RANGE;
    sulfur_x3d_document *document = calloc(1,sizeof(*document));
    if (document == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    atomic_init(&document->references,1);
    document->config = source->config;
    document->info = source->info;
    document->info.first_node = SULFUR_X3D_NO_NODE;
    document->retained = source->retained+sizeof(*document);
    document->borrowed_text = true;
    proto_expansion exp = {.parse = {.document = document,.diagnostic = out_diagnostic,.last_root = SULFUR_X3D_NO_NODE},
        .source = source,.original = source,.resolve = resolve,.resolve_user = user,.next_scope = source->info.node_count+1,
        .dependency_depth = dependency_depth};
    exp.has_clock = sulfur_monotonic_time(&exp.started) == 0;
    exp.parse.locale = newlocale(LC_NUMERIC_MASK,"C",NULL);
    if (exp.parse.locale == NULL) exp.parse.status = SULFUR_STATUS_ALLOCATION_FAILED;
    document->nodes = grow(&exp.parse,NULL,&document->node_capacity,source->info.node_count,sizeof(*document->nodes));
    document->fields = grow(&exp.parse,NULL,&document->field_capacity,source->field_count,sizeof(*document->fields));
    document->metadata = grow(&exp.parse,NULL,&document->metadata_capacity,source->info.metadata_count,sizeof(*document->metadata));
    if (exp.parse.status == SULFUR_STATUS_SUCCESS) {
        memcpy(document->nodes,source->nodes,source->info.node_count*sizeof(*source->nodes));
        memcpy(document->fields,source->fields,source->field_count*sizeof(*source->fields));
        if (source->info.metadata_count != 0)
            memcpy(document->metadata,source->metadata,source->info.metadata_count*sizeof(*source->metadata));
        document->field_count = source->field_count;
        exp.library = prepare_proto_library(&exp,source);
    }
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(source,source->info.first_node);
        node != NULL && exp.parse.status == SULFUR_STATUS_SUCCESS; node = sulfur_x3d_get_node(source,node->next_sibling)) {
        const uint32_t generated = expand_scene_node(&exp,NULL,node,node->id,0,NULL,1);
        prototype_attach(&exp,SULFUR_X3D_NO_NODE,generated);
    }
    if (exp.parse.locale != NULL) freelocale(exp.parse.locale);
    free(exp.references);
    free(exp.resources);
    if (exp.parse.status == SULFUR_STATUS_SUCCESS) {
        document->info.retained_bytes = document->retained;
        *expanded = document;
    } else {
        if (out_diagnostic != NULL && source->info.source != NULL)
            snprintf(out_diagnostic->source,sizeof(out_diagnostic->source),"%s",source->info.source);
        sulfur_x3d_document_destroy(document);
    }
    return exp.parse.status;
}

const sulfur_x3d_field_definition *x3d_document_proto_fields(const sulfur_x3d_document *document,uint32_t node,size_t *count)
{
    *count = document->nodes[node].proto_field_count;
    return document->nodes[node].proto_fields;
}

const sulfur_x3d_field_definition *sulfur_x3d_get_script_fields(const sulfur_x3d_document *document,
    uint32_t node,size_t *count)
{
    if (count == NULL) return NULL;
    *count = 0;
    const sulfur_x3d_node *script = sulfur_x3d_get_node(document,node);
    return script != NULL && strcmp(script->type,"Script") == 0 ?
        x3d_document_proto_fields(document,node,count) : NULL;
}

const x3d_proto_connection *x3d_document_proto_connections(const sulfur_x3d_document *document,size_t *count)
{
    *count = document->proto_connection_count;
    return document->proto_connections;
}

bool x3d_document_behavior_node(const sulfur_x3d_document *document,uint32_t id)
{
    return document->nodes[id].behavior_only;
}

uint32_t x3d_document_route_source(const sulfur_x3d_document *document,uint32_t id)
{
    return document->nodes[id].route_source;
}

uint32_t x3d_document_name_scope(const sulfur_x3d_document *document,uint32_t id)
{
    return document->nodes[id].scope;
}

uint32_t x3d_document_proto_root(const sulfur_x3d_document *document,uint32_t id)
{
    return document->nodes[id].prototype_root;
}

uint32_t x3d_document_original_node(const sulfur_x3d_document *document,uint32_t id)
{
    return document->nodes[id].original;
}

const char *x3d_document_node_source(const sulfur_x3d_document *document,uint32_t id)
{
    if (id < document->info.node_count && document->nodes[id].defining_source != NULL)
        return document->nodes[id].defining_source;
    return document->info.source;
}

const char *x3d_document_url_source(const sulfur_x3d_document *document, uint32_t id, const char *field,
    sulfur_x3d_document_diagnostic *diagnostic)
{
    for (const url_field_source *url = document->nodes[id].url_sources; url != NULL; url = url->next) {
        if (strcmp(url->field, field) != 0) continue;
        if (diagnostic != NULL) {
            diagnostic->line = url->authored->line;
            diagnostic->column = url->authored->column;
        }
        return url->source;
    }
    return x3d_document_node_source(document, id);
}

uint32_t x3d_document_dependency_depth(const sulfur_x3d_document *document,uint32_t id)
{
    return document->nodes[id].dependency_depth;
}

const char *x3d_document_proto_failure(const sulfur_x3d_document *document,uint32_t id)
{
    return document->nodes[id].prototype_failure;
}

const sulfur_x3d_document_diagnostic *x3d_document_proto_diagnostics(const sulfur_x3d_document *document,uint32_t id,
    size_t *count,size_t *omitted)
{
    const node_record *record = &document->nodes[id];
    *count = record->prototype_diagnostic_count;
    *omitted = record->prototype_diagnostics_omitted;
    return record->prototype_diagnostics;
}

static sulfur_status parse_document(const void *data, size_t size, const char *source,
    const sulfur_x3d_configuration *requested, sulfur_x3d_document_diagnostic *out_diagnostic, sulfur_x3d_document **out)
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
    sulfur_x3d_configuration config = effective_config(requested);
    if (config.resolve == NULL && config.resolve_relative == NULL && asset_location_is_remote(source)) {
        config.resolve_relative = asset_resolve_location;
    }
    if (size > config.limits.max_bytes || sizeof(sulfur_x3d_document) > config.limits.max_retained_bytes) {
        diagnostic(out_diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, 0, 0, NULL, NULL, "Document size limit exceeded");
        diagnostic_source(out_diagnostic, source);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_x3d_document *document = calloc(1, sizeof(*document));
    if (document == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&document->references,1);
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
    if (state.status == SULFUR_STATUS_SUCCESS && config.recover_malformed_assets) {
        for (uint32_t i = 0; i < document->info.node_count; ++i) {
            node_record *record = &document->nodes[i];
            sulfur_x3d_node *node = &record->node;
            if (node->use == NULL || node->use_target != SULFUR_X3D_NO_NODE) continue;
            const sulfur_x3d_node *target = scoped_def(document,record->scope,node->use);
            if (target == NULL || strcmp(target->type,node->type) != 0) {
                state.status = SULFUR_STATUS_INVALID_ARGUMENT;
                diagnostic(out_diagnostic,SULFUR_X3D_DIAGNOSTIC_REFERENCE,node->line,node->column,node->type,"USE",
                    "Forward coordinate USE has no matching DEF");
                break;
            }
            node->use_target = target->id;
        }
    }
    if (state.status == SULFUR_STATUS_SUCCESS) {
        document->info.retained_bytes = document->retained;
        *out = document;
    } else {
        if (out_diagnostic != NULL && out_diagnostic->kind != SULFUR_X3D_DIAGNOSTIC_NONE) diagnostic_source(out_diagnostic, source);
        sulfur_x3d_document_destroy(document);
    }
    return state.status;
}

struct x3d_document_parse_request {
    const void *data;
    size_t size;
    const char *source;
    const sulfur_x3d_configuration *config;
    sulfur_x3d_document_diagnostic *diagnostic;
};

static sulfur_status create_cached_document(void *user, void **object, size_t *bytes)
{
    const struct x3d_document_parse_request *request = user;
    sulfur_x3d_document *document;
    const sulfur_status status = parse_document(request->data, request->size, request->source, request->config,
        request->diagnostic, &document);
    if (status == SULFUR_STATUS_SUCCESS) {
        *object = document;
        *bytes = document->info.retained_bytes;
    }
    return status;
}

static sulfur_status retain_cached_document(const void *object, void **reference)
{
    *reference = x3d_document_retain(object);
    return SULFUR_STATUS_SUCCESS;
}

static void release_cached_document(void *object)
{
    sulfur_x3d_document_destroy(object);
}

static sulfur_status load_document(const sulfur_asset_resource *resource, const void *data, size_t size,
    const char *source, const sulfur_x3d_configuration *requested, sulfur_x3d_document_diagnostic *out_diagnostic,
    sulfur_x3d_document **out)
{
    if (resource == NULL || data == NULL || out == NULL ||
        (requested != NULL && (requested->resolve != NULL ||
            (requested->resolve_relative != NULL && requested->resolve_relative != asset_resolve_location) ||
            requested->resolve_user != NULL || requested->cancelled != NULL || requested->cancel_user != NULL))) {
        return parse_document(data, size, source, requested, out_diagnostic, out);
    }
    const sulfur_x3d_configuration config = effective_config(requested);
    const sulfur_x3d_document_limits *limits = &config.limits;
    const sulfur_x3d_composition_limits *composition = &config.composition;
    char variant[440];
    const int length = snprintf(variant, sizeof(variant),
        "x3d:%zu:%zu:%zu:%zu:%u:%u:%zu:%zu:%zu:%u:%u:%u:%u:%u:%u:%zu:%zu:%zu:%u:%d%d%d%d%d%d%d%d",
        limits->max_bytes, limits->max_parser_bytes, limits->max_parser_allocations, limits->max_retained_bytes,
        limits->max_depth, limits->max_nodes, limits->max_attributes, limits->max_attribute_bytes,
        limits->max_field_values, composition->max_inline_depth, composition->max_documents,
        composition->max_requests, composition->max_nodes, composition->max_definitions, composition->max_occurrences,
        composition->max_transfer_bytes, composition->max_image_bytes, composition->max_geometry_bytes,
        composition->max_duration_ms, config.skip_invalid_polygon_faces, config.skip_invalid_interpolators,
        config.recover_malformed_assets, config.suppress_headlight, config.enable_scripts,
        config.allow_nonplanar_polygons, config.frame_default_viewpoint, config.resolve_relative != NULL);
    if (length < 0 || (size_t)length >= sizeof(variant)) {
        return parse_document(data, size, source, requested, out_diagnostic, out);
    }
    if (out_diagnostic != NULL) {
        *out_diagnostic = (sulfur_x3d_document_diagnostic){0};
    }
    struct x3d_document_parse_request request = {data, size, source, &config, out_diagnostic};
    const asset_cache_derivation derivation = {.create = create_cached_document, .retain = retain_cached_document,
        .release = release_cached_document};
    void *object = NULL;
    const sulfur_status status = asset_cache_derive(resource, variant, &derivation, &request, &object);
    *out = object;
    return status;
}

sulfur_status sulfur_x3d_document_load_memory(const void *data, size_t size, const char *source,
    const sulfur_x3d_configuration *requested, sulfur_x3d_document_diagnostic *out_diagnostic, sulfur_x3d_document **out)
{
    return load_document(asset_cache_document_source(data, size), data, size, source, requested, out_diagnostic, out);
}

sulfur_status sulfur_x3d_document_load_file(const char *path, const sulfur_x3d_configuration *requested,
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
    sulfur_x3d_configuration config = effective_config(requested);
    const asset_deadline deadline = asset_deadline_start(config.composition.max_duration_ms,
        config.cancelled, config.cancel_user);
    sulfur_asset_resource resource;
    sulfur_asset_location location;
    sulfur_status status = asset_load_location(path, config.limits.max_bytes, &deadline, &resource, &location);
    if (status == SULFUR_STATUS_SUCCESS) {
        const char *source = location.effective;
        char *canonical = source != NULL && !asset_location_is_uri(source) ? realpath(source, NULL) : NULL;
        if (config.resolve == NULL && config.resolve_relative == NULL && source != NULL) {
            config.resolve_relative = asset_resolve_location;
        }
        status = load_document(&resource, resource.data, resource.size,
            canonical != NULL ? canonical : source, &config, out_diagnostic, out);
        free(canonical);
    } else {
        diagnostic(out_diagnostic, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
            SULFUR_X3D_DIAGNOSTIC_IO, 0, 0, NULL, NULL,
            location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status));
        diagnostic_source(out_diagnostic, location.failure_url[0] != '\0' ? location.failure_url : path);
    }
    sulfur_asset_resource_release(&resource);
    return status;
}

const sulfur_x3d_information *sulfur_x3d_get_information(const sulfur_x3d_document *document)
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

const sulfur_x3d_configuration *sulfur_x3d_get_configuration(const sulfur_x3d_document *document)
{
    return document != NULL ? &document->config : NULL;
}

sulfur_status x3d_document_resolve_reference(const sulfur_x3d_document *document,uint32_t id,const char *reference,
    size_t max_bytes,sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    if (document == NULL || reference == NULL || max_bytes == 0 || resource == NULL || location == NULL)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_x3d_configuration *config = &document->config;
    return asset_resolve(x3d_document_node_source(document,id),reference,max_bytes,true,
        config->resolve_relative,config->resolve,config->resolve_user,resource,location,NULL);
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
    if (node->use_target != SULFUR_X3D_NO_NODE) {
        node = sulfur_x3d_get_node(document, node->use_target);
    }
    for (size_t i = node->first_field; i < node->first_field + node->field_count; ++i) {
        const sulfur_x3d_field *field = &document->fields[i];
        if (field->type != SULFUR_X3D_MFSTRING || !is_url_field(field->name)) {
            continue;
        }
        if (url_index < field->count) {
            const char *source = x3d_document_url_source(document, node->id, field->name, NULL);
            const sulfur_x3d_configuration *config = &document->config;
            return asset_resolve(source,field->value.strings[url_index],max_bytes,true,
                config->resolve_relative,config->resolve,config->resolve_user,resource,location,NULL);
        }
        url_index -= field->count;
    }
    return SULFUR_STATUS_INVALID_RANGE;
}

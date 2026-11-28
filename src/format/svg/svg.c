#define _GNU_SOURCE

#include <sulfur/format/svg.h>

#include <expat.h>

#include <inttypes.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct svg_xml_attribute {
    char *name;
    char *value;
    struct svg_xml_attribute *next;
} svg_xml_attribute;

typedef struct sulfur_svg_node {
    char *name;
    char *text;
    size_t text_length;
    size_t text_capacity;
    svg_xml_attribute *attributes;
    struct sulfur_svg_node *parent;
    struct sulfur_svg_node *children;
    struct sulfur_svg_node *last_child;
    struct sulfur_svg_node *next;
} svg_xml_node;

typedef struct svg_xml_state {
    XML_Parser parser;
    svg_xml_node *root;
    svg_xml_node *current;
    size_t retained_bytes;
    size_t element_count;
    size_t identifier_count;
    size_t depth;
    sulfur_status status;
    const sulfur_svg_config *config;
} svg_xml_state;

struct sulfur_svg {
    svg_xml_node *document;
    svg_xml_node **id_index;
    size_t id_index_capacity;
    sulfur_svg_config config;
    sulfur_svg_info info;
    char *stylesheet;
};

static void svg_xml_destroy(svg_xml_node *node)
{
    while (node != NULL) {
        svg_xml_node *next = node->next;
        svg_xml_destroy(node->children);
        svg_xml_attribute *attribute = node->attributes;
        while (attribute != NULL) {
            svg_xml_attribute *next_attribute = attribute->next;
            free(attribute->name);
            free(attribute->value);
            free(attribute);
            attribute = next_attribute;
        }
        free(node->name);
        free(node->text);
        free(node);
        node = next;
    }
}

static char *svg_xml_copy(svg_xml_state *state, const char *value, size_t length)
{
    if (length > state->config->max_retained_bytes - state->retained_bytes ||
        length == SIZE_MAX) {
        state->status = SULFUR_STATUS_INVALID_RANGE;
        return NULL;
    }
    char *copy = malloc(length + 1U);
    if (copy == NULL) {
        state->status = SULFUR_STATUS_ALLOCATION_FAILED;
        return NULL;
    }
    memcpy(copy, value, length);
    copy[length] = '\0';
    state->retained_bytes += length;
    return copy;
}

static void svg_xml_abort(svg_xml_state *state)
{
    XML_StopParser(state->parser, XML_FALSE);
}

static void svg_xml_start(void *user_data, const XML_Char *name,
                          const XML_Char **attributes)
{
    svg_xml_state *state = user_data;
    if (state->depth >= state->config->max_xml_depth ||
        state->element_count >= state->config->max_elements) {
        state->status = SULFUR_STATUS_INVALID_RANGE;
        svg_xml_abort(state);
        return;
    }
    if (state->root == NULL &&
        strcmp(name, "svg") != 0 &&
        strcmp(name, "http://www.w3.org/2000/svg|svg") != 0) {
        state->status = SULFUR_STATUS_INVALID_ARGUMENT;
        svg_xml_abort(state);
        return;
    }
    svg_xml_node *node = calloc(1U, sizeof(*node));
    if (node == NULL) {
        state->status = SULFUR_STATUS_ALLOCATION_FAILED;
        svg_xml_abort(state);
        return;
    }
    if (state->root == NULL) {
        state->root = node;
    } else {
        node->parent = state->current;
        if (state->current->last_child != NULL) {
            state->current->last_child->next = node;
        } else {
            state->current->children = node;
        }
        state->current->last_child = node;
    }
    state->current = node;
    state->depth++;
    state->element_count++;
    node->name = svg_xml_copy(state, name, strlen(name));
    if (node->name == NULL) {
        svg_xml_abort(state);
        return;
    }
    size_t count = 0U;
    for (const XML_Char **pair = attributes; *pair != NULL; pair += 2) {
        if (count++ >= state->config->max_attributes_per_element) {
            state->status = SULFUR_STATUS_INVALID_RANGE;
            svg_xml_abort(state);
            return;
        }
        svg_xml_attribute *attribute = calloc(1U, sizeof(*attribute));
        if (attribute == NULL) {
            state->status = SULFUR_STATUS_ALLOCATION_FAILED;
            svg_xml_abort(state);
            return;
        }
        attribute->next = node->attributes;
        node->attributes = attribute;
        attribute->name = svg_xml_copy(state, pair[0], strlen(pair[0]));
        if (attribute->name == NULL) {
            svg_xml_abort(state);
            return;
        }
        attribute->value = svg_xml_copy(state, pair[1], strlen(pair[1]));
        if (attribute->value == NULL) {
            svg_xml_abort(state);
            return;
        }
        if (strcmp(attribute->name, "id") == 0 &&
            ++state->identifier_count > state->config->max_identifiers) {
            state->status = SULFUR_STATUS_INVALID_RANGE;
            svg_xml_abort(state);
            return;
        }
    }
}

static void svg_xml_end(void *user_data, const XML_Char *name)
{
    svg_xml_state *state = user_data;
    (void)name;
    state->current = state->current->parent;
    state->depth--;
}

static void svg_xml_text(void *user_data, const XML_Char *text, int length)
{
    svg_xml_state *state = user_data;
    svg_xml_node *node = state->current;
    if (node == NULL || length <= 0) {
        return;
    }
    size_t count = (size_t)length;
    if (count > state->config->max_retained_bytes - state->retained_bytes ||
        count > SIZE_MAX - node->text_length - 1U) {
        state->status = SULFUR_STATUS_INVALID_RANGE;
        svg_xml_abort(state);
        return;
    }
    size_t needed = node->text_length + count + 1U;
    if (needed > node->text_capacity) {
        size_t capacity = node->text_capacity == 0U ? 64U : node->text_capacity;
        while (capacity < needed) {
            if (capacity > SIZE_MAX / 2U) {
                capacity = needed;
                break;
            }
            capacity *= 2U;
        }
        char *grown = realloc(node->text, capacity);
        if (grown == NULL) {
            state->status = SULFUR_STATUS_ALLOCATION_FAILED;
            svg_xml_abort(state);
            return;
        }
        node->text = grown;
        node->text_capacity = capacity;
    }
    memcpy(node->text + node->text_length, text, count);
    node->text_length += count;
    node->text[node->text_length] = '\0';
    state->retained_bytes += count;
}

static void svg_xml_doctype(void *user_data, const XML_Char *name,
                            const XML_Char *system_id,
                            const XML_Char *public_id, int internal_subset)
{
    svg_xml_state *state = user_data;
    (void)name;
    (void)system_id;
    (void)public_id;
    (void)internal_subset;
    state->status = SULFUR_STATUS_INVALID_ARGUMENT;
    svg_xml_abort(state);
}

static int svg_xml_external(XML_Parser parser, const XML_Char *context,
                            const XML_Char *base, const XML_Char *system_id,
                            const XML_Char *public_id)
{
    (void)parser;
    (void)context;
    (void)base;
    (void)system_id;
    (void)public_id;
    return XML_STATUS_ERROR;
}

static sulfur_status svg_xml_parse(const void *data, size_t byte_count,
                                   const sulfur_svg_config *config,
                                   svg_xml_node **document, size_t *identifier_count)
{
    *document = NULL;
    *identifier_count = 0U;
    svg_xml_state state = {.config = config, .status = SULFUR_STATUS_SUCCESS};
    state.parser = XML_ParserCreateNS(NULL, '|');
    if (state.parser == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    XML_SetUserData(state.parser, &state);
    XML_SetElementHandler(state.parser, svg_xml_start, svg_xml_end);
    XML_SetCharacterDataHandler(state.parser, svg_xml_text);
    XML_SetStartDoctypeDeclHandler(state.parser, svg_xml_doctype);
    XML_SetExternalEntityRefHandler(state.parser, svg_xml_external);
    XML_SetParamEntityParsing(state.parser, XML_PARAM_ENTITY_PARSING_NEVER);
    size_t offset = 0U;
    while (offset < byte_count && state.status == SULFUR_STATUS_SUCCESS) {
        size_t chunk = byte_count - offset;
        if (chunk > 65536U) {
            chunk = 65536U;
        }
        int last = chunk == byte_count - offset;
        if (XML_Parse(state.parser, (const char *)data + offset, (int)chunk,
                      last) != XML_STATUS_OK) {
            if (state.status == SULFUR_STATUS_SUCCESS) {
                state.status = SULFUR_STATUS_INVALID_ARGUMENT;
            }
            fprintf(stderr, "SVG XML error at line %" PRIu64 ", column %" PRIu64 ": %s\n",
                    XML_GetCurrentLineNumber64(state.parser),
                    XML_GetCurrentColumnNumber64(state.parser),
                    XML_ErrorString(XML_GetErrorCode(state.parser)));
        }
        offset += chunk;
    }
    if (state.status == SULFUR_STATUS_SUCCESS) {
        *document = state.root;
        *identifier_count = state.identifier_count;
    } else {
        svg_xml_destroy(state.root);
    }
    XML_ParserFree(state.parser);
    return state.status;
}

static const char *svg_xml_id(const svg_xml_node *node)
{
    for (const svg_xml_attribute *attribute = node->attributes;
         attribute != NULL; attribute = attribute->next) {
        if (strcmp(attribute->name, "id") == 0) {
            return attribute->value;
        }
    }
    return NULL;
}

static size_t svg_xml_id_hash(const char *id)
{
    size_t hash = (size_t)2166136261U;
    for (const unsigned char *character = (const unsigned char *)id;
         *character != '\0'; ++character) {
        hash = (hash ^ *character) * (size_t)16777619U;
    }
    return hash;
}

static void svg_xml_index_nodes(sulfur_svg *svg, svg_xml_node *node)
{
    for (svg_xml_node *current = node; current != NULL;
         current = current->next) {
        const char *id = svg_xml_id(current);
        if (id != NULL) {
            size_t slot = svg_xml_id_hash(id) & (svg->id_index_capacity - 1U);
            while (svg->id_index[slot] != NULL) {
                slot = (slot + 1U) & (svg->id_index_capacity - 1U);
            }
            svg->id_index[slot] = current;
        }
        svg_xml_index_nodes(svg, current->children);
    }
}

static const svg_xml_node *svg_xml_find_id(const sulfur_svg *svg, const char *id)
{
    if (svg->id_index_capacity == 0U) {
        return NULL;
    }
    size_t slot = svg_xml_id_hash(id) & (svg->id_index_capacity - 1U);
    while (svg->id_index[slot] != NULL) {
        if (strcmp(svg_xml_id(svg->id_index[slot]), id) == 0) {
            return svg->id_index[slot];
        }
        slot = (slot + 1U) & (svg->id_index_capacity - 1U);
    }
    return NULL;
}

void sulfur_svg_config_default(sulfur_svg_config *config)
{
    if (config == NULL) {
        return;
    }
    *config = (sulfur_svg_config){
        .max_source_bytes = 16U * 1024U * 1024U,
        .max_retained_bytes = 16U * 1024U * 1024U,
        .max_elements = 100000U,
        .max_identifiers = 100000U,
        .max_xml_depth = 256U,
        .max_attributes_per_element = 128U,
        .max_output_dimension = 16384U,
        .max_output_pixels = 64U * 1024U * 1024U,
        .max_output_bytes = 256U * 1024U * 1024U,
        .dpi = 96.0,
    };
}

static const char *svg_xml_attribute_value(const svg_xml_node *node,
                                            const char *name)
{
    for (const svg_xml_attribute *attribute = node->attributes;
         attribute != NULL; attribute = attribute->next) {
        if (strcmp(attribute->name, name) == 0) {
            return attribute->value;
        }
    }
    return NULL;
}

static bool svg_xml_space(char character)
{
    return character == ' ' || character == '\t' || character == '\r' ||
           character == '\n' || character == '\f';
}

static bool svg_xml_number(const char *text, locale_t numeric_locale,
                            double *value, const char **end)
{
    const char *cursor = text;
    if (*cursor == '+' || *cursor == '-') {
        cursor++;
    }
    size_t digits = 0U;
    while (*cursor >= '0' && *cursor <= '9') {
        digits++;
        cursor++;
    }
    if (*cursor == '.') {
        cursor++;
        while (*cursor >= '0' && *cursor <= '9') {
            digits++;
            cursor++;
        }
    }
    if (digits == 0U) {
        return false;
    }
    if (*cursor == 'e' || *cursor == 'E') {
        cursor++;
        if (*cursor == '+' || *cursor == '-') {
            cursor++;
        }
        const char *exponent = cursor;
        while (*cursor >= '0' && *cursor <= '9') {
            cursor++;
        }
        if (cursor == exponent) {
            return false;
        }
    }
    char *converted_end = NULL;
    *value = strtod_l(text, &converted_end, numeric_locale);
    if (converted_end != cursor || !isfinite(*value)) {
        return false;
    }
    *end = cursor;
    return true;
}

static bool svg_xml_length(const char *text, locale_t numeric_locale,
                           sulfur_svg_length *length)
{
    while (svg_xml_space(*text)) {
        text++;
    }
    const char *end = NULL;
    double value = 0.0;
    if (!svg_xml_number(text, numeric_locale, &value, &end) || value < 0.0) {
        return false;
    }
    while (svg_xml_space(*end)) {
        end++;
    }
    const char *unit_end = end + strlen(end);
    while (unit_end > end && svg_xml_space(unit_end[-1])) {
        unit_end--;
    }
    size_t unit_length = (size_t)(unit_end - end);
    sulfur_svg_unit unit = SULFUR_SVG_UNIT_UNKNOWN;
    if (unit_length == 0U ||
        (unit_length == 2U && strncmp(end, "px", 2U) == 0)) {
        unit = SULFUR_SVG_UNIT_PX;
    } else if (unit_length == 1U && *end == '%') {
        unit = SULFUR_SVG_UNIT_PERCENT;
    } else if (unit_length == 2U && strncmp(end, "em", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_EM;
    } else if (unit_length == 2U && strncmp(end, "ex", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_EX;
    } else if (unit_length == 2U && strncmp(end, "in", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_IN;
    } else if (unit_length == 2U && strncmp(end, "cm", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_CM;
    } else if (unit_length == 2U && strncmp(end, "mm", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_MM;
    } else if (unit_length == 2U && strncmp(end, "pt", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_PT;
    } else if (unit_length == 2U && strncmp(end, "pc", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_PC;
    } else if (unit_length == 2U && strncmp(end, "ch", 2U) == 0) {
        unit = SULFUR_SVG_UNIT_CH;
    } else {
        return false;
    }
    *length = (sulfur_svg_length){.value = value, .unit = unit};
    return true;
}

static bool pixel_length(sulfur_svg_length length, double dpi, double *pixels)
{
    double factor = 0.0;
    switch (length.unit) {
    case SULFUR_SVG_UNIT_PX: factor = 1.0; break;
    case SULFUR_SVG_UNIT_IN: factor = dpi; break;
    case SULFUR_SVG_UNIT_CM: factor = dpi / 2.54; break;
    case SULFUR_SVG_UNIT_MM: factor = dpi / 25.4; break;
    case SULFUR_SVG_UNIT_PT: factor = dpi / 72.0; break;
    case SULFUR_SVG_UNIT_PC: factor = dpi / 6.0; break;
    default: return false;
    }
    *pixels = length.value * factor;
    return isfinite(*pixels) && *pixels > 0.0;
}

static sulfur_status read_info(sulfur_svg *svg)
{
    locale_t numeric_locale = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0);
    if (numeric_locale == (locale_t)0) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const char *width = svg_xml_attribute_value(svg->document, "width");
    const char *height = svg_xml_attribute_value(svg->document, "height");
    const char *viewbox = svg_xml_attribute_value(svg->document, "viewBox");
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (width != NULL) {
        svg->info.has_width = svg_xml_length(width, numeric_locale,
                                             &svg->info.width);
        if (!svg->info.has_width) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (height != NULL) {
        svg->info.has_height = svg_xml_length(height, numeric_locale,
                                              &svg->info.height);
        if (!svg->info.has_height) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (viewbox != NULL) {
        double values[4] = {0};
        const char *cursor = viewbox;
        for (size_t i = 0U; i < 4U; ++i) {
            while (svg_xml_space(*cursor) || *cursor == ',') {
                cursor++;
            }
            const char *end = NULL;
            if (!svg_xml_number(cursor, numeric_locale, &values[i], &end)) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            cursor = end;
        }
        while (svg_xml_space(*cursor)) {
            cursor++;
        }
        if (*cursor != '\0' || values[2] <= 0.0 || values[3] <= 0.0) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            svg->info.has_viewbox = true;
            svg->info.viewbox = (sulfur_svg_rect){
                .x = values[0], .y = values[1],
                .width = values[2], .height = values[3],
            };
        }
    }
    freelocale(numeric_locale);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    svg->info.has_intrinsic_pixels = svg->info.has_width && svg->info.has_height &&
        pixel_length(svg->info.width, svg->config.dpi,
                     &svg->info.intrinsic_pixel_width) &&
        pixel_length(svg->info.height, svg->config.dpi,
                     &svg->info.intrinsic_pixel_height);
    if (svg->info.has_viewbox) {
        svg->info.has_aspect_ratio = true;
        svg->info.aspect_ratio = svg->info.viewbox.width /
                                 svg->info.viewbox.height;
    } else if (svg->info.has_intrinsic_pixels) {
        svg->info.has_aspect_ratio = true;
        svg->info.aspect_ratio = svg->info.intrinsic_pixel_width /
                                 svg->info.intrinsic_pixel_height;
    }
    svg->info.requires_viewport = !svg->info.has_intrinsic_pixels;
    if (svg->info.has_aspect_ratio &&
        (!isfinite(svg->info.aspect_ratio) || svg->info.aspect_ratio <= 0.0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_load_memory_config(const void *data, size_t byte_count,
                                             const sulfur_svg_config *config,
                                             sulfur_svg **svg)
{
    if (svg == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *svg = NULL;
    sulfur_svg_config defaults;
    sulfur_svg_config_default(&defaults);
    sulfur_svg_config effective = defaults;
    if (config != NULL) {
        effective = *config;
        if (effective.max_retained_bytes == 0U) {
            effective.max_retained_bytes = defaults.max_retained_bytes;
        }
        if (effective.max_elements == 0U) {
            effective.max_elements = defaults.max_elements;
        }
        if (effective.max_identifiers == 0U) {
            effective.max_identifiers = defaults.max_identifiers;
        }
        if (effective.max_xml_depth == 0U) {
            effective.max_xml_depth = defaults.max_xml_depth;
        }
        if (effective.max_attributes_per_element == 0U) {
            effective.max_attributes_per_element = defaults.max_attributes_per_element;
        }
    }
    if (data == NULL || byte_count == 0U || effective.max_source_bytes == 0U ||
        effective.max_output_dimension == 0U || effective.max_output_pixels == 0U ||
        effective.max_output_bytes == 0U || !isfinite(effective.dpi) ||
        effective.dpi <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (byte_count > effective.max_source_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    svg_xml_node *document = NULL;
    size_t identifier_count = 0U;
    sulfur_status parse_status = svg_xml_parse(data, byte_count, &effective,
                                               &document, &identifier_count);
    if (parse_status != SULFUR_STATUS_SUCCESS) {
        return parse_status;
    }
    sulfur_svg *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        svg_xml_destroy(document);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->document = document;
    created->config = effective;
    if (identifier_count > 0U) {
        size_t capacity = 2U;
        if (identifier_count > SIZE_MAX / 2U) {
            sulfur_svg_destroy(created);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        while (capacity <= identifier_count * 2U) {
            if (capacity > SIZE_MAX / 2U) {
                sulfur_svg_destroy(created);
                return SULFUR_STATUS_INVALID_RANGE;
            }
            capacity *= 2U;
        }
        created->id_index = calloc(capacity, sizeof(*created->id_index));
        if (created->id_index == NULL) {
            sulfur_svg_destroy(created);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        created->id_index_capacity = capacity;
        svg_xml_index_nodes(created, created->document);
    }
    sulfur_status info_status = read_info(created);
    if (info_status != SULFUR_STATUS_SUCCESS) {
        sulfur_svg_destroy(created);
        return info_status;
    }
    *svg = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_load_memory(const void *data, size_t byte_count,
                                      sulfur_svg **svg)
{
    return sulfur_svg_load_memory_config(data, byte_count, NULL, svg);
}

sulfur_status sulfur_svg_load_string(const char *markup, sulfur_svg **svg)
{
    if (markup == NULL) {
        if (svg != NULL) {
            *svg = NULL;
        }
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_svg_load_memory(markup, strlen(markup), svg);
}

sulfur_status sulfur_svg_load_file_config(const char *path,
                                           const sulfur_svg_config *config,
                                           sulfur_svg **svg)
{
    if (path == NULL || svg == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *svg = NULL;
    sulfur_svg_config effective;
    sulfur_svg_config_default(&effective);
    if (config != NULL) {
        effective = *config;
    }
    if (effective.max_source_bytes == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    uint8_t *data = NULL;
    size_t used = 0U;
    size_t capacity = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (;;) {
        if (used == capacity) {
            size_t next = capacity == 0U ? 8192U : capacity * 2U;
            if (next < capacity || next > effective.max_source_bytes) {
                next = effective.max_source_bytes;
            }
            if (next == capacity) {
                int extra = fgetc(file);
                if (extra != EOF) {
                    status = SULFUR_STATUS_INVALID_RANGE;
                } else if (ferror(file)) {
                    status = SULFUR_STATUS_INITIALIZATION_FAILED;
                }
                break;
            }
            uint8_t *grown = realloc(data, next);
            if (grown == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
                break;
            }
            data = grown;
            capacity = next;
        }
        size_t count = fread(data + used, 1U, capacity - used, file);
        used += count;
        if (count == 0U) {
            if (ferror(file)) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
            break;
        }
    }
    if (fclose(file) != 0 && status == SULFUR_STATUS_SUCCESS) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_memory_config(data, used, &effective, svg);
    }
    free(data);
    return status;
}

sulfur_status sulfur_svg_load_file(const char *path, sulfur_svg **svg)
{
    return sulfur_svg_load_file_config(path, NULL, svg);
}

void sulfur_svg_destroy(sulfur_svg *svg)
{
    if (svg == NULL) {
        return;
    }
    free(svg->id_index);
    free(svg->stylesheet);
    svg_xml_destroy(svg->document);
    free(svg);
}

sulfur_status sulfur_svg_get_info(const sulfur_svg *svg, sulfur_svg_info *info)
{
    if (svg == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = svg->info;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_has_element(const sulfur_svg *svg, const char *id,
                                      bool *exists)
{
    if (svg == NULL || exists == NULL || id == NULL || id[0] == '\0') {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *exists = svg_xml_find_id(svg, id) != NULL;
    return SULFUR_STATUS_SUCCESS;
}

static double svg_node_number(const svg_xml_node *node, const char *name,
    locale_t numeric_locale, double fallback)
{
    const char *value = svg_xml_attribute_value(node, name);
    const char *end = NULL;
    double result = 0.0;
    return value != NULL && svg_xml_number(value, numeric_locale, &result, &end)
        ? result : fallback;
}

static sulfur_status svg_node_bounds(const svg_xml_node *node,
    locale_t numeric_locale, sulfur_svg_rect *bounds, bool *has_bounds)
{
    *has_bounds = false;
    const char *separator = strrchr(node->name, '|');
    const char *name = separator == NULL ? node->name : separator + 1;
    if (strcmp(name, "rect") == 0) {
        *bounds = (sulfur_svg_rect){
            svg_node_number(node, "x", numeric_locale, 0.0),
            svg_node_number(node, "y", numeric_locale, 0.0),
            svg_node_number(node, "width", numeric_locale, 0.0),
            svg_node_number(node, "height", numeric_locale, 0.0),
        };
        *has_bounds = bounds->width > 0.0 && bounds->height > 0.0;
    } else if (strcmp(name, "circle") == 0 || strcmp(name, "ellipse") == 0) {
        double cx = svg_node_number(node, "cx", numeric_locale, 0.0);
        double cy = svg_node_number(node, "cy", numeric_locale, 0.0);
        double rx = svg_node_number(node,
            strcmp(name, "circle") == 0 ? "r" : "rx", numeric_locale, 0.0);
        double ry = strcmp(name, "circle") == 0 ? rx
            : svg_node_number(node, "ry", numeric_locale, 0.0);
        *bounds = (sulfur_svg_rect){cx - rx, cy - ry, rx * 2.0, ry * 2.0};
        *has_bounds = rx > 0.0 && ry > 0.0;
    } else if (strcmp(name, "line") == 0) {
        double x1 = svg_node_number(node, "x1", numeric_locale, 0.0);
        double y1 = svg_node_number(node, "y1", numeric_locale, 0.0);
        double x2 = svg_node_number(node, "x2", numeric_locale, 0.0);
        double y2 = svg_node_number(node, "y2", numeric_locale, 0.0);
        *bounds = (sulfur_svg_rect){fmin(x1, x2), fmin(y1, y2),
            fabs(x2 - x1), fabs(y2 - y1)};
        *has_bounds = true;
    }
    if (strcmp(name, "defs") == 0 || strcmp(name, "symbol") == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    for (const svg_xml_node *child = node->children; child != NULL;
         child = child->next) {
        sulfur_svg_rect child_bounds = {0};
        bool child_has_bounds = false;
        sulfur_status status = svg_node_bounds(child, numeric_locale,
            &child_bounds, &child_has_bounds);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (child_has_bounds) {
            if (!*has_bounds) {
                *bounds = child_bounds;
                *has_bounds = true;
            } else {
                double right = fmax(bounds->x + bounds->width,
                    child_bounds.x + child_bounds.width);
                double bottom = fmax(bounds->y + bounds->height,
                    child_bounds.y + child_bounds.height);
                bounds->x = fmin(bounds->x, child_bounds.x);
                bounds->y = fmin(bounds->y, child_bounds.y);
                bounds->width = right - bounds->x;
                bounds->height = bottom - bounds->y;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_get_bounds(const sulfur_svg *svg, const char *id,
    sulfur_svg_element_mode mode, uint32_t viewport_width,
    uint32_t viewport_height, sulfur_svg_rect *bounds)
{
    if (svg == NULL || bounds == NULL ||
        (mode != SULFUR_SVG_ELEMENT_ISOLATED && mode != SULFUR_SVG_ELEMENT_LAYER) ||
        (id != NULL && (id[0] == '\0' || svg_xml_find_id(svg, id) == NULL)) ||
        (mode == SULFUR_SVG_ELEMENT_LAYER &&
         (viewport_width == 0U || viewport_height == 0U))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const svg_xml_node *node = id == NULL ? svg->document
        : svg_xml_find_id(svg, id);
    locale_t numeric_locale = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0);
    if (numeric_locale == (locale_t)0) return SULFUR_STATUS_ALLOCATION_FAILED;
    bool has_bounds = false;
    sulfur_status status = svg_node_bounds(node, numeric_locale, bounds,
        &has_bounds);
    freelocale(numeric_locale);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (!has_bounds) return SULFUR_STATUS_INVALID_RANGE;
    if (mode == SULFUR_SVG_ELEMENT_LAYER && svg->info.has_viewbox) {
        double scale_x = (double)viewport_width / svg->info.viewbox.width;
        double scale_y = (double)viewport_height / svg->info.viewbox.height;
        double scale = fmin(scale_x, scale_y);
        double offset_x = ((double)viewport_width - svg->info.viewbox.width * scale) * 0.5;
        double offset_y = ((double)viewport_height - svg->info.viewbox.height * scale) * 0.5;
        bounds->x = offset_x + (bounds->x - svg->info.viewbox.x) * scale;
        bounds->y = offset_y + (bounds->y - svg->info.viewbox.y) * scale;
        bounds->width *= scale;
        bounds->height *= scale;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status svg_hit_node(const svg_xml_node *node,
    locale_t numeric_locale, double x, double y, double opacity, bool *inside)
{
    const char *separator = strrchr(node->name, '|');
    const char *name = separator == NULL ? node->name : separator + 1;
    const char *display = svg_xml_attribute_value(node, "display");
    if (display != NULL && strcmp(display, "none") == 0) return SULFUR_STATUS_SUCCESS;
    const char *fill = svg_xml_attribute_value(node, "fill");
    if (fill != NULL && (strcmp(fill, "none") == 0 ||
        strcmp(fill, "transparent") == 0)) opacity = 0.0;
    opacity *= svg_node_number(node, "opacity", numeric_locale, 1.0);
    opacity *= svg_node_number(node, "fill-opacity", numeric_locale, 1.0);
    if (strcmp(name, "rect") == 0) {
        double left = svg_node_number(node, "x", numeric_locale, 0.0);
        double top = svg_node_number(node, "y", numeric_locale, 0.0);
        double width = svg_node_number(node, "width", numeric_locale, 0.0);
        double height = svg_node_number(node, "height", numeric_locale, 0.0);
        *inside |= opacity > 0.0 && x >= left && x < left + width &&
            y >= top && y < top + height;
    } else if (strcmp(name, "circle") == 0 || strcmp(name, "ellipse") == 0) {
        double cx = svg_node_number(node, "cx", numeric_locale, 0.0);
        double cy = svg_node_number(node, "cy", numeric_locale, 0.0);
        double rx = svg_node_number(node,
            strcmp(name, "circle") == 0 ? "r" : "rx", numeric_locale, 0.0);
        double ry = strcmp(name, "circle") == 0 ? rx
            : svg_node_number(node, "ry", numeric_locale, 0.0);
        if (opacity > 0.0 && rx > 0.0 && ry > 0.0) {
            double dx = (x - cx) / rx;
            double dy = (y - cy) / ry;
            *inside |= dx * dx + dy * dy <= 1.0;
        }
    } else if (strcmp(name, "defs") == 0 || strcmp(name, "symbol") == 0 ||
        strcmp(name, "mask") == 0 || strcmp(name, "clipPath") == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    for (const svg_xml_node *child = node->children; child != NULL;
         child = child->next) {
        sulfur_status status = svg_hit_node(child, numeric_locale, x, y,
            opacity, inside);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_hit_test(const sulfur_svg *svg,
    const char *element_id, double viewport_width, double viewport_height,
    double x, double y, uint8_t alpha_threshold, bool *inside)
{
    if (svg == NULL || inside == NULL || !isfinite(viewport_width) ||
        !isfinite(viewport_height) || !isfinite(x) || !isfinite(y) ||
        viewport_width <= 0.0 || viewport_height <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *inside = false;
    const svg_xml_node *node = element_id == NULL ? svg->document
        : svg_xml_find_id(svg, element_id);
    if (node == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (alpha_threshold == 255U) return SULFUR_STATUS_SUCCESS;
    if (svg->info.has_viewbox) {
        double scale = fmin(viewport_width / svg->info.viewbox.width,
            viewport_height / svg->info.viewbox.height);
        x = (x - (viewport_width - svg->info.viewbox.width * scale) * 0.5)
            / scale + svg->info.viewbox.x;
        y = (y - (viewport_height - svg->info.viewbox.height * scale) * 0.5)
            / scale + svg->info.viewbox.y;
    }
    locale_t numeric_locale = newlocale(LC_NUMERIC_MASK, "C", (locale_t)0);
    if (numeric_locale == (locale_t)0) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = svg_hit_node(node, numeric_locale, x, y,
        1.0, inside);
    freelocale(numeric_locale);
    return status;
}

sulfur_status sulfur_svg_set_stylesheet(sulfur_svg *svg, const void *css,
                                         size_t byte_count)
{
    if (svg == NULL || css == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (byte_count > svg->config.max_source_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    char *copy = malloc(byte_count + 1U);
    if (copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    memcpy(copy, css, byte_count);
    copy[byte_count] = '\0';
    free(svg->stylesheet);
    svg->stylesheet = copy;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_svg_validate_output(const sulfur_svg *svg,
                                          uint32_t width, uint32_t height)
{
    if (svg == NULL || width == 0U || height == 0U)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    uint64_t pixels = (uint64_t)width * height;
    if (width > svg->config.max_output_dimension ||
        height > svg->config.max_output_dimension ||
        pixels > svg->config.max_output_pixels ||
        pixels > SIZE_MAX / 4U ||
        pixels * 4U > svg->config.max_output_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_svg_node *sulfur_svg_root(const sulfur_svg *svg)
{
    return svg == NULL ? NULL : svg->document;
}

const sulfur_svg_node *sulfur_svg_node_children(const sulfur_svg_node *node)
{
    return node == NULL ? NULL : node->children;
}

const sulfur_svg_node *sulfur_svg_node_next(const sulfur_svg_node *node)
{
    return node == NULL ? NULL : node->next;
}

const sulfur_svg_node *sulfur_svg_find_element(const sulfur_svg *svg,
                                               const char *id)
{
    return svg == NULL || id == NULL ? NULL : svg_xml_find_id(svg, id);
}

const char *sulfur_svg_node_name(const sulfur_svg_node *node)
{
    if (node == NULL) return NULL;
    const char *separator = strrchr(node->name, '|');
    return separator == NULL ? node->name : separator + 1;
}

const char *sulfur_svg_node_attribute(const sulfur_svg_node *node,
                                      const char *name)
{
    return node == NULL || name == NULL ? NULL : svg_xml_attribute_value(node, name);
}

const char *sulfur_svg_node_text(const sulfur_svg_node *node)
{
    return node == NULL ? NULL : node->text;
}

const char *sulfur_svg_stylesheet(const sulfur_svg *svg)
{
    return svg == NULL ? NULL : svg->stylesheet;
}


#define _GNU_SOURCE
#include "../asset_io_internal.h"
#include "../mesh_internal.h"

#include <sulfur/format/obj.h>

#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define OBJ_NONE UINT32_MAX
#define OBJ_MAX_FACE_VERTICES 4096U

typedef struct obj_array {
    void *data;
    size_t count;
    size_t capacity;
} obj_array;

typedef struct obj_name {
    char *text;
    uint32_t material;
    uint32_t image;
    bool library;
} obj_name;

typedef struct obj_key {
    uint32_t position;
    uint32_t texcoord;
    uint32_t normal;
    uint32_t domain;
} obj_key;

typedef struct obj_slot {
    obj_key key;
    uint64_t hash;
    uint32_t index;
    bool occupied;
} obj_slot;

typedef struct obj_position {
    sulfur_vec3f point;
    sulfur_vec4f color;
} obj_position;

typedef struct obj_vertex {
    obj_key key;
    uint32_t generated;
} obj_vertex;

typedef struct obj_normal {
    sulfur_vec3d sum;
    sulfur_vec3d first;
} obj_normal;

typedef enum obj_map_kind {
    OBJ_MAP_DIFFUSE,
    OBJ_MAP_OPACITY,
    OBJ_MAP_AMBIENT,
    OBJ_MAP_SPECULAR,
    OBJ_MAP_SHININESS,
    OBJ_MAP_EMISSIVE,
    OBJ_MAP_BUMP,
    OBJ_MAP_NORMAL,
    OBJ_MAP_ROUGHNESS,
    OBJ_MAP_METALLIC,
    OBJ_MAP_DISPLACEMENT,
    OBJ_MAP_REFLECTION,
    OBJ_MAP_COUNT = OBJ_MAP_REFLECTION + SULFUR_MESH_REFLECTION_COUNT,
} obj_map_kind;

typedef struct obj_material {
    sulfur_mesh_material material;
    const char *file;
    size_t line;
    size_t map_lines[OBJ_MAP_COUNT];
    const char *map_files[OBJ_MAP_COUNT];
    bool defined;
    bool pbr;
    bool metallic_explicit;
    bool emissive_explicit;
} obj_material;

struct sulfur_obj {
    sulfur_mesh_asset mesh;
    obj_array names;
    obj_array libraries;
};

typedef struct obj_parser {
    sulfur_obj *obj;
    sulfur_obj_config config;
    sulfur_obj_diagnostic *diagnostic;
    sulfur_status error;
    size_t bytes;
    size_t peak;
    size_t external_bytes;
    size_t decoded_bytes;
    uint64_t polygon_work;
    uint32_t references;
    uint32_t faces;
    uint32_t smoothing;
    uint32_t material;
    const char *object;
    const char *group;
    const char *file;
    size_t line;
    int root;
    locale_t locale;
    obj_array positions, texcoords, supplied, vertices, indices, sections, materials, images;
    obj_array vertex_table, normal_table, name_table, normals;
    obj_array corners, points, triangles, unified;
    bool has_normals, has_texcoords, has_colors;
} obj_parser;

typedef struct obj_reader {
    const char *data;
    size_t size;
    size_t next;
    size_t line;
    obj_array buffer;
} obj_reader;

static uint64_t obj_time(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
        return 0;
    }
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint64_t)time.tv_nsec;
}

static sulfur_status fail(obj_parser *parser, sulfur_status status, const char *reason)
{
    parser->error = status;
    if (parser->diagnostic != NULL && parser->diagnostic->reason[0] == '\0') {
        sulfur_obj_diagnostic *diagnostic = parser->diagnostic;
        snprintf(diagnostic->file, sizeof(diagnostic->file), "%s", parser->file);
        diagnostic->line = parser->line;
        snprintf(diagnostic->reason, sizeof(diagnostic->reason), "%s", reason);
    }
    return status;
}

void sulfur_obj_config_default(sulfur_obj_config *config)
{
    if (config != NULL) {
        *config = (sulfur_obj_config){
            .max_source_bytes = 64U * 1024U * 1024U,
            .max_external_bytes = 64U * 1024U * 1024U,
            .max_line_bytes = 64U * 1024U,
            .max_retained_bytes = 256U * 1024U * 1024U,
            .max_decoded_bytes = 64U * 1024U * 1024U,
            .max_polygon_work = 128U * 1024U * 1024U,
            .max_positions = 2000000U, .max_normals = 2000000U, .max_texcoords = 2000000U,
            .max_faces = 2000000U, .max_face_vertices = 256U, .max_vertices = 4000000U,
            .max_indices = 12000000U, .max_materials = 4096U, .max_references = 256U,
            .max_image_dimension = 8192U,
            .load_materials = true, .load_textures = true,
        };
    }
}

static bool charge(obj_parser *parser, size_t size)
{
    if (size > parser->config.max_retained_bytes - parser->bytes) {
        return false;
    }
    parser->bytes += size;
    if (parser->bytes > parser->peak) {
        parser->peak = parser->bytes;
    }
    return true;
}

static sulfur_status reserve(obj_parser *parser, obj_array *array, size_t count,
    size_t element, size_t limit)
{
    if (count > limit || count > SIZE_MAX / element) {
        return fail(parser, SULFUR_STATUS_INVALID_RANGE, "element count exceeds configured limit");
    }
    if (count <= array->capacity) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t capacity = array->capacity ? array->capacity : 8U;
    while (capacity < count && capacity <= SIZE_MAX / 2U) {
        capacity *= 2U;
    }
    if (capacity > limit || capacity > SIZE_MAX / element) {
        capacity = count;
    }
    size_t available = parser->config.max_retained_bytes - parser->bytes;
    if ((capacity - array->capacity) * element > available) {
        capacity = count;
    }
    size_t added = (capacity - array->capacity) * element;
    if (!charge(parser, added)) {
        return fail(parser, SULFUR_STATUS_INVALID_RANGE, "asset memory limit exceeded");
    }
    void *data = realloc(array->data, capacity * element);
    if (data == NULL) {
        parser->bytes -= added;
        return fail(parser, SULFUR_STATUS_ALLOCATION_FAILED, "cannot allocate asset data");
    }
    array->data = data;
    array->capacity = capacity;
    return SULFUR_STATUS_SUCCESS;
}

static void discard(obj_parser *parser, obj_array *array, size_t element)
{
    parser->bytes -= array->capacity * element;
    free(array->data);
    *array = (obj_array){0};
}

static uint64_t hash_bytes(const char *text)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (; *text != '\0'; ++text) {
        hash = (hash ^ (unsigned char)*text) * UINT64_C(1099511628211);
    }
    return hash;
}

static size_t name_slot(const obj_parser *parser, const uint32_t *table, size_t capacity,
    const char *text)
{
    const obj_name *names = parser->obj->names.data;
    size_t slot = hash_bytes(text) & (capacity - 1);
    while (table[slot] != 0 && strcmp(names[table[slot] - 1].text, text) != 0) {
        slot = (slot + 1) & (capacity - 1);
    }
    return slot;
}

static sulfur_status intern(obj_parser *parser, const char *text, uint32_t *id)
{
    obj_array *table = &parser->name_table;
    obj_array *names = &parser->obj->names;
    if (table->capacity != 0) {
        size_t slot = name_slot(parser, table->data, table->capacity, text);
        uint32_t found = ((const uint32_t *)table->data)[slot];
        if (found != 0) {
            *id = found - 1;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    if (names->count >= table->capacity / 2) {
        size_t capacity = table->capacity ? table->capacity : 16U;
        if (table->capacity > SIZE_MAX / 2U) {
            return fail(parser, SULFUR_STATUS_INVALID_RANGE, "name table limit exceeded");
        }
        if (table->capacity) {
            capacity *= 2U;
        }
        obj_array replacement = {0};
        sulfur_status status = reserve(parser, &replacement, capacity, sizeof(uint32_t), capacity);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        memset(replacement.data, 0, capacity * sizeof(uint32_t));
        for (size_t i = 0; i < names->count; ++i) {
            size_t slot = name_slot(parser, replacement.data, capacity, ((obj_name *)names->data)[i].text);
            ((uint32_t *)replacement.data)[slot] = (uint32_t)i + 1U;
        }
        discard(parser, table, sizeof(uint32_t));
        *table = replacement;
    }
    sulfur_status status = reserve(parser, names, names->count + 1U, sizeof(obj_name), UINT32_MAX);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t length = strlen(text) + 1U;
    if (!charge(parser, length)) {
        return fail(parser, SULFUR_STATUS_INVALID_RANGE, "asset memory limit exceeded");
    }
    char *copy = malloc(length);
    if (copy == NULL) {
        return fail(parser, SULFUR_STATUS_ALLOCATION_FAILED, "cannot allocate name");
    }
    memcpy(copy, text, length);
    size_t slot = name_slot(parser, table->data, table->capacity, text);
    *id = (uint32_t)names->count++;
    ((obj_name *)names->data)[*id] = (obj_name){copy, OBJ_NONE, OBJ_NONE, false};
    ((uint32_t *)table->data)[slot] = *id + 1U;
    return SULFUR_STATUS_SUCCESS;
}

static uint64_t key_hash(const obj_parser *parser, obj_key key, bool vertex)
{
    uint64_t hash = sulfur_mesh_hash_word(UINT64_C(0x85ebca77c2b2ae63), key.domain);
    if (!vertex) {
        hash = sulfur_mesh_hash_word(hash, key.position);
    } else {
        const obj_position *position = (const obj_position *)parser->positions.data + key.position;
        const float attributes[] = {position->point.x, position->point.y, position->point.z,
            position->color.x, position->color.y, position->color.z, position->color.w};
        for (size_t i = 0; i < sizeof(attributes) / sizeof(attributes[0]); ++i) {
            hash = sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(attributes[i]));
        }
        if (key.texcoord != OBJ_NONE) {
            sulfur_vec2f uv = ((const sulfur_vec2f *)parser->texcoords.data)[key.texcoord];
            hash = sulfur_mesh_hash_word(sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(uv.x)), sulfur_mesh_float_key(uv.y));
        }
        if (key.normal < OBJ_NONE - 1U) {
            sulfur_vec3f normal = ((const sulfur_vec3f *)parser->supplied.data)[key.normal];
            hash = sulfur_mesh_hash_word(sulfur_mesh_hash_word(sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(normal.x)), sulfur_mesh_float_key(normal.y)),
                             sulfur_mesh_float_key(normal.z));
        } else {
            hash = sulfur_mesh_hash_word(hash, key.normal);
        }
    }
    hash ^= hash >> 32;
    return hash * UINT64_C(0xc2b2ae3d27d4eb4f);
}

static bool vec3_equal(sulfur_vec3f a, sulfur_vec3f b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

static bool keys_equal(const obj_parser *parser, obj_key a, obj_key b, bool vertex)
{
    if (a.domain != b.domain) {
        return false;
    }
    if (!vertex) {
        return a.position == b.position;
    }
    if (a.position != b.position) {
        const obj_position *positions = parser->positions.data;
        obj_position x = positions[a.position], y = positions[b.position];
        if (!vec3_equal(x.point, y.point) || x.color.x != y.color.x || x.color.y != y.color.y ||
            x.color.z != y.color.z || x.color.w != y.color.w) {
            return false;
        }
    }
    if (a.texcoord != b.texcoord) {
        if (a.texcoord == OBJ_NONE || b.texcoord == OBJ_NONE) {
            return false;
        }
        const sulfur_vec2f *texcoords = parser->texcoords.data;
        sulfur_vec2f x = texcoords[a.texcoord], y = texcoords[b.texcoord];
        if (x.x != y.x || x.y != y.y) {
            return false;
        }
    }
    if (a.normal != b.normal) {
        if (a.normal >= OBJ_NONE - 1U || b.normal >= OBJ_NONE - 1U) {
            return false;
        }
        const sulfur_vec3f *normals = parser->supplied.data;
        return vec3_equal(normals[a.normal], normals[b.normal]);
    }
    return true;
}

static size_t key_slot(const obj_parser *parser, const obj_slot *slots, size_t capacity,
    obj_key key, uint64_t hash, bool vertex)
{
    size_t slot = (hash ^ (hash >> 32)) & (capacity - 1);
    while (slots[slot].occupied &&
           (slots[slot].hash != hash || !keys_equal(parser, slots[slot].key, key, vertex))) {
        slot = (slot + 1) & (capacity - 1);
    }
    return slot;
}

static sulfur_status lookup(obj_parser *parser, obj_array *table, obj_key key, obj_slot **out,
    uint64_t *hash)
{
    bool vertex = table == &parser->vertex_table;
    *hash = key_hash(parser, key, vertex);
    if (table->capacity != 0) {
        size_t slot = key_slot(parser, table->data, table->capacity, key, *hash, vertex);
        obj_slot *existing = (obj_slot *)table->data + slot;
        if (existing->occupied || table->count < table->capacity / 2U) {
            *out = existing;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    if (table->capacity > SIZE_MAX / 2U) {
        return fail(parser, SULFUR_STATUS_INVALID_RANGE, "vertex lookup limit exceeded");
    }
    size_t capacity = table->capacity ? 2U * table->capacity : 16U;
    obj_array replacement = {.count = table->count};
    sulfur_status status = reserve(parser, &replacement, capacity, sizeof(obj_slot), capacity);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    obj_slot *slots = replacement.data;
    memset(slots, 0, capacity * sizeof(*slots));
    const obj_slot *previous = table->data;
    for (size_t i = 0; i < table->capacity; ++i) {
        if (previous[i].occupied) {
            slots[key_slot(parser, slots, capacity, previous[i].key, previous[i].hash, vertex)] = previous[i];
        }
    }
    discard(parser, table, sizeof(obj_slot));
    *table = replacement;
    *out = slots + key_slot(parser, slots, capacity, key, *hash, vertex);
    return SULFUR_STATUS_SUCCESS;
}

static bool space(char value)
{
    return value == ' ' || value == '\t' || value == '\r' || value == '\v' || value == '\f';
}

static char *trim(char *line)
{
    while (space(*line)) {
        ++line;
    }
    size_t length = strlen(line);
    while (length && space(line[length - 1])) {
        line[--length] = '\0';
    }
    return line;
}

static char *word(char **cursor)
{
    char *begin = *cursor;
    while (space(*begin)) {
        ++begin;
    }
    if (*begin == '\0') {
        *cursor = begin;
        return NULL;
    }
    char *end = begin;
    while (*end != '\0' && !space(*end)) {
        ++end;
    }
    if (*end != '\0') {
        *end++ = '\0';
    }
    *cursor = end;
    return begin;
}

static sulfur_status read_line(obj_parser *parser, obj_reader *reader, char **line)
{
    const size_t limit = parser->config.max_line_bytes;
    *line = NULL;
    if (reader->next == reader->size) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t length = 0;
    parser->line = reader->line + 1;
    bool quote = false;
    bool continued;
    do {
        const char *start = reader->data + reader->next;
        size_t remaining = reader->size - reader->next;
        const char *end = memchr(start, '\n', remaining);
        size_t count = end == NULL ? remaining : (size_t)(end - start);
        reader->next += count + (end != NULL);
        ++reader->line;
        if (count > limit - length || memchr(start, '\0', count) != NULL) {
            return fail(parser, SULFUR_STATUS_INVALID_RANGE, "line too long or contains a NUL byte");
        }
        for (size_t i = 0; i < count; ++i) {
            if (start[i] == '"') {
                quote = !quote;
            } else if (start[i] == '#' && !quote) {
                count = i;
                break;
            }
        }
        while (count && space(start[count - 1])) {
            --count;
        }
        continued = count && start[count - 1] == '\\' && !quote;
        if (continued && reader->next == reader->size) {
            return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "unterminated line continuation");
        }
        sulfur_status status = reserve(parser, &reader->buffer, length + count + 1U, 1, limit + 1U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        char *data = reader->buffer.data;
        memcpy(data + length, start, count);
        length += count;
        if (continued) {
            data[length - 1] = ' ';
        }
    } while (continued);
    char *data = reader->buffer.data;
    data[length] = '\0';
    *line = data;
    return SULFUR_STATUS_SUCCESS;
}

static bool digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool number(const obj_parser *parser, const char *text, float *value)
{
    const char *next = text;
    if (*next == '+' || *next == '-') {
        ++next;
    }
    bool any = false;
    while (digit(*next)) {
        any = true;
        ++next;
    }
    if (*next == '.') {
        ++next;
        while (digit(*next)) {
            any = true;
            ++next;
        }
    }
    if (!any) {
        return false;
    }
    if (*next == 'e' || *next == 'E') {
        ++next;
        if (*next == '+' || *next == '-') {
            ++next;
        }
        if (!digit(*next)) {
            return false;
        }
        while (digit(*next)) {
            ++next;
        }
    }
    if (*next != '\0') {
        return false;
    }
    *value = strtof_l(text, NULL, parser->locale);
    return isfinite(*value);
}

static bool uint_value(const char *text, uint32_t limit, uint32_t *value)
{
    if (!digit(*text)) {
        return false;
    }
    uint32_t total = 0;
    for (; digit(*text); ++text) {
        uint32_t next = (uint32_t)(*text - '0');
        if (next > limit || total > (limit - next) / 10U) {
            return false;
        }
        total = total * 10U + next;
    }
    if (*text != '\0') {
        return false;
    }
    *value = total;
    return true;
}

static bool index_value(const char *text, uint32_t count, uint32_t *value)
{
    bool relative = *text == '-';
    if (*text == '-' || *text == '+') {
        ++text;
    }
    uint32_t absolute;
    if (!uint_value(text, count, &absolute) || absolute == 0U) {
        return false;
    }
    *value = relative ? count - absolute : absolute - 1U;
    return true;
}

static bool unit(float value)
{
    return value >= 0.0f && value <= 1.0f;
}

static sulfur_status parse_vertex(obj_parser *parser, const char *statement, char *cursor)
{
    float values[6] = {0};
    size_t count = 0;
    for (char *token = word(&cursor); token != NULL; token = word(&cursor)) {
        if (count == sizeof(values) / sizeof(values[0]) || !number(parser, token, &values[count])) {
            return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "invalid vertex component");
        }
        ++count;
    }
    if (strcmp(statement, "v") == 0) {
        if ((count != 3 && count != 4 && count != 6) ||
            (count == 6 && (!unit(values[3]) || !unit(values[4]) || !unit(values[5])))) {
            return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "expected XYZ, XYZW, or XYZ with RGB");
        }
        sulfur_status status = reserve(parser, &parser->positions, parser->positions.count + 1,
            sizeof(obj_position), parser->config.max_positions);
        if (status == SULFUR_STATUS_SUCCESS) {
            ((obj_position *)parser->positions.data)[parser->positions.count++] = (obj_position){
                {values[0], values[1], values[2]},
                count == 6 ? (sulfur_vec4f){values[3], values[4], values[5], 1} : (sulfur_vec4f){1, 1, 1, 1},
            };
            parser->has_colors |= count == 6;
        }
        return status;
    }
    if (strcmp(statement, "vt") == 0) {
        if (count < 1 || count > 3) {
            return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "expected one to three texture components");
        }
        sulfur_status status = reserve(parser, &parser->texcoords, parser->texcoords.count + 1,
            sizeof(sulfur_vec2f), parser->config.max_texcoords);
        if (status == SULFUR_STATUS_SUCCESS) {
            ((sulfur_vec2f *)parser->texcoords.data)[parser->texcoords.count++] =
                (sulfur_vec2f){values[0], values[1]};
        }
        return status;
    }
    if (count != 3 || (values[0] == 0.0f && values[1] == 0.0f && values[2] == 0.0f)) {
        return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "expected a nonzero XYZ normal");
    }
    sulfur_status status = reserve(parser, &parser->supplied, parser->supplied.count + 1,
        sizeof(sulfur_vec3f), parser->config.max_normals);
    if (status == SULFUR_STATUS_SUCCESS) {
        ((sulfur_vec3f *)parser->supplied.data)[parser->supplied.count++] =
            (sulfur_vec3f){values[0], values[1], values[2]};
    }
    return status;
}

static bool parse_corner(obj_parser *parser, char *token, sulfur_mesh_topology topology,
    obj_key *key)
{
    *key = (obj_key){.texcoord = OBJ_NONE, .normal = OBJ_NONE};
    char *texture = strchr(token, '/');
    char *normal = NULL;
    if (texture != NULL) {
        *texture++ = '\0';
        normal = strchr(texture, '/');
        if (normal != NULL) {
            *normal++ = '\0';
        }
    }
    return index_value(token, (uint32_t)parser->positions.count, &key->position) &&
        (texture == NULL || (topology != SULFUR_MESH_POINTS &&
            (*texture == '\0' ? normal != NULL :
             index_value(texture, (uint32_t)parser->texcoords.count, &key->texcoord)))) &&
        (normal == NULL || (topology == SULFUR_MESH_TRIANGLES &&
            index_value(normal, (uint32_t)parser->supplied.count, &key->normal)));
}

static sulfur_status generated_normal(obj_parser *parser, obj_key corner,
    sulfur_vec3d area, uint32_t *index)
{
    bool flat = parser->smoothing == 0;
    obj_key key = {.position = flat ? OBJ_NONE : corner.position,
                   .domain = flat ? parser->faces : parser->smoothing};
    obj_slot *slot;
    uint64_t hash;
    sulfur_status status = lookup(parser, &parser->normal_table, key, &slot, &hash);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!slot->occupied) {
        status = reserve(parser, &parser->normals, parser->normals.count + 1, sizeof(obj_normal),
            parser->config.max_indices);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        uint32_t id = (uint32_t)parser->normals.count++;
        ((obj_normal *)parser->normals.data)[id] = (obj_normal){area, area};
        *slot = (obj_slot){key, hash, id, true};
        ++parser->normal_table.count;
    } else if (!flat) {
        obj_normal *normal = (obj_normal *)parser->normals.data + slot->index;
        normal->sum = sulfur_vec3d_add(normal->sum, area);
    }
    *index = slot->index;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status unified_vertex(obj_parser *parser, obj_key key,
    uint32_t generated, uint32_t *index)
{
    obj_slot *slot;
    uint64_t hash;
    sulfur_status status = lookup(parser, &parser->vertex_table, key, &slot, &hash);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!slot->occupied) {
        status = reserve(parser, &parser->vertices, parser->vertices.count + 1, sizeof(obj_vertex),
            parser->config.max_vertices);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        uint32_t id = (uint32_t)parser->vertices.count++;
        ((obj_vertex *)parser->vertices.data)[id] = (obj_vertex){key, generated};
        *slot = (obj_slot){key, hash, id, true};
        ++parser->vertex_table.count;
    }
    *index = slot->index;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status append_section(obj_parser *parser, sulfur_mesh_topology topology, uint32_t count)
{
    sulfur_mesh_section *sections = parser->sections.data;
    const sulfur_mesh_section entry = {
        .object = parser->object, .group = parser->group,
        .geometry = {topology, (uint32_t)parser->indices.count, count}, .material = parser->material,
    };
    if (parser->sections.count != 0U) {
        sulfur_mesh_section *last = &sections[parser->sections.count - 1U];
        if (sulfur_mesh_sections_compatible(last,&entry)) {
            last->index_count += count;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    sulfur_status status = reserve(parser, &parser->sections, parser->sections.count + 1,
        sizeof(sulfur_mesh_section), parser->config.max_indices);
    if (status == SULFUR_STATUS_SUCCESS) {
        sections = parser->sections.data;
        sections[parser->sections.count++] = entry;
    }
    return status;
}

static sulfur_status parse_primitive(obj_parser *parser, sulfur_mesh_topology topology, char *cursor)
{
    bool face = topology == SULFUR_MESH_TRIANGLES;
    size_t limit = face ? parser->config.max_face_vertices : parser->config.max_indices;
    parser->corners.count = 0;
    for (char *token = word(&cursor); token != NULL; token = word(&cursor)) {
        obj_key key;
        if (!parse_corner(parser, token, topology, &key)) {
            return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "invalid or out-of-range vertex index");
        }
        sulfur_status status = reserve(parser, &parser->corners, parser->corners.count + 1,
            sizeof(obj_key), limit);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        ((obj_key *)parser->corners.data)[parser->corners.count++] = key;
        parser->has_texcoords |= key.texcoord != OBJ_NONE;
    }
    uint32_t count = (uint32_t)parser->corners.count;
    if (count < (face ? 3U : topology == SULFUR_MESH_LINES ? 2U : 1U)) {
        return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "too few vertices for primitive");
    }
    uint64_t index_count = face ? ((uint64_t)count - 2U) * 3U :
        topology == SULFUR_MESH_LINES ? ((uint64_t)count - 1U) * 2U : count;
    if (index_count > parser->config.max_indices - parser->indices.count) {
        return fail(parser, SULFUR_STATUS_INVALID_RANGE, "generated index limit exceeded");
    }
    obj_key *corners = parser->corners.data;
    sulfur_vec3d area = {0};
    sulfur_obj_profile *profile = parser->config.profile;
    sulfur_status status;
    if (face) {
        if (parser->faces == parser->config.max_faces) {
            return fail(parser, SULFUR_STATUS_INVALID_RANGE, "face limit exceeded");
        }
        ++parser->faces;
        uint64_t work = sulfur_mesh_polygon_work(count);
        if (work > parser->config.max_polygon_work - parser->polygon_work) {
            return fail(parser, SULFUR_STATUS_INVALID_RANGE, "polygon work limit exceeded");
        }
        parser->polygon_work += work;
        uint64_t start = profile ? obj_time() : 0;
        status = reserve(parser, &parser->points, count, sizeof(sulfur_vec3f), limit);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = reserve(parser, &parser->triangles, (size_t)index_count, sizeof(uint32_t), limit * 3U);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_vec3f *points = parser->points.data;
        for (uint32_t i = 0; i < count; ++i) {
            points[i] = ((const obj_position *)parser->positions.data)[corners[i].position].point;
        }
        size_t scratch = count > 3 ? (size_t)count * 24U + 32U : 0;
        if (!charge(parser, scratch)) {
            return fail(parser, SULFUR_STATUS_INVALID_RANGE, "polygon scratch limit exceeded");
        }
        status = sulfur_polygon_triangulate_3d_f32(points, count, parser->triangles.data, &area);
        parser->bytes -= scratch;
        if (profile != NULL) {
            profile->triangulate_ns += obj_time() - start;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            const char *reason = status == SULFUR_STATUS_ALLOCATION_FAILED ? "cannot allocate polygon scratch" :
                "face is degenerate, nonplanar, or self-intersecting";
            return fail(parser, status, reason);
        }
        parser->has_normals = true;
    }
    status = reserve(parser, &parser->unified, count, sizeof(uint32_t), limit);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = reserve(parser, &parser->indices, parser->indices.count + (size_t)index_count,
            sizeof(uint32_t), parser->config.max_indices);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = append_section(parser, topology, (uint32_t)index_count);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t *unified = parser->unified.data;
    for (uint32_t i = 0; i < count; ++i) {
        obj_key key = corners[i];
        uint32_t generated = OBJ_NONE;
        if (face && (key.normal == OBJ_NONE || parser->smoothing != 0)) {
            uint64_t start = profile ? obj_time() : 0;
            status = generated_normal(parser, key, area, &generated);
            if (profile != NULL) {
                profile->normals_ns += obj_time() - start;
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        if (face && key.normal == OBJ_NONE) {
            key.normal = OBJ_NONE - 1U;
            key.domain = generated + 1U;
        }
        uint64_t start = profile ? obj_time() : 0;
        status = unified_vertex(parser, key, generated, &unified[i]);
        if (profile != NULL) {
            profile->deduplicate_ns += obj_time() - start;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    uint32_t *indices = (uint32_t *)parser->indices.data + parser->indices.count;
    if (face) {
        const uint32_t *triangles = parser->triangles.data;
        for (uint32_t i = 0; i < index_count; ++i) {
            indices[i] = unified[triangles[i]];
        }
    } else if (topology == SULFUR_MESH_LINES) {
        for (uint32_t i = 0U; i+1U < count; ++i) {
            uint32_t segment[2];
            sulfur_mesh_polyline_segment(i,count,segment);
            indices[2U*(size_t)i] = unified[segment[0]];
            indices[2U*(size_t)i+1U] = unified[segment[1]];
        }
    } else {
        memcpy(indices, unified, (size_t)count * sizeof(*indices));
    }
    parser->indices.count += (size_t)index_count;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status normalized_path(obj_parser *parser, const char *base, const char *path,
    uint32_t *id)
{
    if (*path == '\0' || *path == '/' || strchr(path, ':') != NULL || strchr(path, '\\') != NULL) {
        return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "expected a relative asset path");
    }
    const char *slash = base == NULL ? NULL : strrchr(base, '/');
    size_t prefix = slash == NULL ? 0 : (size_t)(slash - base + 1);
    size_t length = strlen(path);
    if (prefix > parser->config.max_line_bytes || length > parser->config.max_line_bytes - prefix) {
        return fail(parser, SULFUR_STATUS_INVALID_RANGE, "asset path too long");
    }
    obj_array buffer = {0};
    sulfur_status status = reserve(parser, &buffer, prefix + length + 1, 1,
        parser->config.max_line_bytes + 1U);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    char *name = buffer.data;
    if (prefix != 0) {
        memcpy(name, base, prefix);
    }
    const asset_path_result normalized = asset_normalize_path(name,path,prefix,true,false);
    if (normalized == ASSET_PATH_VALID) {
        status = intern(parser,name,id);
    } else {
        const char *reason = normalized == ASSET_PATH_ESCAPES_ROOT ? "asset path escapes its root" :
            normalized == ASSET_PATH_EMPTY ? "asset path resolves to its root" : "expected a relative asset path";
        status = fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,reason);
    }
    discard(parser, &buffer, 1);
    return status;
}

static const char *name_at(const obj_parser *parser, uint32_t id)
{
    return ((const obj_name *)parser->obj->names.data)[id].text;
}

static sulfur_status material_id(obj_parser *parser, const char *name, uint32_t *id)
{
    uint32_t name_id;
    sulfur_status status = intern(parser, name, &name_id);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    obj_name *entry = (obj_name *)parser->obj->names.data + name_id;
    if (entry->material == OBJ_NONE) {
        status = reserve(parser, &parser->materials, parser->materials.count + 1, sizeof(obj_material),
            parser->config.max_materials);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        entry->material = (uint32_t)parser->materials.count++;
        const sulfur_mesh_map empty = sulfur_mesh_map_default();
        ((obj_material *)parser->materials.data)[entry->material] = (obj_material){
            .material = {.name = entry->text, .ambient = {.2f, .2f, .2f}, .diffuse = {1, 1, 1},
                         .opacity = 1, .shading = SULFUR_MESH_SHADING_DIFFUSE,
                         .illumination = 1, .diffuse_map = empty,
                         .opacity_map = empty, .bump_map = empty, .ambient_map = empty, .specular_map = empty,
                         .shininess_map = empty, .emissive_map = empty, .normal_map = empty, .displacement_map = empty,
                         .pbr = {.roughness=1.f,.specular_reflectance=.04f,.emissive_intensity=1.f,.occlusion=1.f,
                            .normal_strength=1.f,.alpha_cutoff=.5f,.metallic_map=empty,.roughness_map=empty,
                            .occlusion_map=empty,.emissive_map=empty,.normal_map=empty}},
        };
        obj_material *created = (obj_material *)parser->materials.data + entry->material;
        for (unsigned i = 0U; i < SULFUR_MESH_REFLECTION_COUNT; ++i) created->material.reflection_maps[i] = empty;
    }
    *id = entry->material;
    return SULFUR_STATUS_SUCCESS;
}

static char *path_token(char **cursor, bool remainder)
{
    char *text = trim(*cursor);
    if (*text != '"') {
        if (remainder) {
            *cursor = text + strlen(text);
            return strchr(text, '"') == NULL && *text != '\0' ? text : NULL;
        }
        char *token = word(cursor);
        return token != NULL && strchr(token, '"') == NULL ? token : NULL;
    }
    char *end = strchr(++text, '"');
    if (end == NULL || (end[1] != '\0' && !space(end[1]))) {
        return NULL;
    }
    *end = '\0';
    *cursor = end + 1;
    return *text != '\0' ? text : NULL;
}

static sulfur_mesh_map *obj_material_map(sulfur_mesh_material *material, unsigned kind)
{
    sulfur_mesh_map *maps[] = {&material->diffuse_map,&material->opacity_map,&material->ambient_map,
        &material->specular_map,&material->shininess_map,&material->emissive_map,&material->bump_map,
        &material->normal_map,&material->pbr.roughness_map,&material->pbr.metallic_map,&material->displacement_map};
    return kind < OBJ_MAP_REFLECTION ? maps[kind] : &material->reflection_maps[kind-OBJ_MAP_REFLECTION];
}

static sulfur_status parse_map(obj_parser *parser, char *cursor, obj_material *material, obj_map_kind kind)
{
    sulfur_mesh_map result = sulfur_mesh_map_default();
    result.flip_v = kind != OBJ_MAP_REFLECTION;
    result.enabled = true;
    const bool scalar = kind == OBJ_MAP_OPACITY || kind == OBJ_MAP_SHININESS || kind == OBJ_MAP_BUMP ||
        kind == OBJ_MAP_ROUGHNESS || kind == OBJ_MAP_METALLIC || kind == OBJ_MAP_DISPLACEMENT;
    unsigned slot = kind;
    if (kind == OBJ_MAP_ROUGHNESS || kind == OBJ_MAP_METALLIC) result.channel = SULFUR_MESH_MAP_RED;
    cursor = trim(cursor);
    while (*cursor == '-') {
        char *option = word(&cursor);
        if (strcmp(option, "-o") == 0 || strcmp(option, "-s") == 0) {
            bool scale = option[1] == 's';
            float values[3] = {scale, scale, scale};
            size_t count = 0;
            for (; count < 3; ++count) {
                char *next = trim(cursor);
                char *end = next;
                while (*end != '\0' && !space(*end)) {
                    ++end;
                }
                char saved = *end;
                *end = '\0';
                float value;
                bool valid = number(parser, next, &value);
                *end = saved;
                if (!valid) {
                    break;
                }
                values[count] = value;
                cursor = end;
            }
            if (count == 0) {
                return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "expected texture transform components");
            }
            sulfur_vec2f *target = scale ? &result.scale : &result.offset;
            *target = (sulfur_vec2f){values[0], values[1]};
            if (scale) result.depth_scale = values[2];
            else result.depth_offset = values[2];
        } else if (strcmp(option, "-clamp") == 0 || strcmp(option, "-blendu") == 0 || strcmp(option, "-blendv") == 0) {
            const char *value = word(&cursor);
            if (value == NULL || (strcmp(value, "on") != 0 && strcmp(value, "off") != 0)) {
                return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "expected texture option on or off");
            }
            const bool enabled = strcmp(value,"on") == 0;
            if (option[1] == 'c') {
                result.clamp = enabled;
            } else {
                const unsigned flag = option[6] == 'u' ? SULFUR_MESH_MAP_NEAREST_U : SULFUR_MESH_MAP_NEAREST_V;
                result.options = enabled ? result.options & ~flag : result.options | flag;
            }
        } else if (strcmp(option, "-imfchan") == 0) {
            const char *value = word(&cursor);
            const char *channels = "lrgbm";
            const char *channel = value != NULL && value[0] != '\0' && value[1] == '\0'
                ? strchr(channels, value[0]) : NULL;
            if (channel == NULL) {
                return fail(parser, SULFUR_STATUS_UNSUPPORTED, "unsupported texture channel");
            }
            if (!scalar) return fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"-imfchan requires a scalar texture");
            result.channel = (sulfur_mesh_map_channel)(channel - channels);
        } else if (strcmp(option, "-bm") == 0) {
            const char *value = word(&cursor);
            if ((kind != OBJ_MAP_BUMP && kind != OBJ_MAP_NORMAL && kind != OBJ_MAP_DISPLACEMENT) ||
                value == NULL || !number(parser,value,&result.strength) ||
                fabsf(result.strength) > 1e6f || (kind == OBJ_MAP_NORMAL && result.strength < 0.f)) {
                return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "invalid bump or normal multiplier");
            }
            result.options |= SULFUR_MESH_MAP_STRENGTH;
        } else if (strcmp(option,"-mm") == 0) {
            const char *base = word(&cursor), *gain = word(&cursor);
            if (kind == OBJ_MAP_NORMAL || base == NULL || gain == NULL || !number(parser,base,&result.value_base) ||
                !number(parser,gain,&result.value_gain) || fabsf(result.value_base) > 1e6f || fabsf(result.value_gain) > 1e6f) {
                return fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"invalid texture base and gain");
            }
            result.options |= SULFUR_MESH_MAP_VALUE_RANGE;
        } else if (strcmp(option,"-texres") == 0) {
            const char *value = word(&cursor);
            if (value == NULL || !uint_value(value,UINT32_MAX,&result.requested_resolution) || result.requested_resolution == 0U) {
                return fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"invalid requested texture resolution");
            }
            result.options |= SULFUR_MESH_MAP_REQUEST_RESOLUTION;
        } else if (strcmp(option,"-type") == 0) {
            const char *value = word(&cursor);
            if (kind != OBJ_MAP_REFLECTION || value == NULL) {
                return fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"-type requires a reflection map type");
            }
            static const char *const names[] = {"sphere","cube_right","cube_left","cube_top","cube_bottom","cube_front","cube_back"};
            unsigned i = 0U;
            while (i < SULFUR_MESH_REFLECTION_COUNT && strcmp(value,names[i]) != 0) ++i;
            if (i == SULFUR_MESH_REFLECTION_COUNT) return fail(parser,SULFUR_STATUS_UNSUPPORTED,"unsupported reflection map type");
            slot = OBJ_MAP_REFLECTION + i;
        } else {
            return fail(parser, SULFUR_STATUS_UNSUPPORTED, "unsupported texture map option");
        }
        cursor = trim(cursor);
    }
    const char *path = path_token(&cursor, true);
    if (path == NULL || *trim(cursor) != '\0') {
        return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "invalid texture path");
    }
    uint32_t id;
    sulfur_status status = normalized_path(parser, parser->file, path, &id);
    if (status == SULFUR_STATUS_SUCCESS) {
        result.path = name_at(parser, id);
        *obj_material_map(&material->material,slot) = result;
        material->map_lines[slot] = parser->line;
        material->map_files[slot] = parser->file;
    }
    return status;
}

static sulfur_status parse_mtl_line(obj_parser *parser, char *line, uint32_t *current)
{
    const char *statement = word(&line);
    if (statement == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(statement, "newmtl") == 0) {
        const char *name = trim(line);
        if (*name == '\0') {
            return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "material name is missing");
        }
        sulfur_status status = material_id(parser, name, current);
        if (status == SULFUR_STATUS_SUCCESS) {
            obj_material *entry = (obj_material *)parser->materials.data + *current;
            if (entry->defined) {
                return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "duplicate material definition");
            }
            entry->defined = true;
            entry->line = parser->line;
            entry->file = parser->file;
        }
        return status;
    }
    bool color = strcmp(statement, "Ka") == 0 || strcmp(statement, "Kd") == 0 ||
        strcmp(statement, "Ks") == 0 || strcmp(statement, "Ke") == 0;
    static const struct {const char *statement; obj_map_kind kind;} entries[] = {
        {"map_Kd",OBJ_MAP_DIFFUSE},{"map_d",OBJ_MAP_OPACITY},{"map_Ka",OBJ_MAP_AMBIENT},
        {"map_Ks",OBJ_MAP_SPECULAR},{"map_Ns",OBJ_MAP_SHININESS},{"map_Ke",OBJ_MAP_EMISSIVE},
        {"bump",OBJ_MAP_BUMP},{"map_Bump",OBJ_MAP_BUMP},{"map_bump",OBJ_MAP_BUMP},{"norm",OBJ_MAP_NORMAL},
        {"map_Pr",OBJ_MAP_ROUGHNESS},{"map_Pm",OBJ_MAP_METALLIC},{"disp",OBJ_MAP_DISPLACEMENT},{"refl",OBJ_MAP_REFLECTION},
    };
    size_t entry_index = 0U;
    while (entry_index < sizeof(entries)/sizeof(entries[0]) && strcmp(statement,entries[entry_index].statement) != 0) ++entry_index;
    const bool map = entry_index < sizeof(entries)/sizeof(entries[0]);
    const bool roughness = strcmp(statement,"Pr") == 0;
    const bool metallic = strcmp(statement,"Pm") == 0;
    bool opacity = strcmp(statement, "d") == 0 || strcmp(statement, "Tr") == 0;
    bool shininess = strcmp(statement, "Ns") == 0;
    bool illumination = strcmp(statement, "illum") == 0;
    if (!color && !map && !opacity && !shininess && !illumination && !roughness && !metallic) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (*current == OBJ_NONE) {
        return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "material property precedes newmtl");
    }
    obj_material *entry = (obj_material *)parser->materials.data + *current;
    sulfur_mesh_material *material = &entry->material;
    if (map) {
        const obj_map_kind kind = entries[entry_index].kind;
        const sulfur_status status = parse_map(parser,line,entry,kind);
        if (status == SULFUR_STATUS_SUCCESS) {
            if (kind == OBJ_MAP_METALLIC || kind == OBJ_MAP_ROUGHNESS) entry->pbr = true;
            if (kind == OBJ_MAP_METALLIC && !entry->metallic_explicit) material->pbr.metallic = 1.f;
            if (kind == OBJ_MAP_EMISSIVE && !entry->emissive_explicit) material->emissive = (sulfur_vec3f){1,1,1};
        }
        return status;
    }
    if (illumination) {
        const char *value = word(&line);
        if (value == NULL || !uint_value(value, UINT32_MAX, &material->illumination) || word(&line) != NULL) {
            return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "invalid illumination model");
        }
        material->shading = material->illumination == 0 ? SULFUR_MESH_SHADING_UNLIT :
            material->illumination == 1 ? SULFUR_MESH_SHADING_DIFFUSE : SULFUR_MESH_SHADING_SPECULAR;
        return SULFUR_STATUS_SUCCESS;
    }
    float values[3];
    size_t count = color ? 3 : 1;
    for (size_t i = 0; i < count; ++i) {
        const char *value = word(&line);
        if (value == NULL || !number(parser, value, values + i) || values[i] < 0.f ||
            ((opacity || metallic || roughness) && values[i] > 1.f)) {
            return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "invalid material number");
        }
    }
    if (word(&line) != NULL) {
        return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "extra material components");
    }
    if (color) {
        sulfur_vec3f value = {values[0], values[1], values[2]};
        sulfur_vec3f *target = statement[1] == 'a' ? &material->ambient :
            statement[1] == 'd' ? &material->diffuse :
            statement[1] == 's' ? &material->specular : &material->emissive;
        *target = value;
        if (statement[1] == 'e') entry->emissive_explicit = true;
    } else if (metallic) {
        entry->pbr = true;
        entry->metallic_explicit = true;
        material->pbr.metallic = values[0];
    } else if (roughness) {
        entry->pbr = true;
        material->pbr.roughness = values[0];
    } else if (shininess) {
        material->shininess = values[0];
    } else {
        material->opacity = statement[0] == 'T' ? 1.f - values[0] : values[0];
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_file(obj_parser *parser, int fd, size_t limit, sulfur_obj_resource *resource)
{
    const size_t available = parser->config.max_retained_bytes - parser->bytes;
    if (limit > available) limit = available;
    void *data;
    size_t size;
    const asset_read_error result = asset_read_file(fd,limit,true,&data,&size);
    switch (result) {
    case ASSET_READ_OK:
        *resource = (sulfur_obj_resource){data,size,asset_release_buffer,NULL};
        return SULFUR_STATUS_SUCCESS;
    case ASSET_READ_OPEN:
        return fail(parser,SULFUR_STATUS_TRANSFER_FAILED,"cannot open asset file");
    case ASSET_READ_REGULAR:
        return fail(parser,SULFUR_STATUS_TRANSFER_FAILED,"expected a regular asset file");
    case ASSET_READ_LIMIT:
        return fail(parser,SULFUR_STATUS_INVALID_RANGE,"asset file exceeds byte limit");
    case ASSET_READ_ALLOCATE:
        return fail(parser,SULFUR_STATUS_ALLOCATION_FAILED,"cannot allocate file buffer");
    default:
        return fail(parser,SULFUR_STATUS_TRANSFER_FAILED,"asset changed or could not be read");
    }
}

static sulfur_status resolve(obj_parser *parser, const char *path, sulfur_obj_resource *resource)
{
    if (parser->references == parser->config.max_references) {
        return fail(parser, SULFUR_STATUS_INVALID_RANGE, "referenced asset count limit exceeded");
    }
    ++parser->references;
    size_t limit = parser->config.max_external_bytes - parser->external_bytes;
    size_t available = parser->config.max_retained_bytes - parser->bytes;
    if (limit > available) {
        limit = available;
    }
    if (limit > parser->config.max_source_bytes) {
        limit = parser->config.max_source_bytes;
    }
    sulfur_obj_profile *profile = parser->config.profile;
    uint64_t start = profile ? obj_time() : 0;
    sulfur_status status;
    if (parser->config.resolve != NULL) {
        status = parser->config.resolve(path, limit, parser->config.resolve_user, resource);
    } else {
        obj_array copy = {0};
        size_t length = strlen(path) + 1;
        status = reserve(parser, &copy, length, 1, length);
        if (status == SULFUR_STATUS_SUCCESS) {
            memcpy(copy.data, path, length);
            int fd = open_asset(parser->root, copy.data);
            status = read_file(parser, fd, limit, resource);
        }
        discard(parser, &copy, 1);
    }
    if (profile != NULL) {
        profile->read_ns += obj_time() - start;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (resource->release != NULL) {
            resource->release(resource->data, resource->user);
        }
        *resource = (sulfur_obj_resource){0};
        return fail(parser, status, "cannot resolve referenced asset");
    }
    if (resource->size > limit || (resource->data == NULL && resource->size != 0) ||
        !charge(parser, resource->size)) {
        if (resource->release != NULL) {
            resource->release(resource->data, resource->user);
        }
        *resource = (sulfur_obj_resource){0};
        return fail(parser, SULFUR_STATUS_INVALID_RANGE, "resolved asset exceeds byte limit or is invalid");
    }
    parser->external_bytes += resource->size;
    return SULFUR_STATUS_SUCCESS;
}

static void release_resource(obj_parser *parser, sulfur_obj_resource *resource)
{
    if (resource->release != NULL) {
        resource->release(resource->data, resource->user);
    }
    parser->bytes -= resource->size;
    *resource = (sulfur_obj_resource){0};
}

static sulfur_status parse_text(obj_parser *parser, const void *data, size_t size, bool mtl);

static sulfur_status load_library(obj_parser *parser, const char *path)
{
    const bool resolve_library = parser->config.load_materials &&
        (parser->root >= 0 || parser->config.resolve != NULL);
    uint32_t id;
    sulfur_status status = resolve_library ? normalized_path(parser, parser->file, path, &id) :
        intern(parser, path, &id);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    obj_name *entry = (obj_name *)parser->obj->names.data + id;
    if (entry->library) {
        return SULFUR_STATUS_SUCCESS;
    }
    obj_array *libraries = &parser->obj->libraries;
    status = reserve(parser, libraries, libraries->count + 1U, sizeof(const char *),
        parser->config.max_references);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    entry->library = true;
    ((const char **)libraries->data)[libraries->count++] = entry->text;
    if (!resolve_library) {
        return SULFUR_STATUS_SUCCESS;
    }
    const char *file = parser->file;
    size_t line = parser->line;
    const char *library = entry->text;
    sulfur_obj_resource resource = {0};
    status = resolve(parser, library, &resource);
    if (status == SULFUR_STATUS_SUCCESS) {
        parser->file = library;
        status = parse_text(parser, resource.data, resource.size, true);
        release_resource(parser, &resource);
    }
    parser->file = file;
    parser->line = line;
    return status;
}

static sulfur_status parse_obj_line(obj_parser *parser, char *line)
{
    const char *statement = word(&line);
    if (statement == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(statement, "v") == 0 || strcmp(statement, "vn") == 0 || strcmp(statement, "vt") == 0) {
        return parse_vertex(parser, statement, line);
    }
    if (strcmp(statement, "f") == 0 || strcmp(statement, "l") == 0 || strcmp(statement, "p") == 0) {
        return parse_primitive(parser, statement[0] == 'f' ? SULFUR_MESH_TRIANGLES :
            statement[0] == 'l' ? SULFUR_MESH_LINES : SULFUR_MESH_POINTS, line);
    }
    if (strcmp(statement, "o") == 0 || strcmp(statement, "g") == 0) {
        const char **target = statement[0] == 'o' ? &parser->object : &parser->group;
        const char *name = trim(line);
        *target = NULL;
        if (*name != '\0') {
            uint32_t id;
            sulfur_status status = intern(parser, name, &id);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            *target = name_at(parser, id);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(statement, "s") == 0) {
        const char *token = word(&line);
        if (token != NULL && word(&line) == NULL) {
            if (strcmp(token, "off") == 0 || strcmp(token, "on") == 0) {
                parser->smoothing = strcmp(token, "on") == 0 ? 1 : 0;
                return SULFUR_STATUS_SUCCESS;
            }
            if (uint_value(token, UINT32_MAX, &parser->smoothing)) {
                return SULFUR_STATUS_SUCCESS;
            }
        }
        return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "invalid smoothing group");
    }
    if (strcmp(statement, "usemtl") == 0) {
        const char *name = trim(line);
        if (*name == '\0') {
            return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "material name is missing");
        }
        return material_id(parser, name, &parser->material);
    }
    if (strcmp(statement, "mtllib") == 0) {
        do {
            const char *path = path_token(&line, false);
            if (path == NULL) {
                return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "invalid material library path");
            }
            sulfur_status status = load_library(parser, path);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        } while (*trim(line) != '\0');
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(statement, "vp") == 0 || strcmp(statement, "cstype") == 0 ||
        strcmp(statement, "curv") == 0 || strcmp(statement, "curv2") == 0 ||
        strcmp(statement, "surf") == 0 || strcmp(statement, "trim") == 0 ||
        strcmp(statement, "hole") == 0 || strcmp(statement, "scrv") == 0 ||
        strcmp(statement, "sp") == 0 || strcmp(statement, "con") == 0 ||
        strcmp(statement, "call") == 0 || strcmp(statement, "csh") == 0) {
        return fail(parser, SULFUR_STATUS_UNSUPPORTED, "unsupported OBJ geometry or execution directive");
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status parse_text(obj_parser *parser, const void *data, size_t size, bool mtl)
{
    obj_reader reader = {.data = data, .size = size};
    if (size >= 3 && memcmp(data, "\xef\xbb\xbf", 3) == 0) {
        reader.next = 3;
    }
    uint32_t material = OBJ_NONE;
    sulfur_status status;
    for (;;) {
        char *line;
        status = read_line(parser, &reader, &line);
        if (status != SULFUR_STATUS_SUCCESS || line == NULL) {
            break;
        }
        status = mtl ? parse_mtl_line(parser, line, &material) : parse_obj_line(parser, line);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
    }
    discard(parser, &reader.buffer, 1);
    return status;
}

static sulfur_status load_image(obj_parser *parser, sulfur_mesh_map *map)
{
    uint32_t name;
    sulfur_status status = intern(parser, map->path, &name);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    obj_name *entry = (obj_name *)parser->obj->names.data + name;
    if (entry->image != OBJ_NONE) {
        map->image = entry->image;
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_obj_resource resource = {0};
    status = resolve(parser, map->path, &resource);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t limit = parser->config.max_decoded_bytes - parser->decoded_bytes;
    size_t available = parser->config.max_retained_bytes - parser->bytes;
    if (limit > available) {
        limit = available;
    }
    sulfur_image *image = NULL;
    sulfur_obj_profile *profile = parser->config.profile;
    uint64_t start = profile ? obj_time() : 0;
    if (limit < 4U || parser->config.max_image_dimension == 0) {
        status = SULFUR_STATUS_INVALID_RANGE;
    } else {
        status = sulfur_image_decode_memory(resource.data, resource.size,
            parser->config.max_image_dimension, limit / 4U, &image);
    }
    if (profile != NULL) {
        profile->decode_ns += obj_time() - start;
    }
    release_resource(parser, &resource);
    if (status != SULFUR_STATUS_SUCCESS) {
        return fail(parser, status, "cannot decode material texture within image limits");
    }
    sulfur_image_info info;
    bool alpha;
    status = asset_image_info(image,&info,&alpha);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_image_destroy(image);
        return fail(parser, status, "material texture must use RGBA8");
    }
    if (!charge(parser, info.byte_count)) {
        sulfur_image_destroy(image);
        return fail(parser, SULFUR_STATUS_INVALID_RANGE, "decoded image exceeds asset memory limit");
    }
    parser->decoded_bytes += info.byte_count;
    status = reserve(parser, &parser->images, parser->images.count + 1, sizeof(sulfur_mesh_image),
        parser->config.max_references);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_image_destroy(image);
        return status;
    }
    map->image = entry->image = (uint32_t)parser->images.count++;
    ((sulfur_mesh_image *)parser->images.data)[map->image] = (sulfur_mesh_image){.path = map->path, .image = image, .has_transparency = alpha};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status load_images(obj_parser *parser)
{
    if (!parser->config.load_textures || (parser->root < 0 && parser->config.resolve == NULL)) {
        return SULFUR_STATUS_SUCCESS;
    }
    obj_material *materials = parser->materials.data;
    const char *file = parser->file;
    size_t line = parser->line;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; i < parser->materials.count && status == SULFUR_STATUS_SUCCESS; ++i) {
        obj_material *entry = materials + i;
        for (unsigned j = 0U; j < OBJ_MAP_COUNT && status == SULFUR_STATUS_SUCCESS; ++j) {
            sulfur_mesh_map *map = obj_material_map(&entry->material,j);
            if (map->path != NULL) {
                parser->file = entry->map_files[j];
                parser->line = entry->map_lines[j];
                status = load_image(parser,map);
            }
        }
    }
    parser->file = file;
    parser->line = line;
    return status;
}

static void *asset_alloc(obj_parser *parser, size_t count, size_t element)
{
    if (count > SIZE_MAX / element || !charge(parser, count * element)) {
        fail(parser, SULFUR_STATUS_INVALID_RANGE, "asset memory limit exceeded");
        return NULL;
    }
    void *data = malloc(count * element);
    if (data == NULL) {
        fail(parser, SULFUR_STATUS_ALLOCATION_FAILED, "cannot allocate mesh output");
    }
    return data;
}

static sulfur_status finish_geometry(obj_parser *parser)
{
    sulfur_mesh_asset *mesh = &parser->obj->mesh;
    if (parser->indices.count == 0) {
        return fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "OBJ contains no faces, lines, or points");
    }
    uint32_t count = (uint32_t)parser->vertices.count;
    sulfur_vec3f *positions = asset_alloc(parser, count, sizeof(*positions));
    mesh->positions = positions;
    if (positions == NULL) {
        return parser->error;
    }
    sulfur_vec3f *normals = NULL;
    sulfur_vec2f *texcoords = NULL;
    sulfur_vec4f *colors = NULL;
    if (parser->has_normals) {
        mesh->normals = normals = asset_alloc(parser, count, sizeof(*normals));
        if (normals == NULL) {
            return parser->error;
        }
    }
    if (parser->has_texcoords) {
        mesh->texcoords = texcoords = asset_alloc(parser, count, sizeof(*texcoords));
        if (texcoords == NULL) {
            return parser->error;
        }
    }
    if (parser->has_colors) {
        mesh->colors = colors = asset_alloc(parser, count, sizeof(*colors));
        if (colors == NULL) {
            return parser->error;
        }
    }
    uint64_t start = parser->config.profile ? obj_time() : 0;
    obj_normal *generated = parser->normals.data;
    for (size_t i = 0; i < parser->normals.count; ++i) {
        if (sulfur_vec3d_normalize(generated[i].sum, &generated[i].sum) != SULFUR_STATUS_SUCCESS) {
            sulfur_status status = sulfur_vec3d_normalize(generated[i].first, &generated[i].sum);
            if (status != SULFUR_STATUS_SUCCESS) {
                return fail(parser, status, "cannot normalize generated normal");
            }
        }
    }
    if (parser->config.profile != NULL) {
        parser->config.profile->normals_ns += obj_time() - start;
    }
    const obj_vertex *vertices = parser->vertices.data;
    for (uint32_t i = 0; i < count; ++i) {
        obj_vertex vertex = vertices[i];
        const obj_position *source = (const obj_position *)parser->positions.data + vertex.key.position;
        positions[i] = source->point;
        if (colors != NULL) {
            colors[i] = source->color;
        }
        if (texcoords != NULL) {
            texcoords[i] = vertex.key.texcoord == OBJ_NONE ? (sulfur_vec2f){0} :
                ((const sulfur_vec2f *)parser->texcoords.data)[vertex.key.texcoord];
        }
        if (normals != NULL) {
            uint32_t normal = vertex.key.normal;
            if (normal == OBJ_NONE - 1U) {
                sulfur_vec3d value = generated[vertex.generated].sum;
                normals[i] = (sulfur_vec3f){(float)value.x, (float)value.y, (float)value.z};
            } else {
                normals[i] = normal == OBJ_NONE ? (sulfur_vec3f){0, 0, 1} :
                    ((const sulfur_vec3f *)parser->supplied.data)[normal];
            }
        }
    }
    mesh->vertex_count = count;
    mesh->indices = parser->indices.data;
    mesh->index_count = (uint32_t)parser->indices.count;
    mesh->sections = parser->sections.data;
    mesh->section_count = (uint32_t)parser->sections.count;
    parser->indices = (obj_array){0};
    parser->sections = (obj_array){0};
    return sulfur_mesh_asset_recalculate_bounds(mesh);
}

static void discard_geometry(obj_parser *parser)
{
    discard(parser, &parser->positions, sizeof(obj_position));
    discard(parser, &parser->texcoords, sizeof(sulfur_vec2f));
    discard(parser, &parser->supplied, sizeof(sulfur_vec3f));
    discard(parser, &parser->vertices, sizeof(obj_vertex));
    discard(parser, &parser->indices, sizeof(uint32_t));
    discard(parser, &parser->sections, sizeof(sulfur_mesh_section));
    discard(parser, &parser->vertex_table, sizeof(obj_slot));
    discard(parser, &parser->normal_table, sizeof(obj_slot));
    discard(parser, &parser->normals, sizeof(obj_normal));
    discard(parser, &parser->corners, sizeof(obj_key));
    discard(parser, &parser->points, sizeof(sulfur_vec3f));
    discard(parser, &parser->triangles, sizeof(uint32_t));
    discard(parser, &parser->unified, sizeof(uint32_t));
}

static sulfur_status finish_materials(obj_parser *parser)
{
    sulfur_mesh_asset *mesh = &parser->obj->mesh;
    if (parser->materials.count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_mesh_material *materials = asset_alloc(parser, parser->materials.count, sizeof(*materials));
    if (materials == NULL) {
        return parser->error;
    }
    const obj_material *parsed = parser->materials.data;
    for (size_t i = 0; i < parser->materials.count; ++i) {
        materials[i] = parsed[i].material;
        sulfur_mesh_material *material = &materials[i];
        if (parsed[i].pbr) {
            material->shading = SULFUR_MESH_SHADING_PBR;
            if (material->opacity < 1.f || material->opacity_map.path != NULL ||
                (material->diffuse_map.image != OBJ_NONE &&
                    ((const sulfur_mesh_image *)parser->images.data)[material->diffuse_map.image].has_transparency)) {
                material->pbr.coverage = SULFUR_MESH_COVERAGE_BLENDED;
            }
        }
    }
    mesh->materials = materials;
    mesh->material_count = (uint32_t)parser->materials.count;
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_mesh_asset *sulfur_obj_get_mesh(const sulfur_obj *obj)
{
    return obj != NULL ? &obj->mesh : NULL;
}

const char *const *sulfur_obj_get_material_libraries(const sulfur_obj *obj, uint32_t *count)
{
    if (count != NULL) {
        *count = obj != NULL ? (uint32_t)obj->libraries.count : 0;
    }
    return obj != NULL ? obj->libraries.data : NULL;
}

void sulfur_obj_destroy(sulfur_obj *obj)
{
    if (obj == NULL) {
        return;
    }
    sulfur_mesh_asset *mesh = &obj->mesh;
    for (uint32_t i = 0; i < mesh->image_count; ++i) {
        sulfur_image_destroy((sulfur_image *)mesh->images[i].image);
    }
    for (size_t i = 0; i < obj->names.count; ++i) {
        free(((obj_name *)obj->names.data)[i].text);
    }
    free(obj->names.data);
    free(obj->libraries.data);
    free((void *)mesh->positions);
    free((void *)mesh->normals);
    free((void *)mesh->texcoords);
    free((void *)mesh->colors);
    free((void *)mesh->indices);
    free((void *)mesh->sections);
    free((void *)mesh->materials);
    free((void *)mesh->images);
    free(obj);
}

static sulfur_status open_source(obj_parser *parser, const char *path, bool mtl,
    sulfur_obj_resource *source)
{
    char *canonical = realpath(path, NULL);
    if (canonical == NULL) {
        return fail(parser, SULFUR_STATUS_TRANSFER_FAILED, "cannot locate source file");
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    bool external = mtl ? parser->config.load_textures : parser->config.load_materials;
    char *root = NULL;
    if (external || mtl) {
        if (parser->config.asset_root != NULL) {
            root = realpath(parser->config.asset_root, NULL);
        } else {
            char *slash = strrchr(canonical, '/');
            size_t length = slash == canonical ? 1 : (size_t)(slash - canonical);
            root = strndup(canonical, length);
        }
        if (root == NULL) {
            status = fail(parser, SULFUR_STATUS_TRANSFER_FAILED, "cannot locate asset root");
        } else {
            size_t length = strlen(root);
            size_t prefix = length == 1 && root[0] == '/' ? length : length + 1;
            if (strncmp(canonical, root, length) != 0 ||
                (prefix != length && canonical[length] != '/') || canonical[prefix] == '\0') {
                status = fail(parser, SULFUR_STATUS_INVALID_ARGUMENT, "source file is outside asset root");
            } else {
                uint32_t name;
                status = normalized_path(parser, NULL, canonical + prefix, &name);
                if (status == SULFUR_STATUS_SUCCESS && external && parser->config.resolve == NULL) {
                    parser->root = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                    if (parser->root < 0) {
                        status = fail(parser, SULFUR_STATUS_TRANSFER_FAILED, "cannot open asset root");
                    }
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = read_file(parser, parser->root >= 0 ? open_asset(parser->root, canonical + prefix) :
                        open(canonical, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK),
                        parser->config.max_source_bytes, source);
                    if (status == SULFUR_STATUS_SUCCESS) {
                        parser->file = name_at(parser, name);
                    }
                }
            }
        }
    } else {
        status = read_file(parser, open(canonical, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK),
                           parser->config.max_source_bytes, source);
    }
    free(root);
    free(canonical);
    return status;
}

static sulfur_status load(const void *data, size_t size, const char *source_name, bool file, bool mtl,
    const sulfur_obj_config *config, sulfur_obj_diagnostic *diagnostic, sulfur_obj **out)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_obj_diagnostic){0};
    }
    obj_parser parser = {
        .diagnostic = diagnostic, .file = source_name == NULL ? "<memory>" : source_name,
        .material = OBJ_NONE, .root = -1,
    };
    if (out == NULL) {
        return fail(&parser, SULFUR_STATUS_INVALID_ARGUMENT, "output is required");
    }
    *out = NULL;
    sulfur_obj_config_default(&parser.config);
    if (config != NULL) {
        parser.config = *config;
    }
    sulfur_obj_profile *profile = parser.config.profile;
    if (profile != NULL) {
        *profile = (sulfur_obj_profile){0};
    }
    if ((file && (source_name == NULL || *source_name == '\0')) ||
        (!file && data == NULL) || parser.config.max_line_bytes == SIZE_MAX ||
        parser.config.max_face_vertices > OBJ_MAX_FACE_VERTICES ||
        parser.config.max_positions == OBJ_NONE || parser.config.max_normals >= OBJ_NONE - 1U ||
        parser.config.max_indices == OBJ_NONE || parser.config.max_vertices == OBJ_NONE) {
        return fail(&parser, SULFUR_STATUS_INVALID_ARGUMENT, "invalid source or configuration");
    }
    if (!charge(&parser, sizeof(sulfur_obj)) || (!file && size > parser.config.max_source_bytes)) {
        return fail(&parser, SULFUR_STATUS_INVALID_RANGE, "source or asset memory limit exceeded");
    }
    parser.obj = calloc(1, sizeof(*parser.obj));
    if (parser.obj == NULL) {
        return fail(&parser, SULFUR_STATUS_ALLOCATION_FAILED, "cannot allocate OBJ asset");
    }
    parser.locale = newlocale(LC_NUMERIC_MASK, "C", NULL);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_obj_resource source = {.data = data, .size = size};
    if (parser.locale == (locale_t)0) {
        status = fail(&parser, SULFUR_STATUS_INITIALIZATION_FAILED, "cannot initialize numeric locale");
    } else if (file) {
        uint64_t start = profile ? obj_time() : 0;
        status = open_source(&parser, source_name, mtl, &source);
        if (profile != NULL) {
            profile->read_ns += obj_time() - start;
        }
    } else if (source_name != NULL && (parser.config.resolve != NULL || mtl)) {
        uint32_t id;
        status = normalized_path(&parser, NULL, source_name, &id);
        if (status == SULFUR_STATUS_SUCCESS) {
            parser.file = name_at(&parser, id);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (!charge(&parser, source.size)) {
            status = fail(&parser, SULFUR_STATUS_INVALID_RANGE, "source exceeds asset memory limit");
            if (source.release != NULL) {
                source.release(source.data, source.user);
            }
        } else {
            uint64_t start = profile ? obj_time() : 0;
            uint64_t read = profile ? profile->read_ns : 0;
            status = parse_text(&parser, source.data, source.size, mtl);
            release_resource(&parser, &source);
            discard(&parser, &parser.vertex_table, sizeof(obj_slot));
            discard(&parser, &parser.normal_table, sizeof(obj_slot));
            if (status == SULFUR_STATUS_SUCCESS && !mtl) {
                status = finish_geometry(&parser);
            }
            if (profile != NULL) {
                uint64_t elapsed = obj_time() - start;
                uint64_t stages = profile->read_ns - read + profile->triangulate_ns +
                    profile->deduplicate_ns + profile->normals_ns;
                profile->parse_ns = elapsed > stages ? elapsed - stages : 0;
            }
        }
    }
    discard_geometry(&parser);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = load_images(&parser);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = finish_materials(&parser);
    }
    parser.obj->mesh.images = parser.images.data;
    parser.obj->mesh.image_count = (uint32_t)parser.images.count;
    if (parser.root >= 0) {
        close(parser.root);
    }
    if (parser.locale != (locale_t)0) {
        freelocale(parser.locale);
    }
    discard(&parser, &parser.materials, sizeof(obj_material));
    discard(&parser, &parser.name_table, sizeof(uint32_t));
    if (profile != NULL) {
        profile->peak_bytes = parser.peak;
        profile->retained_bytes = status == SULFUR_STATUS_SUCCESS ? parser.bytes : 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = parser.obj;
    } else {
        sulfur_obj_destroy(parser.obj);
    }
    return status;
}

sulfur_status sulfur_obj_load_file(const char *path, const sulfur_obj_config *config,
    sulfur_obj_diagnostic *diagnostic, sulfur_obj **obj)
{
    return load(NULL, 0, path, true, false, config, diagnostic, obj);
}

sulfur_status sulfur_obj_load_memory(const void *data, size_t size, const char *source_name,
    const sulfur_obj_config *config, sulfur_obj_diagnostic *diagnostic, sulfur_obj **obj)
{
    return load(data, size, source_name, false, false, config, diagnostic, obj);
}

sulfur_status sulfur_obj_load_string(const char *text, const char *source_name,
    const sulfur_obj_config *config, sulfur_obj_diagnostic *diagnostic, sulfur_obj **obj)
{
    size_t size = 0;
    if (text != NULL) {
        size_t limit = config != NULL ? config->max_source_bytes : 64U * 1024U * 1024U;
        size = limit == SIZE_MAX ? strlen(text) : strnlen(text, limit + 1U);
    }
    return sulfur_obj_load_memory(text, size, source_name, config, diagnostic, obj);
}

sulfur_status sulfur_mtl_load_file(const char *path, const sulfur_obj_config *config,
    sulfur_obj_diagnostic *diagnostic, sulfur_obj **library)
{
    return load(NULL, 0, path, true, true, config, diagnostic, library);
}

sulfur_status sulfur_mtl_load_memory(const void *data, size_t size, const char *source_name,
    const sulfur_obj_config *config, sulfur_obj_diagnostic *diagnostic, sulfur_obj **library)
{
    return load(data, size, source_name, false, true, config, diagnostic, library);
}

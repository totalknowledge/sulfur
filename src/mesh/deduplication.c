#include "mesh_internal.h"

#include <float.h>
#include <stdlib.h>

static bool source_attributes_equal(sulfur_mesh_vertex_source a, sulfur_mesh_vertex_source b)
{
    return a.control_point == b.control_point && a.skin == b.skin && a.morph == b.morph && a.boundary == b.boundary;
}

static bool weld_cell(const struct build_vertex *vertex, double tolerance, int64_t cell[3])
{
    for (unsigned i = 0U; i < 3U; ++i) {
        const double value = floor((double)vertex->values[i] / tolerance);
        if (!(value > -0x1p62 && value < 0x1p62)) {
            return false;
        }
        cell[i] = (int64_t)value;
    }
    return true;
}

static uint64_t vertex_hash(const struct build_vertex *vertex, sulfur_mesh_deduplication policy,
                            bool preserve_position, const int64_t *cell)
{
    const sulfur_mesh_vertex_source s = vertex->source;
    uint64_t hash = sulfur_mesh_hash_word(
        sulfur_mesh_hash_word(
            sulfur_mesh_hash_word(sulfur_mesh_hash_word(UINT64_C(0x837d91cf), s.control_point), s.skin), s.morph),
        s.boundary);
    hash = sulfur_mesh_hash_word(sulfur_mesh_hash_word(hash, vertex->present), vertex->normal_domain);
    if (vertex->fog_depth != 0) hash = sulfur_mesh_hash_word(hash,sulfur_mesh_float_key(vertex->fog_depth));
    if (preserve_position) {
        hash = sulfur_mesh_hash_word(hash, s.position);
    }
    if (policy == SULFUR_MESH_DEDUP_SOURCE) {
        hash = sulfur_mesh_hash_word(hash, vertex->batch);
        for (unsigned i = 0U; i < ATTRIBUTE_COUNT; ++i) {
            hash = sulfur_mesh_hash_word(hash, vertex->attribute_ids[i]);
        }
    } else {
        if (cell != NULL) {
            for (unsigned i = 0U; i < 3U; ++i) {
                const uint64_t coord = (uint64_t)cell[i];
                hash =
                    sulfur_mesh_hash_word(sulfur_mesh_hash_word(hash, (uint32_t)coord), (uint32_t)(coord >> 32U));
            }
        }
        for (unsigned i = cell != NULL ? 3U : 0U; i < 16U; ++i) {
            hash = sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(vertex->values[i]));
        }
    }
    for (uint32_t i = 0; i < vertex->extra_count; ++i) {
        const struct mesh_attribute_value *value = &vertex->extra[i];
        hash = sulfur_mesh_hash_word(sulfur_mesh_hash_word(hash, value->kind), value->set);
        if (policy == SULFUR_MESH_DEDUP_SOURCE) {
            hash = sulfur_mesh_hash_word(hash, value->source);
        }
        for (unsigned j = 0; j < 4; ++j) {
            hash = sulfur_mesh_hash_word(hash, sulfur_mesh_float_key(value->data[j]));
        }
    }
    return hash_finish(hash);
}

static bool dedup_equal(const struct build_vertex *a, const struct build_vertex *b,
                        sulfur_mesh_deduplication policy, bool preserve_position, double tolerance)
{
    if (a->present != b->present || a->normal_domain != b->normal_domain || a->fog_depth != b->fog_depth ||
        !source_attributes_equal(a->source, b->source) ||
        (preserve_position && a->source.position != b->source.position)) {
        return false;
    }
    if (policy == SULFUR_MESH_DEDUP_SOURCE &&
        (a->batch != b->batch || memcmp(a->attribute_ids, b->attribute_ids, sizeof(a->attribute_ids)) != 0)) {
        return false;
    }
    if (policy == SULFUR_MESH_DEDUP_WELD) {
        double distance = 0.0;
        for (unsigned i = 0U; i < 3U; ++i) {
            const double difference = ((double)a->values[i] - b->values[i]) / tolerance;
            distance += difference * difference;
        }
        if (distance > 1.0) {
            return false;
        }
    }
    for (unsigned i = policy == SULFUR_MESH_DEDUP_WELD ? 3U : 0U; i < 16U; ++i) {
        if (a->values[i] != b->values[i]) {
            return false;
        }
    }
    if (a->extra_count != b->extra_count) {
        return false;
    }
    for (uint32_t i = 0; i < a->extra_count; ++i) {
        const struct mesh_attribute_value *left = &a->extra[i], *right = &b->extra[i];
        if (left->kind != right->kind || left->set != right->set ||
            (policy == SULFUR_MESH_DEDUP_SOURCE && left->source != right->source)) {
            return false;
        }
        for (unsigned j = 0; j < 4; ++j) {
            if (left->data[j] != right->data[j]) {
                return false;
            }
        }
    }
    return true;
}

static bool keep_position(const sulfur_mesh_builder *builder)
{
    return builder->options.preserve_position_ids || builder->options.normals != SULFUR_MESH_NORMAL_KEEP;
}

static void slot_insert(struct mesh_slot *table, size_t capacity, uint64_t hash, uint32_t index)
{
    size_t slot = (size_t)hash & (capacity - 1U);
    while (table[slot].entry != 0U) {
        slot = (slot + 1U) & (capacity - 1U);
    }
    table[slot] = (struct mesh_slot){hash, index + 1U};
}

void fill_table(sulfur_mesh_builder *builder)
{
    if (builder->table == NULL) {
        return;
    }
    memset(builder->table, 0, builder->table_capacity * sizeof(*builder->table));
    const sulfur_mesh_deduplication policy = builder->options.deduplication;
    for (uint32_t i = 0U; i < builder->vertex_count; ++i) {
        int64_t cell[3];
        const bool weld = policy == SULFUR_MESH_DEDUP_WELD &&
                          weld_cell(&builder->vertices[i], builder->options.weld_tolerance, cell);
        slot_insert(builder->table, builder->table_capacity,
                    vertex_hash(&builder->vertices[i], policy, keep_position(builder), weld ? cell : NULL), i);
    }
}

static sulfur_status prepare_table(sulfur_mesh_builder *builder)
{
    if (builder->table_capacity / 2U > builder->vertex_count) {
        return SULFUR_STATUS_SUCCESS;
    }
    const size_t capacity = hash_capacity(builder->vertex_count + 1U);
    if (capacity == 0U || capacity > SIZE_MAX / sizeof(*builder->table)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = temp_acquire(builder, capacity * sizeof(*builder->table));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct mesh_slot *table = malloc(capacity * sizeof(*table));
    if (table == NULL) {
        builder->temporary_bytes -= capacity * sizeof(*table);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    free(builder->table);
    builder->temporary_bytes -= builder->table_capacity * sizeof(*table);
    builder->table = table;
    builder->table_capacity = capacity;
    fill_table(builder);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status find_vertex(sulfur_mesh_builder *builder, const struct build_vertex *vertex,
                                 const int64_t *cell, uint32_t *found)
{
    const sulfur_mesh_deduplication policy = builder->options.deduplication;
    const bool preserve = keep_position(builder);
    const uint64_t hash = vertex_hash(vertex, policy, preserve, cell);
    const size_t mask = builder->table_capacity - 1U;
    for (size_t slot = (size_t)hash & mask; builder->table[slot].entry != 0U; slot = (slot + 1U) & mask) {
        sulfur_status status = mesh_work(builder, 1U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const uint32_t index = builder->table[slot].entry - 1U;
        if (index < *found && builder->table[slot].hash == hash &&
            dedup_equal(vertex, &builder->vertices[index], policy, preserve, builder->options.weld_tolerance)) {
            *found = index;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status add_vertex(sulfur_mesh_builder *builder, const struct build_vertex *vertex, uint32_t *index)
{
    const sulfur_mesh_deduplication policy = builder->options.deduplication;
    int64_t cell[3];
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    *index = UINT32_MAX;
    if (policy != SULFUR_MESH_DEDUP_NONE) {
        if (policy == SULFUR_MESH_DEDUP_WELD && !weld_cell(vertex, builder->options.weld_tolerance, cell)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        status = prepare_table(builder);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (policy == SULFUR_MESH_DEDUP_WELD) {
            for (int z = -1; z <= 1 && status == SULFUR_STATUS_SUCCESS; ++z) {
                for (int y = -1; y <= 1 && status == SULFUR_STATUS_SUCCESS; ++y) {
                    for (int x = -1; x <= 1 && status == SULFUR_STATUS_SUCCESS; ++x) {
                        const int64_t neighbor[] = {cell[0] + x, cell[1] + y, cell[2] + z};
                        status = find_vertex(builder, vertex, neighbor, index);
                    }
                }
            }
        } else {
            status = find_vertex(builder, vertex, NULL, index);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS || *index != UINT32_MAX) {
        return status;
    }
    if (builder->vertex_count == builder->options.limits.max_vertices) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    void *array;
    status = grow_array(builder, builder->vertices, builder->vertex_count, &builder->vertex_capacity,
                        (size_t)builder->vertex_count + 1U, sizeof(*builder->vertices), &array);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    builder->vertices = array;
    struct mesh_attribute_value *extra = NULL;
    const size_t bytes = (size_t)vertex->extra_count * sizeof(*extra);
    if (bytes != 0) {
        status = temp_acquire(builder, bytes);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        extra = malloc(bytes);
        if (extra == NULL) {
            builder->temporary_bytes -= bytes;
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(extra, vertex->extra, bytes);
    }
    *index = builder->vertex_count++;
    builder->vertices[*index] = *vertex;
    builder->vertices[*index].extra = extra;
    if (policy != SULFUR_MESH_DEDUP_NONE) {
        const uint64_t hash =
            vertex_hash(vertex, policy, keep_position(builder), policy == SULFUR_MESH_DEDUP_WELD ? cell : NULL);
        slot_insert(builder->table, builder->table_capacity, hash, *index);
    }
    return SULFUR_STATUS_SUCCESS;
}

void mesh_builder_free_vertices(sulfur_mesh_builder *builder, uint32_t first)
{
    for (uint32_t i = first; i < builder->vertex_count; ++i) {
        builder->temporary_bytes -= (size_t)builder->vertices[i].extra_count * sizeof(*builder->vertices[i].extra);
        free((void *)builder->vertices[i].extra);
    }
}

sulfur_status sulfur_mesh_deduplicate(sulfur_mesh *mesh, sulfur_mesh_deduplication policy, double tolerance,
                                      uint32_t **out_map)
{
    if (out_map != NULL) {
        *out_map = NULL;
    }
    if (mesh == NULL || policy < SULFUR_MESH_DEDUP_EXACT || policy > SULFUR_MESH_DEDUP_WELD) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_mesh_asset_validate(&mesh->asset, NULL, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint32_t count = mesh->asset.vertex_count;
    sulfur_mesh_builder lookup = {
        .options = {.deduplication = policy, .weld_tolerance = tolerance, .limits = mesh->limits}};
    if (!valid_build_options(&lookup.options)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (policy == SULFUR_MESH_DEDUP_NONE || (policy == SULFUR_MESH_DEDUP_SOURCE && mesh->origins == NULL)) {
        if (out_map == NULL) {
            return SULFUR_STATUS_SUCCESS;
        }
        uint32_t *identity = calloc(count, sizeof(*identity));
        if (identity == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        for (uint32_t i = 0U; i < count; ++i) {
            identity[i] = i;
        }
        *out_map = identity;
        return SULFUR_STATUS_SUCCESS;
    }
    const uint32_t set_count = mesh->asset.attribute_set_count;
    if (count > lookup.options.limits.max_temporary_bytes / (2 * sizeof(uint32_t))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t map_bytes = (size_t)count * (2 * sizeof(uint32_t));
    if (set_count > (lookup.options.limits.max_temporary_bytes - map_bytes) / sizeof(struct mesh_attribute_value) ||
        (uint64_t)count * ((uint64_t)set_count + 1) > lookup.options.limits.max_work) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    lookup.temporary_bytes = map_bytes + (size_t)set_count * sizeof(struct mesh_attribute_value);
    lookup.work = (uint64_t)count * ((uint64_t)set_count + 1);
    uint32_t *old_to_new = calloc(count, sizeof(*old_to_new)), *new_to_old = calloc(count, sizeof(*new_to_old));
    struct mesh_attribute_value *values = set_count != 0 ? calloc(set_count, sizeof(*values)) : NULL;
    if (old_to_new == NULL || new_to_old == NULL || (set_count != 0 && values == NULL)) {
        free(values);
        free(old_to_new);
        free(new_to_old);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const unsigned mask = mesh_attribute_mask(&mesh->edit);
    for (uint32_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct build_vertex vertex = {.present = mask, .source = {i, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0U},
            .fog_depth = mesh->fog_depths != NULL ? mesh->fog_depths[i] : 0};
        if (mesh->vertices != NULL) {
            vertex.source = mesh->vertices[i];
        }
        if (mesh->normal_domains != NULL) {
            vertex.normal_domain = mesh->normal_domains[i];
        }
        if (policy == SULFUR_MESH_DEDUP_SOURCE) {
            const sulfur_mesh_vertex_origin origin = mesh->origins[i];
            vertex.batch = origin.batch;
            vertex.attribute_ids[POSITION] = origin.position;
            vertex.attribute_ids[NORMAL] = origin.normal;
            vertex.attribute_ids[TEXCOORD] = origin.texcoord;
            vertex.attribute_ids[COLOR] = origin.color;
            vertex.attribute_ids[TANGENT] = origin.tangent;
        }
        for (unsigned attribute = 0U; attribute < ATTRIBUTE_COUNT; ++attribute) {
            const unsigned char *data = mesh_attribute_data(&mesh->edit, attribute);
            const size_t width = sulfur_geometry_attribute_widths[attribute];
            if (data != NULL) {
                memcpy(vertex.values + attribute_offsets[attribute], data + i * width, width);
            }
        }
        vertex.extra = values;
        for (uint32_t j = 0; j < set_count; ++j) {
            const sulfur_mesh_attribute_set *set = &mesh->asset.attribute_sets[j];
            const uint32_t source = set->source_indices != NULL ? set->source_indices[i] : i;
            struct mesh_attribute_value *value = &values[vertex.extra_count++];
            *value = (struct mesh_attribute_value){.kind = set->kind, .set = set->set, .source = source};
            const size_t width = set->kind == SULFUR_MESH_TEXCOORD ? sizeof(sulfur_vec2f) : sizeof(sulfur_vec4f);
            memcpy(value->data, (const unsigned char *)set->data + i * width, width);
        }
        const uint32_t before = lookup.vertex_count;
        status = add_vertex(&lookup, &vertex, &old_to_new[i]);
        if (status == SULFUR_STATUS_SUCCESS && lookup.vertex_count != before) {
            new_to_old[before] = i;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && lookup.vertex_count != count) {
        status = apply_vertex_map(mesh, old_to_new, new_to_old, lookup.vertex_count);
    }
    if (status == SULFUR_STATUS_SUCCESS && out_map != NULL) {
        *out_map = old_to_new;
        old_to_new = NULL;
    }
    mesh_builder_free_vertices(&lookup, 0);
    free(values);
    free(lookup.vertices);
    free(lookup.table);
    free(old_to_new);
    free(new_to_old);
    return status;
}

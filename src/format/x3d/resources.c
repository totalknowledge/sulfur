#define _GNU_SOURCE
#include "x3d_internal.h"

#include "src/scene/scene_internal.h"

static sulfur_status update_nurbs_geometry(sulfur_x3d_runtime *runtime, uint32_t mesh,
    const struct x3d_mesh *original, const double *values, size_t count);

static void release_indexed_geometry(void *owner)
{
    struct x3d_mesh *mesh = owner;
    sulfur_mesh_destroy(mesh->explicit_mesh);
    free(mesh);
}

static sulfur_status replace_indexed_geometry(sulfur_x3d_runtime *runtime, const struct x3d_route_node *node,
    const sulfur_x3d_field *points, const sulfur_x3d_field *indices, const struct x3d_mesh **updated,
    sulfur_x3d_document_diagnostic *diagnostic)
{
    const sulfur_x3d_node *source = sulfur_x3d_get_node(node->document,node->document_node);
    const struct x3d_geometry_type *type = x3d_internal_explicit_geometry(source->type);
    const sulfur_x3d_field empty = {.name = type->index,.type = SULFUR_X3D_MFINT32,.tuple_size = 1};
    if (points == NULL) points = sulfur_x3d_find_field(node->document,node->binding->published.coord,"point");
    if (points == NULL || points->count == 0) indices = &empty;

    sulfur_x3d_configuration config;
    sulfur_x3d_configuration_default(&config);
    config.composition.max_geometry_bytes = 64U << 20;
    const sulfur_x3d_configuration *authored = sulfur_x3d_get_configuration(node->document);
    config.allow_nonplanar_polygons = authored->allow_nonplanar_polygons;
    config.recover_malformed_assets = authored->recover_malformed_assets;
    sulfur_x3d scratch = {0};
    struct composition composition = {.config = &config,.root = &scratch};
    struct x3d_binding binding = {0};
    struct conversion conversion = {.document = node->document,.model = &scratch,.composition = &composition,
        .angle_unit = node->angle_unit,.length_unit = 1,.edited_points = points,
        .edited_indices = indices,.edited_geometry_binding = &binding,
        .diagnostic = diagnostic,
        .edited_origin = node->generated_mesh->rebased ? &node->generated_mesh->origin : NULL};
    struct x3d_mesh *mesh = calloc(1,sizeof(*mesh));
    if (mesh == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = x3d_internal_explicit_mesh_from_document(&conversion,source,type,mesh);
    size_t bytes = sizeof(*mesh);
    if (status == SULFUR_STATUS_SUCCESS && mesh->explicit_mesh != NULL) {
        sulfur_mesh_memory memory;
        status = sulfur_mesh_get_memory(mesh->explicit_mesh,&memory);
        if (status == SULFUR_STATUS_SUCCESS) bytes += memory.retained_bytes;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint32_t slot = node->generated_mesh_index;
        const sulfur_mesh_asset *original = &sulfur_scene_instance_mesh_resource(runtime->instance,slot,NULL)->geometry;
        mesh->sections[0] = mesh->asset.sections[0];
        mesh->sections[0].material = original->sections[0].material;
        mesh->asset.sections = mesh->sections;
        status = sulfur_scene_instance_replace_mesh_geometry(runtime->instance,slot,&mesh->asset,bytes,mesh,
            release_indexed_geometry);
    }
    if (status != SULFUR_STATUS_SUCCESS) release_indexed_geometry(mesh);
    else {
        *updated = mesh;
        for (size_t i = 0; i < scratch.info.diagnostic_count; ++i) {
            x3d_internal_record_runtime_diagnostic(runtime->root, &scratch.info.diagnostics[i]);
        }
        if (scratch.info.dropped_diagnostic_count != 0) {
            sulfur_x3d_runtime *root = runtime->root;
            const size_t available = SIZE_MAX - root->runtime_diagnostic_omitted;
            root->runtime_diagnostic_omitted += scratch.info.dropped_diagnostic_count < available ?
                scratch.info.dropped_diagnostic_count : available;
            ++root->diagnostic_revision;
        }
    }
    free((void *)scratch.info.diagnostics);
    return status;
}

sulfur_status x3d_internal_update_indexed_geometry(sulfur_x3d_runtime *runtime, uint32_t index,
    const double *values, size_t count, bool coordinates)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    if (node->generated_mesh == NULL || node->generated_mesh_index == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_runtime_node *state = &runtime->nodes[index];
    sulfur_x3d_field *edited = coordinates ? &state->edited_points : &state->edited_indices;
    const size_t width = coordinates ? 3 : 1;
    const size_t element_bytes = coordinates ? sizeof(double) : sizeof(int32_t);
    const size_t old_bytes = edited->count * width * element_bytes;
    if (count % width != 0 || count / width > X3D_GEOMETRY_ITEMS ||
        count > ((16U << 20) - runtime->root->indexed_edit_bytes + old_bytes) / element_bytes)
        return SULFUR_STATUS_INVALID_RANGE;
    const size_t bytes = count * element_bytes;
    sulfur_x3d_field next = {.name = coordinates ? "point" : x3d_internal_explicit_geometry(node->node_type)->index,
        .type = coordinates ? (node->generated_mesh->rebased ? SULFUR_X3D_MFVEC3D : SULFUR_X3D_MFVEC3F) :
            SULFUR_X3D_MFINT32,.count = count/width,.tuple_size = width};
    void *data = bytes == 0 ? NULL : malloc(bytes);
    if (bytes != 0 && data == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (coordinates) {
        if (bytes != 0) memcpy(data,values,bytes);
        next.value.numbers = data;
    } else {
        int32_t *indices = data;
        for (size_t i = 0; i < count; ++i) {
            if (!(values[i] >= -1 && values[i] <= INT32_MAX) || trunc(values[i]) != values[i]) {
                free(data);
                return SULFUR_STATUS_INVALID_RANGE;
            }
            indices[i] = (int32_t)values[i];
        }
        next.value.integers = data;
    }
    const sulfur_x3d_field *points = coordinates ? &next : state->edited_points.name != NULL ? &state->edited_points : NULL;
    const sulfur_x3d_field *indices = !coordinates ? &next : state->edited_indices.name != NULL ? &state->edited_indices : NULL;
    sulfur_x3d_document_diagnostic diagnostic = {0};
    const sulfur_status status = replace_indexed_geometry(runtime,node,points,indices,&state->indexed_mesh,&diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        if (diagnostic.reason[0] != '\0') {
            char field[32];
            snprintf(field, sizeof(field), "%s%s", coordinates ? "" : "set_", next.name);
            x3d_internal_runtime_diagnostic(runtime, index, SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,
                field, NULL, diagnostic.reason);
        }
        free(data);
        return status;
    }
    state->indexed_revision = sulfur_scene_instance_mesh_geometry_revision(runtime->instance,node->generated_mesh_index);
    if (coordinates) free((void *)edited->value.numbers);
    else free((void *)edited->value.integers);
    *edited = next;
    runtime->root->indexed_edit_bytes = runtime->root->indexed_edit_bytes - old_bytes + bytes;
    return SULFUR_STATUS_SUCCESS;
}

static void release_text_geometry(void *owner)
{
    struct x3d_mesh *mesh = owner;
    sulfur_spatial_text_destroy(&mesh->text);
    free(mesh);
}

sulfur_status x3d_internal_update_route_text(sulfur_x3d_runtime *runtime,uint32_t index,const struct x3d_event_value *value)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    const struct x3d_mesh *source = node->generated_mesh;
    if (source == NULL || source->text_font == NULL || node->generated_mesh_index == UINT32_MAX)
        return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_runtime_node *state = &runtime->nodes[index];
    const char *lines[1024];
    if (value->count > sizeof(lines)/sizeof(*lines) ||
        value->bytes > (4U << 20)-runtime->root->text_edit_bytes+state->edited_text_bytes ||
        ((value->count != 0 || value->bytes != 0) && value->strings == NULL)) return SULFUR_STATUS_INVALID_RANGE;
    if (state->text_edited && state->edited_text_count == value->count && state->edited_text_bytes == value->bytes &&
        (value->bytes == 0 || memcmp(state->edited_text,value->strings,value->bytes) == 0)) return SULFUR_STATUS_SUCCESS;
    size_t used = 0;
    for (size_t i = 0; i < value->count; ++i) {
        const char *line = value->strings+used;
        const char *end = memchr(line,0,value->bytes-used);
        if (end == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        lines[i] = line;
        used = (size_t)(end-value->strings)+1;
    }
    if (used != value->bytes) return SULFUR_STATUS_INVALID_ARGUMENT;
    char *input = used != 0 ? malloc(used) : NULL;
    if (used != 0 && input == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (input != NULL) memcpy(input,value->strings,used);
    struct x3d_mesh *edited = calloc(1,sizeof(*edited));
    if (edited == NULL) {
        free(input);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_x3d_field *lengths = sulfur_x3d_find_field(node->document,node->document_node,"length");
    const sulfur_mesh_limits limits = {.max_indices = 262144,.max_retained_bytes = 16U << 20,.max_temporary_bytes = 32U << 20};
    sulfur_status status = sulfur_spatial_text_build(source->text_font,lines,value->count,
        lengths != NULL ? lengths->value.numbers : NULL,lengths != NULL ? lengths->count : 0,
        &source->text_layout,&limits,&edited->text);
    size_t bytes = sizeof(*edited)+edited->text.line_count*sizeof(*edited->text.lines);
    if (status == SULFUR_STATUS_SUCCESS && edited->text.mesh != NULL) {
        edited->asset = *sulfur_mesh_view(edited->text.mesh);
        sulfur_mesh_memory memory;
        status = sulfur_mesh_get_memory(edited->text.mesh,&memory);
        if (status == SULFUR_STATUS_SUCCESS) bytes += memory.retained_bytes;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint32_t slot = node->generated_mesh_index;
        edited->sections[0] = sulfur_scene_instance_mesh_resource(runtime->instance,slot,NULL)->geometry.sections[0];
        edited->sections[0].first_index = 0;
        edited->sections[0].index_count = edited->asset.index_count;
        edited->asset.sections = edited->sections;
        edited->asset.section_count = 1;
        status = sulfur_scene_instance_replace_mesh_geometry(runtime->instance,slot,&edited->asset,bytes,edited,release_text_geometry);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(input);
        release_text_geometry(edited);
        return status;
    }
    free(state->edited_text);
    runtime->root->text_edit_bytes = runtime->root->text_edit_bytes-state->edited_text_bytes+used;
    state->edited_text = input;
    state->edited_text_bytes = used;
    state->edited_text_count = value->count;
    state->text_edited = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_update_route_geometry(sulfur_x3d_runtime *runtime,const struct x3d_route_node *node,
    const double *values,size_t count)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    const bool elevation = node->kind == ROUTE_ELEVATION;
    const bool positions = node->kind != ROUTE_NORMAL;
    const struct x3d_mesh *generated = node->generated_mesh;
    if (elevation && (generated == NULL || count != generated->elevation_count))
        return SULFUR_STATUS_INVALID_RANGE;
    for (uint32_t target = 0; target < (elevation ? 1U : node->target_count); ++target) {
        uint32_t mesh = node->generated_mesh_index;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (!elevation) {
            const uint32_t occurrence = sulfur_scene_next_occurrence(asset,node->targets[target],UINT32_MAX);
            if (occurrence == UINT32_MAX) continue;
            status = sulfur_scene_instance_get_associations(runtime->instance,occurrence,&mesh,NULL,NULL);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        const struct x3d_mesh *original = elevation ? generated : node->target_meshes[target];
        uint32_t polygon_node = UINT32_MAX;
        if (!elevation && original != NULL && original->animated_polygon && !original->script_geometry) {
            for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
                const struct x3d_route_node *candidate = &runtime->model->route_nodes[i];
                if (candidate->kind == ROUTE_INDEX && candidate->scope == node->scope &&
                    candidate->generated_mesh == original && candidate->generated_mesh_index == mesh) {
                    polygon_node = i;
                    const struct x3d_runtime_node *updated = &runtime->nodes[i];
                    if (updated->indexed_mesh != NULL && updated->indexed_revision ==
                        sulfur_scene_instance_mesh_geometry_revision(runtime->instance,mesh)) {
                        original = updated->indexed_mesh;
                    }
                    break;
                }
            }
        }
        if (!elevation && positions && original != NULL && original->script_geometry) {
            bool handled = false;
            for (uint32_t previous = 0; previous < target; ++previous)
                handled |= node->target_meshes[previous] == original;
            if (handled) continue;
            for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
                const struct x3d_route_node *candidate = &runtime->model->route_nodes[i];
                if (candidate->kind == ROUTE_INDEX && candidate->scope == node->scope &&
                    candidate->generated_mesh == original) {
                    status = x3d_internal_update_indexed_geometry(runtime,i,values,count,true);
                    handled = true;
                    break;
                }
            }
            if (!handled) return SULFUR_STATUS_UNSUPPORTED;
            if (status != SULFUR_STATUS_SUCCESS) return status;
            continue;
        }
        if (!elevation && count != (size_t)node->authored_count*3) return SULFUR_STATUS_INVALID_RANGE;
        if (original != NULL && original->nurbs != NULL && positions) {
            status = update_nurbs_geometry(runtime,mesh,original,values,count);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            continue;
        }
        if (original == NULL || original->explicit_mesh == NULL) return SULFUR_STATUS_UNSUPPORTED;
        sulfur_mesh_mappings mappings;
        status = sulfur_mesh_get_mappings(original->explicit_mesh,&mappings);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (mappings.attribute_origins == NULL || mappings.vertex_count == 0) return SULFUR_STATUS_UNSUPPORTED;
        if (mappings.vertex_count > runtime->vertex_capacity) {
            sulfur_vec3f *grown = realloc(runtime->vertices,mappings.vertex_count*sizeof(*grown));
            if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            runtime->vertices = grown;
            grown = realloc(runtime->normals,mappings.vertex_count*sizeof(*grown));
            if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            runtime->normals = grown;
            runtime->vertex_capacity = mappings.vertex_count;
        }
        if (elevation) {
            for (uint32_t i = 0; i < mappings.vertex_count; ++i) {
                const size_t at = mappings.attribute_origins[i].position;
                if (at >= count) return SULFUR_STATUS_INVALID_RANGE;
                runtime->vertices[i] = (sulfur_vec3f){(float)(at % original->elevation_columns)*original->elevation_dx,
                    (float)values[at],(float)(at / original->elevation_columns)*original->elevation_dz};
            }
        } else {
            status = sulfur_mesh_map_vertex_vectors(original->explicit_mesh,values,count/3,!positions,
                original->origin,runtime->vertices,mappings.vertex_count);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        const sulfur_mesh_asset *geometry = &sulfur_scene_instance_mesh_resource(runtime->instance,mesh,NULL)->geometry;
        if (positions && polygon_node != UINT32_MAX) {
            status = sulfur_mesh_validate_polygon_positions(original->explicit_mesh, runtime->vertices,
                mappings.vertex_count, original->reverse_winding);
            if (status == SULFUR_STATUS_INVALID_PROGRAM) {
                status = x3d_internal_update_indexed_geometry(runtime,polygon_node,values,count,true);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                continue;
            }
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        const sulfur_vec3f *normals = positions ? NULL : runtime->vertices;
        if (positions && geometry->normals != NULL && polygon_node != UINT32_MAX) {
            status = sulfur_mesh_deformed_polygon_normals(original->explicit_mesh, runtime->vertices,
                geometry->normals, runtime->normals, mappings.vertex_count);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            normals = runtime->normals;
        } else if (positions && geometry->normals != NULL) {
            bool generated = false;
            for (uint32_t i = 0; mappings.normal_domains != NULL && i < mappings.vertex_count; ++i) {
                generated |= mappings.normal_domains[i] != 0;
            }
            if (generated) {
                status = sulfur_mesh_deformed_normals(original->explicit_mesh,runtime->vertices,
                    geometry->normals,runtime->normals,mappings.vertex_count);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                normals = runtime->normals;
            }
        }
        status = sulfur_scene_instance_set_mesh_attributes(runtime->instance,mesh,
            positions ? runtime->vertices : NULL,normals,mappings.vertex_count);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status replace_generated_geometry(sulfur_x3d_runtime *runtime, uint32_t mesh,
    const struct x3d_mesh *original, sulfur_primitive_mesh *primitive, size_t limit, size_t field_bytes)
{
    const bool extruded = original->extrusion != NULL;
    const sulfur_status status = sulfur_scene_instance_replace_primitive(runtime->instance,mesh,&primitive,0,
        original->solid,extruded,extruded,field_bytes,limit);
    sulfur_primitive_mesh_destroy(primitive);
    return status;
}

static sulfur_status update_nurbs_geometry(sulfur_x3d_runtime *runtime, uint32_t mesh,
    const struct x3d_mesh *original, const double *values, size_t count)
{
    const struct x3d_nurbs_geometry *geometry = original->nurbs;
    sulfur_nurbs_surface surface = geometry->control.surface;
    const uint32_t columns = geometry->control.authored_dimensions[0], rows = geometry->control.authored_dimensions[1];
    const bool is_curve = surface.v.count == 0;
    const uint32_t stored_rows = is_curve ? 1U : surface.v.count;
    const size_t required = (size_t)columns * rows;
    const size_t stored = (size_t)surface.u.count * stored_rows;
    if (count < required * 3) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_vec3d *points = malloc(stored*sizeof(*points));
    if (points == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t v = 0; v < stored_rows; ++v) {
        for (uint32_t u = 0; u < surface.u.count; ++u) {
            const uint32_t j = surface.v.count > rows ? v % (rows-1) : v;
            const uint32_t i = surface.u.count > columns ? u % (columns-1) : u;
            const size_t at = (size_t)v * surface.u.count + u;
            const double weight = surface.weights != NULL ? surface.weights[at] : 1;
            const double *p = values + ((size_t)j * columns + i)*3;
            points[at] = (sulfur_vec3d){p[0]/weight,p[1]/weight,p[2]/weight};
        }
    }
    surface.control_points = points;
    sulfur_nurbs_tessellation settings = geometry->settings;
    settings.limits.max_retained_bytes = 64U << 20;
    sulfur_primitive_mesh *primitive = NULL;
    sulfur_status status;
    if (is_curve) {
        sulfur_nurbs_curve curve = x3d_internal_nurbs_curve(&geometry->control);
        curve.control_points = points;
        status = sulfur_nurbs_curve_tessellate(&curve, &settings, &primitive);
    } else {
        status = sulfur_nurbs_surface_tessellate(&surface, &settings, &primitive);
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = replace_generated_geometry(runtime,mesh,original,primitive,64U << 20,0);
    free(points);
    return status;
}

sulfur_status x3d_internal_update_extrusion(sulfur_x3d_runtime *runtime, uint32_t index, const char *name,
    const double *values, size_t count)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    if (node->generated_mesh == NULL || node->generated_mesh->extrusion == NULL) return SULFUR_STATUS_UNSUPPORTED;
    const unsigned field = strcmp(name,"set_crossSection") == 0 ? 0 : strcmp(name,"set_spine") == 0 ? 1 :
        strcmp(name,"set_scale") == 0 ? 2 : 3;
    const unsigned components[] = {2,3,2,4};
    const size_t tuples = count / components[field];
    if (count % components[field] != 0 || tuples > (field == 0 ? 4096U : X3D_GEOMETRY_ITEMS)) return SULFUR_STATUS_INVALID_RANGE;
    struct x3d_extrusion *edit = runtime->nodes[index].extrusion;
    if (edit == NULL) {
        edit = calloc(1,sizeof(*edit));
        if (edit == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        edit->desc = node->generated_mesh->extrusion->desc;
        runtime->nodes[index].extrusion = edit;
    }
    const sulfur_primitive_extrusion_description *previous = &edit->desc;
    const uint32_t counts[] = {previous->cross_section_count,previous->spine_count,previous->scale_count,previous->orientation_count};
    const void *const previous_values[] = {previous->cross_section,previous->spine,previous->scales,previous->orientations};
    const size_t sizes[] = {sizeof(sulfur_vec2d),sizeof(sulfur_vec3d),sizeof(sulfur_vec2d),sizeof(sulfur_vec4d)};
    const sulfur_x3d_configuration *authored = sulfur_x3d_get_configuration(node->document);
    const sulfur_x3d_runtime *root = runtime->root;
    const size_t composition_limit = root->model->composition_limits.max_geometry_bytes;
    const size_t retained = root->inline_retained[0];
    const size_t limit = retained >= composition_limit ? 0 : composition_limit - retained;
    const size_t geometry_limit = limit < authored->composition.max_geometry_bytes ? limit :
        authored->composition.max_geometry_bytes;
    size_t field_bytes = sizeof(*edit) + tuples * sizes[field];
    for (unsigned i = 0; i < 4; ++i) {
        if (i != field && edit->fields[i] != NULL) field_bytes += counts[i] * sizes[i];
    }
    if (field_bytes >= geometry_limit) return SULFUR_STATUS_INVALID_RANGE;
    void *data = tuples == 0 ? NULL : calloc(tuples,sizes[field]);
    if (tuples != 0 && data == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_primitive_extrusion_description desc = edit->desc;
    if (field == 1) {
        sulfur_vec3d *path = data;
        for (size_t i = 0; i < tuples; ++i) path[i] = x3d_internal_coordinate_value(values+i*3);
        desc.spine = path;
        desc.spine_count = (uint32_t)tuples;
        desc.closed_spine = tuples > 1 && path[0].x == path[tuples-1].x && path[0].y == path[tuples-1].y && path[0].z == path[tuples-1].z;
    } else if (field == 3) {
        sulfur_vec4d *rotations = data;
        for (size_t i = 0; i < tuples; ++i) {
            const double *r = values+i*4;
            rotations[i] = (sulfur_vec4d){r[0],r[1],r[2],r[3]*node->angle_unit};
        }
        desc.orientations = rotations;
        desc.orientation_count = (uint32_t)tuples;
    } else {
        sulfur_vec2d *pairs = data;
        for (size_t i = 0; i < tuples; ++i) pairs[i] = (sulfur_vec2d){values[2*i],values[2*i+1]};
        if (field == 0) {
            desc.cross_section = pairs;
            desc.cross_section_count = (uint32_t)tuples;
            desc.closed_profile = tuples > 1 && pairs[0].x == pairs[tuples-1].x && pairs[0].y == pairs[tuples-1].y;
        } else {
            desc.scales = pairs;
            desc.scale_count = (uint32_t)tuples;
        }
    }
    if (tuples == counts[field] && (tuples == 0 || memcmp(data,previous_values[field],tuples*sizes[field]) == 0)) {
        free(data);
        return SULFUR_STATUS_SUCCESS;
    }
    const size_t available = geometry_limit - field_bytes;
    if (desc.max_retained_bytes > available) desc.max_retained_bytes = available;
    asset_deadline deadline = asset_deadline_start(authored->composition.max_duration_ms,NULL,NULL);
    const sulfur_extrusion_options options = {.split_touching_caps = authored->recover_malformed_assets,
        .cancelled = x3d_internal_extrusion_deadline, .cancel_user = &deadline};
    sulfur_extrusion_result result;
    sulfur_primitive_mesh *primitive = NULL;
    sulfur_status status = sulfur_primitive_extrusion_ex(&desc,NULL,&options,&primitive,&result);
    if (status == SULFUR_STATUS_SUCCESS)
        status = replace_generated_geometry(runtime,node->generated_mesh_index,node->generated_mesh,primitive,
            geometry_limit,field_bytes);
    if (status != SULFUR_STATUS_SUCCESS && result.failure != SULFUR_EXTRUSION_VALID) {
        char reason[192];
        (void)x3d_internal_extrusion_diagnostic(&result, reason, sizeof(reason));
        x3d_internal_runtime_diagnostic(runtime,index,SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,name,NULL,reason);
    } else if (status == SULFUR_STATUS_SUCCESS && result.split_caps != 0) {
        sulfur_x3d_document_diagnostic recovered = x3d_internal_runtime_diagnostic_value(runtime,index,
            SULFUR_X3D_DIAGNOSTIC_FIELD,name,NULL,x3d_internal_extrusion_split_message(result.split_caps));
        recovered.recovered = true;
        x3d_internal_record_runtime_diagnostic(runtime->root,&recovered);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        free(edit->fields[field]);
        edit->fields[field] = data;
        desc.max_retained_bytes = previous->max_retained_bytes;
        edit->desc = desc;
    } else {
        free(data);
    }
    return status;
}

static bool reserve_inline_bytes(atomic_size_t *used, size_t bytes, size_t limit)
{
    size_t current = atomic_load_explicit(used,memory_order_relaxed);
    do {
        if (current > limit || bytes > limit-current) return false;
    } while (!atomic_compare_exchange_weak_explicit(used,&current,current+bytes,memory_order_relaxed,memory_order_relaxed));
    return true;
}

void x3d_internal_release_replacement_image(void *owner)
{
    struct x3d_replacement_image *image = owner;
    if (image == NULL) return;
    sulfur_image_destroy(image->image);
    atomic_fetch_sub_explicit(&image->budget->image_bytes,image->bytes,memory_order_relaxed);
    x3d_internal_release_inline_budget(image->budget);
    free(image);
}

void x3d_internal_cancel_texture_job(struct x3d_runtime_node *state)
{
    sulfur_x3d_inline_job_cancel(state->texture_job);
    sulfur_x3d_inline_job_destroy(state->texture_job);
    state->texture_job = NULL;
    state->texture_job_ready = false;
}

sulfur_status x3d_internal_update_image_url(sulfur_x3d_runtime *runtime,uint32_t index,const struct x3d_event_value *value)
{
    if (value->count > X3D_URL_COUNT || value->bytes > X3D_URL_BYTES) return SULFUR_STATUS_INVALID_RANGE;
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    struct conversion conversion = {.document = node->document};
    const sulfur_x3d_node *source = sulfur_x3d_get_node(node->document,node->document_node);
    if (node->target_count == 0 || !x3d_internal_document_boolean(&conversion,source,"load")) return SULFUR_STATUS_SUCCESS;
    if (value->count == 0) {
        const sulfur_status status = sulfur_scene_instance_set_definition_texture_image(runtime->instance,node->targets,
            node->target_count,&node->binding->image_binding,(sulfur_scene_texture_image){0},NULL,NULL);
        if (status == SULFUR_STATUS_SUCCESS) x3d_internal_cancel_texture_job(state);
        return status;
    }

    const sulfur_x3d_inline_job *pending = state->texture_job;
    if (pending != NULL && pending->url_bytes == value->bytes &&
        memcmp(pending->urls,value->strings,value->bytes) == 0) return SULFUR_STATUS_SUCCESS;
    struct x3d_inline_budget *budget = runtime->root->inline_budget;
    const char *base = x3d_document_url_source(node->document,node->document_node,"url",NULL);
    const size_t base_bytes = base != NULL ? strlen(base)+1 : 1;
    const size_t bytes = sizeof(sulfur_x3d_inline_job)+value->bytes+base_bytes;
    if (!reserve_inline_bytes(&budget->image_bytes,bytes,budget->max_image_bytes)) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_x3d_inline_job *job = calloc(1,sizeof(*job));
    if (job == NULL) {
        atomic_fetch_sub_explicit(&budget->image_bytes,bytes,memory_order_relaxed);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&job->references,1);
    atomic_init(&job->cancelled,false);
    job->budget = budget;
    atomic_fetch_add_explicit(&budget->references,1,memory_order_relaxed);
    job->image_work_bytes = bytes;
    job->base = strdup(base != NULL ? base : "");
    job->urls = malloc(value->bytes);
    if (job->base == NULL || job->urls == NULL) {
        sulfur_x3d_inline_job_destroy(job);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(job->urls,value->strings,value->bytes);
    job->count = value->count;
    job->url_bytes = value->bytes;
    job->index = index;
    job->scope_base = runtime->scope_base;
    job->texture = true;
    x3d_internal_cancel_texture_job(state);
    state->texture_job = job;
    state->texture_job_ready = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_load_texture_urls(struct runtime_inline_resolution *resolution, const char *const *urls)
{
    sulfur_x3d_inline_job *job = resolution->job;
    const uint32_t duration = resolution->host.composition.max_duration_ms;
    const asset_deadline deadline = asset_deadline_start(duration != 0 ? duration : 30000,x3d_internal_runtime_inline_cancelled,resolution);
    sulfur_image_limits limits = {.max_dimension = X3D_IMAGE_DIMENSION,.max_source_bytes = X3D_IMAGE_SOURCE_BYTES,
        .max_decoded_bytes = 32U << 20,.max_temporary_bytes = 64U << 20,.max_jpeg_coefficient_bytes = 32U << 20,
        .retain_png_samples = true};
    struct x3d_inline_budget *budget = job->budget;
    if (limits.max_decoded_bytes > budget->max_image_bytes) limits.max_decoded_bytes = budget->max_image_bytes;
    if (limits.max_decoded_bytes < 4) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_status status = SULFUR_STATUS_TRANSFER_FAILED;
    for (size_t attempt = 0, i; asset_deadline_status(&deadline) == SULFUR_STATUS_SUCCESS &&
        sulfur_asset_next_alternative(urls,job->count,SIZE_MAX,&attempt,&i);) {
        const bool data = strncmp(urls[i],"data:",5) == 0;
        sulfur_asset_resource resource = {0};
        sulfur_asset_location location = {0};
        status = data ? SULFUR_STATUS_SUCCESS : x3d_internal_resolve_runtime_inline(job->base,urls[i],
            limits.max_source_bytes,resolution,&resource,&location);
        const bool retrieval = status != SULFUR_STATUS_SUCCESS;
        asset_decoded_image decoded = {0};
        if (!retrieval) {
            size_t embedded = 0;
            const size_t remaining = sulfur_asset_transfer_remaining(budget->transfer).bytes;
            status = asset_image_decode_resource(&resource,data ? urls[i] : NULL,NULL,false,resource.size,
                remaining,&embedded,&limits,&deadline,&decoded);
            if (embedded != 0 && !sulfur_asset_transfer_charge_bytes(budget->transfer,embedded))
                status = SULFUR_STATUS_INVALID_RANGE;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            const size_t bytes = asset_image_retained_bytes(decoded.image)+sizeof(struct x3d_replacement_image)+sizeof(sulfur_image);
            if (!reserve_inline_bytes(&budget->image_bytes,bytes,budget->max_image_bytes)) {
                status = SULFUR_STATUS_INVALID_RANGE;
            } else {
                job->replacement = malloc(sizeof(*job->replacement));
                if (job->replacement == NULL) {
                    atomic_fetch_sub_explicit(&budget->image_bytes,bytes,memory_order_relaxed);
                    status = SULFUR_STATUS_ALLOCATION_FAILED;
                } else {
                    atomic_fetch_add_explicit(&budget->references,1,memory_order_relaxed);
                    *job->replacement = (struct x3d_replacement_image){decoded.image,budget,bytes};
                    const unsigned components = asset_image_source_components(decoded.image);
                    job->image = (sulfur_scene_texture_image){decoded.image,decoded.transparent,
                        components >= 3,components % 2 == 0};
                    sulfur_asset_resource_release(&resource);
                    return SULFUR_STATUS_SUCCESS;
                }
            }
        }
        sulfur_image_destroy(decoded.image);
        x3d_internal_conversion_diagnostic(&job->diagnostic,status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
            retrieval ? SULFUR_X3D_DIAGNOSTIC_IO : SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING,NULL,"url",
            location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status));
        x3d_internal_resource_diagnostic_url(&job->diagnostic,&location,data ? "data URI" : urls[i]);
        x3d_internal_retain_job_diagnostic(job);
        sulfur_asset_resource_release(&resource);
        if (status == SULFUR_STATUS_ALLOCATION_FAILED || status == SULFUR_STATUS_RESOURCE_BUSY) break;
    }
    const sulfur_status interruption = asset_deadline_status(&deadline);
    return interruption != SULFUR_STATUS_SUCCESS ? interruption : status;
}

sulfur_status x3d_internal_complete_texture_load(sulfur_x3d_runtime *runtime, sulfur_x3d_inline_job *job)
{
    struct x3d_runtime_node *state = &runtime->nodes[job->index];
    if (state->texture_job != job) return SULFUR_STATUS_RESOURCE_BUSY;
    const struct x3d_route_node *node = &runtime->model->route_nodes[job->index];
    sulfur_status status = sulfur_x3d_inline_job_cancelled(job) ? SULFUR_STATUS_RESOURCE_BUSY : job->status;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_set_definition_texture_image(runtime->instance,node->targets,
            node->target_count,&node->binding->image_binding,job->image,job->replacement,x3d_internal_release_replacement_image);
        if (status == SULFUR_STATUS_SUCCESS) job->replacement = NULL;
    }
    if (status != SULFUR_STATUS_RESOURCE_BUSY) {
        x3d_internal_report_job_diagnostics(runtime, job, status == SULFUR_STATUS_SUCCESS);
        if (status != SULFUR_STATUS_SUCCESS && status != job->status)
            x3d_internal_runtime_diagnostic(runtime, job->index, SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,
                "url", NULL, sulfur_status_string(status));
    }
    state->texture_job = NULL;
    state->texture_job_ready = false;
    sulfur_x3d_inline_job_destroy(job);
    return status;
}

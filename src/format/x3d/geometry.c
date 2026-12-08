#define _GNU_SOURCE
#include "x3d_internal.h"

struct x3d_polygon_report {
    struct conversion *conversion;
    const sulfur_x3d_node *node;
    bool failed;
};

struct nurbs_polyline {
    sulfur_vec3d *points;
    uint32_t count;
};

sulfur_status x3d_internal_make_primitive(enum element type, sulfur_vec3f size, float radius, float height,
    uint32_t segments, uint32_t surfaces, sulfur_primitive_mesh **mesh)
{
    const sulfur_primitive_options uv = {.azimuth_start = SULFUR_MATH_PI_F64 / 2, .mirror_bottom_cap_v = true};
    switch (type) {
    case X3D_BOX: {
        const sulfur_primitive_box_desc desc = {size.x, size.y, size.z, 1, 1, 1, SULFUR_BOX_ALL_FACES};
        return sulfur_primitive_box(&desc, NULL, mesh);
    }
    case X3D_SPHERE:
        return sulfur_primitive_sphere(radius, segments, segments / 2, &uv, mesh);
    case X3D_CYLINDER:
        return sulfur_primitive_cylinder(radius, height, segments, 1, surfaces, &uv, mesh);
    case X3D_CONE:
        return sulfur_primitive_cone(radius, height, segments, 1, surfaces, &uv, mesh);
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
}

sulfur_status x3d_internal_describe_primitive(struct x3d_mesh *mesh, sulfur_scene_mesh *descriptor)
{
    sulfur_status status = sulfur_mesh_asset_from_primitive(mesh->primitive, mesh->sections,
        sizeof(mesh->sections) / sizeof(mesh->sections[0]), &descriptor->geometry);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0; i < descriptor->geometry.section_count; ++i) {
            mesh->sections[i].material = 0;
        }
        mesh->material.double_sided = !mesh->solid;
        mesh->material.double_sided_explicit = true;
        descriptor->geometry.materials = &mesh->material;
        descriptor->geometry.material_count = 1;
    }
    return status;
}

void x3d_internal_destroy_extrusion(struct x3d_extrusion *extrusion)
{
    if (extrusion == NULL) return;
    for (unsigned i = 0; i < 4; ++i) free(extrusion->fields[i]);
    free(extrusion->mapping_storage);
    free(extrusion);
}

enum element x3d_internal_primitive_type(const char *type)
{
    if (strcmp(type, "Box") == 0) {
        return X3D_BOX;
    }
    if (strcmp(type, "Sphere") == 0) {
        return X3D_SPHERE;
    }
    if (strcmp(type, "Cone") == 0) {
        return X3D_CONE;
    }
    if (strcmp(type, "Cylinder") == 0) {
        return X3D_CYLINDER;
    }
    return X3D_UNKNOWN;
}

static sulfur_status geometry_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    struct x3d_mesh *mesh)
{
    const enum element type = x3d_internal_primitive_type(node->type);
    x3d_internal_inspect_children(conversion, node);
    mesh->solid = x3d_internal_document_boolean(conversion, node, "solid");
    if (type == X3D_BOX) {
        x3d_internal_inspect_fields(conversion, node, "size solid");
        const sulfur_vec3f size = x3d_internal_document_vector(conversion, node, "size", (sulfur_vec3f){2, 2, 2});
        if (size.x <= 0 || size.y <= 0 || size.z <= 0) {
            return x3d_internal_invalid_field(conversion, node, "size", "Box dimensions must be positive");
        }
        return x3d_internal_make_primitive(type, size, 0, 0, 64, 0, &mesh->primitive);
    }

    const char *radius_field = type == X3D_CONE ? "bottomRadius" : "radius";
    const float radius = x3d_internal_document_number(conversion, node, radius_field, 1);
    if (radius <= 0) {
        return x3d_internal_invalid_field(conversion, node, radius_field, "Radius must be positive");
    }
    if (type == X3D_SPHERE) {
        x3d_internal_inspect_fields(conversion, node, "radius solid");
        return x3d_internal_make_primitive(type, (sulfur_vec3f){0}, radius, 0, 64, 0, &mesh->primitive);
    }

    x3d_internal_inspect_fields(conversion, node, type == X3D_CONE ? "bottomRadius height side bottom solid" :
        "radius height side top bottom solid");
    const float height = x3d_internal_document_number(conversion, node, "height", 2);
    if (height <= 0) {
        return x3d_internal_invalid_field(conversion, node, "height", "Height must be positive");
    }
    const uint32_t surfaces = (x3d_internal_document_boolean(conversion, node, "side") ? SULFUR_REVOLVED_SIDE : 0) |
        (x3d_internal_document_boolean(conversion, node, "bottom") ? SULFUR_REVOLVED_BOTTOM : 0) |
        (type == X3D_CYLINDER && x3d_internal_document_boolean(conversion, node, "top") ? SULFUR_REVOLVED_TOP : 0);
    return surfaces == 0 ? SULFUR_STATUS_SUCCESS :
        x3d_internal_make_primitive(type, (sulfur_vec3f){0}, radius, height, 64, surfaces, &mesh->primitive);
}

#define SURFACE_FIELDS "ccw solid colorPerVertex normalPerVertex"
static const struct x3d_geometry_type geometry_types[] = {
    {"IndexedFaceSet", "coordIndex", NULL, SURFACE_FIELDS " coordIndex normalIndex colorIndex texCoordIndex convex creaseAngle",
        SULFUR_MESH_INPUT_POLYGONS, 0},
    {"TriangleSet", NULL, NULL, SURFACE_FIELDS, SULFUR_MESH_INPUT_TRIANGLES, 3},
    {"IndexedTriangleSet", "index", NULL, SURFACE_FIELDS " index", SULFUR_MESH_INPUT_TRIANGLES, 3},
    {"TriangleStripSet", NULL, "stripCount", SURFACE_FIELDS " stripCount", SULFUR_MESH_INPUT_TRIANGLE_STRIP, 0},
    {"IndexedTriangleStripSet", "index", NULL, SURFACE_FIELDS " index", SULFUR_MESH_INPUT_TRIANGLE_STRIP, 0},
    {"TriangleFanSet", NULL, "fanCount", SURFACE_FIELDS " fanCount", SULFUR_MESH_INPUT_TRIANGLE_FAN, 0},
    {"IndexedTriangleFanSet", "index", NULL, SURFACE_FIELDS " index", SULFUR_MESH_INPUT_TRIANGLE_FAN, 0},
    {"QuadSet", NULL, NULL, SURFACE_FIELDS, SULFUR_MESH_INPUT_POLYGONS, 4},
    {"IndexedQuadSet", "index", NULL, SURFACE_FIELDS " index", SULFUR_MESH_INPUT_POLYGONS, 4},
    {"IndexedLineSet", "coordIndex", NULL, "coordIndex colorIndex colorPerVertex", SULFUR_MESH_INPUT_LINE_STRIP, 0},
    {"LineSet", NULL, "vertexCount", "vertexCount", SULFUR_MESH_INPUT_LINE_STRIP, 0},
    {"PointSet", NULL, NULL, "", SULFUR_MESH_INPUT_POINTS, 1},
};
#undef SURFACE_FIELDS

const struct x3d_geometry_type *x3d_internal_explicit_geometry(const char *type)
{
    for (size_t i = 0; i < sizeof(geometry_types) / sizeof(*geometry_types); ++i) {
        if (strcmp(type, geometry_types[i].name) == 0) {
            return &geometry_types[i];
        }
    }
    return NULL;
}

static const char *const property_names[] = {"coord", "normal", "color", "texCoord"};

static const char *const property_fields[] = {"point", "vector", "color", "point"};

static const char *const property_indices[] = {NULL, "normalIndex", "colorIndex", "texCoordIndex"};

sulfur_status x3d_internal_geometry_limit(struct conversion *conversion, const sulfur_x3d_node *node, const char *field,
    const char *reason)
{
    x3d_internal_conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, node, field, reason);
    return SULFUR_STATUS_INVALID_RANGE;
}

static sulfur_status geometry_properties(struct conversion *conversion, const sulfur_x3d_node *node, bool surface,
    bool allow_coordinates, struct x3d_property_input properties[static X3D_PROPERTY_COUNT])
{
    const sulfur_x3d_document *document = conversion->document;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child); child != NULL;
         child = sulfur_x3d_get_node(document, child->next_sibling)) {
        const char *type = child->type;
        unsigned kind;
        if (allow_coordinates && (strcmp(type, "Coordinate") == 0 || strcmp(type, "CoordinateDouble") == 0)) {
            kind = X3D_COORD;
        } else if (strcmp(type, "Color") == 0 || strcmp(type, "ColorRGBA") == 0) {
            kind = X3D_COLOR;
        } else if (surface && strcmp(type, "Normal") == 0) {
            kind = X3D_NORMAL;
        } else if (surface && (strcmp(type, "TextureCoordinate") == 0 || strcmp(type, "MultiTextureCoordinate") == 0)) {
            kind = X3D_TEXCOORD;
        } else if (strcmp(type,"FogCoordinate") == 0) {
            continue;
        } else {
            x3d_internal_unsupported(conversion, child, NULL, "Unsupported geometry property");
            continue;
        }
        const sulfur_x3d_node *resolved = x3d_internal_resolved_node(conversion, child, property_names[kind], true);
        if (resolved == NULL) {
            continue;
        }
        struct x3d_property_input *property = &properties[kind];
        if (property->node != NULL || property->texcoord_group != NULL) {
            return x3d_internal_invalid_field(conversion, child, "containerField", "Geometry has more than one property in this field");
        }
        if (kind == X3D_TEXCOORD && strcmp(resolved->type,"MultiTextureCoordinate") == 0) {
            property->texcoord_group = resolved;
            x3d_internal_inspect_fields(conversion,resolved,"");
            const sulfur_x3d_node *first = sulfur_x3d_get_node(document,resolved->first_child);
            if (first == NULL) continue;
            if (strcmp(first->type,"TextureCoordinate") != 0) {
                x3d_internal_unsupported(conversion,first,NULL,"Unsupported texture coordinate set");
                continue;
            }
            resolved = x3d_internal_resolved_node(conversion,first,"texCoord",true);
            if (resolved == NULL) continue;
        }
        property->node = resolved;
        if (kind == X3D_TEXCOORD && !x3d_internal_version_four(conversion) &&
            sulfur_x3d_find_field(document, resolved->id, "mapping") != NULL) {
            return x3d_internal_invalid_field(conversion, resolved, "mapping", "TextureCoordinate.mapping requires X3D 4.0");
        }
        x3d_internal_inspect_fields(conversion, resolved, kind == X3D_TEXCOORD ? "point mapping" : property_fields[kind]);
        x3d_internal_inspect_children(conversion, resolved);
        property->values = kind == X3D_COORD && conversion->edited_points != NULL ? conversion->edited_points :
            sulfur_x3d_find_field(document, resolved->id, property_fields[kind]);
        if (property->values != NULL && property->values->count > X3D_GEOMETRY_ITEMS) {
            return x3d_internal_geometry_limit(conversion, resolved, property_fields[kind], "Geometry attribute exceeds the item limit");
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static uint32_t attribute_count(const struct x3d_property_input *property)
{
    return property->values == NULL ? 0 : (uint32_t)property->values->count;
}

static sulfur_status geometry_indices(struct conversion *conversion, const sulfur_x3d_node *node,
    const sulfur_x3d_field *index, struct x3d_property_input *property)
{
    if (property->index == NULL || property->index->count == 0) {
        property->index = NULL;
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_x3d_field *attribute = property->index;
    if (property->node == NULL) {
        return x3d_internal_invalid_field(conversion, node, attribute->name, "Attribute indices require an authored property");
    }
    if (attribute->count > X3D_GEOMETRY_ITEMS) {
        return x3d_internal_geometry_limit(conversion, node, attribute->name, "Geometry index count exceeds the item limit");
    }
    if (property->per_vertex && attribute->count < index->count) {
        return x3d_internal_invalid_field(conversion, node, attribute->name, "Too few indices for the coordinate corners");
    }
    for (size_t i = 0; i < attribute->count; ++i) {
        const int32_t value = attribute->value.integers[i];
        if (property->per_vertex && i < index->count &&
            (value == -1) != (index->value.integers[i] == -1)) {
            return x3d_internal_invalid_field(conversion, node, attribute->name, "Attribute separators must match coordIndex");
        }
        if ((value < 0 || (uint32_t)value >= attribute_count(property)) &&
            !(property->per_vertex && value == -1)) {
            return x3d_internal_invalid_field(conversion, node, attribute->name, "Attribute index is out of range");
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status geometry_topology(struct conversion *conversion, const sulfur_x3d_node *node,
    const struct x3d_geometry_type *type, struct x3d_property_input properties[static X3D_PROPERTY_COUNT],
    struct x3d_topology_input *out)
{
    const sulfur_x3d_document *document = conversion->document;
    const bool polygons = type->topology == SULFUR_MESH_INPUT_POLYGONS;
    const bool split = type->face_size == 0;
    const bool lines = type->topology == SULFUR_MESH_INPUT_LINE_STRIP;
    const bool closed_faces = polygons && split;
    const sulfur_x3d_field *index = conversion->edited_indices != NULL ? conversion->edited_indices :
        type->index == NULL ? NULL : sulfur_x3d_find_field(document, node->id, type->index);
    const sulfur_x3d_field *counts = type->counts == NULL ? NULL : sulfur_x3d_find_field(document, node->id, type->counts);
    const uint32_t positions = attribute_count(&properties[X3D_COORD]);
    const size_t available = type->index != NULL ? (index == NULL ? 0 : index->count) : positions;
    const uint32_t minimum = lines ? 2 : 3;
    const char *field = type->index != NULL ? type->index : type->counts;
    if (available > X3D_GEOMETRY_ITEMS || (counts != NULL && counts->count > X3D_GEOMETRY_ITEMS)) {
        return x3d_internal_geometry_limit(conversion, node, field, "Geometry index count exceeds the item limit");
    }
    const size_t raw_count = split ? available : available - available % type->face_size;
    for (unsigned kind = X3D_NORMAL; kind < X3D_PROPERTY_COUNT; ++kind) {
        struct x3d_property_input *property = &properties[kind];
        if (property->per_vertex && property->index != NULL && property->index->count != 0 && index == NULL) {
            return x3d_internal_invalid_field(conversion, node, property->index->name, "Attribute indices require coordIndex");
        }
        sulfur_status status = geometry_indices(conversion, node, index, property);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (property->index != NULL) {
            const size_t count = property->per_vertex ? raw_count : property->index->count;
            property->packed_indices = calloc(count, sizeof(*property->packed_indices));
            if (count != 0 && property->packed_indices == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            if (!property->per_vertex) {
                for (size_t i = 0; i < count; ++i) {
                    property->packed_indices[i] = (uint32_t)property->index->value.integers[i];
                }
            }
        }
    }
    if (raw_count != 0) {
        out->vertices = malloc(raw_count * sizeof(*out->vertices));
        const size_t max_runs = polygons && !split ? raw_count / type->face_size :
            counts != NULL ? counts->count : split && index != NULL ? raw_count / (minimum + 1) + 1 : 0;
        out->sizes = max_runs == 0 ? NULL : malloc(max_runs * sizeof(*out->sizes));
        if (out->vertices == NULL || (max_runs != 0 && out->sizes == NULL)) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    uint32_t first = 0;
    for (size_t i = 0; i < raw_count; ++i) {
        const int32_t value = index == NULL ? (int32_t)i : index->value.integers[i];
        if (value < 0 && !(split && value == -1)) {
            return x3d_internal_invalid_field(conversion, node, field, "Invalid negative coordinate index");
        }
        if (value >= 0) {
            if ((uint32_t)value >= positions) {
                return x3d_internal_invalid_field(conversion, node, field, "Coordinate index is out of range");
            }
            out->vertices[out->count] = (uint32_t)value;
            for (unsigned kind = X3D_NORMAL; kind < X3D_PROPERTY_COUNT; ++kind) {
                struct x3d_property_input *property = &properties[kind];
                if (property->per_vertex && property->index != NULL) {
                    property->packed_indices[out->count] = (uint32_t)property->index->value.integers[i];
                }
            }
            ++out->count;
        }
        if (!split || index == NULL || (value != -1 && i + 1 < raw_count)) {
            continue;
        }
        if (polygons && out->count-first > X3D_POLYGON_CORNERS+1U)
            return x3d_internal_geometry_limit(conversion,node,field,"Polygon exceeds the corner limit");
        const uint32_t size = out->count - first;
        if (size < minimum) {
            return x3d_internal_invalid_field(conversion, node, field, "Empty or undersized polygon, strip, fan or polyline");
        }
        if (polygons && size > X3D_POLYGON_CORNERS &&
            !(closed_faces && size == X3D_POLYGON_CORNERS + 1U &&
              out->vertices[first] == out->vertices[out->count - 1U])) {
            return x3d_internal_geometry_limit(conversion, node, field, "Polygon exceeds the corner limit");
        }
        out->sizes[out->runs++] = size;
        out->largest_run = out->largest_run > size ? out->largest_run : size;
        out->faces += polygons ? 1 : size - minimum + 1;
        first = out->count;
    }
    if (counts != NULL) {
        uint32_t consumed = 0;
        for (size_t i = 0; i < counts->count; ++i) {
            const int32_t size = counts->value.integers[i];
            if (size < (int32_t)minimum || (uint32_t)size > out->count - consumed) {
                return x3d_internal_invalid_field(conversion, node, field, "Run count is too small or exceeds the available coordinates");
            }
            consumed += (uint32_t)size;
            out->sizes[out->runs++] = (uint32_t)size;
            out->largest_run = out->largest_run > (uint32_t)size ? out->largest_run : (uint32_t)size;
            out->faces += (uint32_t)size - minimum + 1;
        }
        out->count = consumed;
    } else if (type->counts != NULL) {
        out->count = 0;
    }
    if (type->face_size != 0) {
        out->faces = out->count / type->face_size;
        if (polygons) {
            for (uint32_t i = 0; i < out->faces; ++i) {
                out->sizes[i] = type->face_size;
            }
            out->runs = out->faces;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec3d x3d_internal_coordinate_value(const double *values)
{
    return (sulfur_vec3d){values[0], values[1], values[2]};
}

static sulfur_status rebased_positions(struct conversion *conversion, const struct x3d_topology_input *topology,
    const struct x3d_property_input *property, struct x3d_mesh *mesh)
{
    const sulfur_status status = sulfur_mesh_rebase_f64_to_f32(property->values->value.numbers,
        attribute_count(property), topology->vertices, topology->count, &mesh->origin, property->data);
    if (status == SULFUR_STATUS_SUCCESS) {
        mesh->rebased = true;
    } else if (status == SULFUR_STATUS_INVALID_RANGE || status == SULFUR_STATUS_INVALID_ARGUMENT) {
        return x3d_internal_invalid_field(conversion, property->node, "point", status == SULFUR_STATUS_INVALID_RANGE ?
            "CoordinateDouble local range exceeds FP32 mesh positions" : "Distinct CoordinateDouble points collapse in FP32");
    }
    return status;
}

static sulfur_status pack_geometry_property(struct conversion *conversion, const sulfur_x3d_node *node, unsigned kind,
    const struct x3d_topology_input *topology, uint32_t face_count, struct x3d_property_input *property,
    struct x3d_mesh *mesh)
{
    if (property->node == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const uint32_t count = attribute_count(property);
    const uint32_t index_count = property->index == NULL ? 0 : property->per_vertex ? topology->count : face_count;
    if (kind != X3D_COORD && !property->per_vertex &&
        (property->index == NULL ? count : property->index->count) < face_count) {
        return x3d_internal_invalid_field(conversion, node, property_names[kind], "Too few attributes for the faces or polylines");
    }
    if (kind != X3D_COORD && property->per_vertex && property->index == NULL) {
        for (uint32_t i = 0; i < topology->count; ++i) {
            if (topology->vertices[i] >= count) {
                if (kind == X3D_TEXCOORD && conversion->composition->config->recover_malformed_assets) {
                    x3d_internal_conversion_warning(conversion,node,"texCoord", "Generated texture coordinates because the authored array was too short",
                        SULFUR_X3D_DIAGNOSTIC_FIELD, true);
                    property->node = NULL;
                    return SULFUR_STATUS_SUCCESS;
                }
                return x3d_internal_invalid_field(conversion, node, property_names[kind], "Too few attributes for the referenced coordinates");
            }
        }
    }
    const size_t strides[] = {sizeof(sulfur_vec3f), sizeof(sulfur_vec3f), sizeof(sulfur_vec4f), sizeof(sulfur_vec2f)};
    property->data = calloc(count, strides[kind]);
    if (property->data == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    property->attribute = (sulfur_mesh_attribute){.data = property->data, .byte_count = count * strides[kind],
        .stride = strides[kind], .count = count,
        .rate = !property->per_vertex ? SULFUR_MESH_ATTRIBUTE_FACE :
            index_count != 0 ? SULFUR_MESH_ATTRIBUTE_CORNER : SULFUR_MESH_ATTRIBUTE_VERTEX,
        .indices = property->packed_indices, .index_count = index_count};
    if (kind == X3D_COORD && property->values->type == SULFUR_X3D_MFVEC3D) {
        if (conversion->edited_origin == NULL) {
            return rebased_positions(conversion, topology, property, mesh);
        }
        mesh->origin = *conversion->edited_origin;
        mesh->rebased = true;
    }
    const unsigned tuple = property->values->tuple_size;
    for (uint32_t i = 0; i < count; ++i) {
        const double *value = property->values->value.numbers + (size_t)i * tuple;
        switch (kind) {
        case X3D_COORD: {
            const sulfur_vec3f point = {(float)(value[0] - mesh->origin.x),
                (float)(value[1] - mesh->origin.y), (float)(value[2] - mesh->origin.z)};
            if (!isfinite(point.x) || !isfinite(point.y) || !isfinite(point.z)) {
                return x3d_internal_invalid_field(conversion, property->node, "point", "Coordinate exceeds the finite FP32 mesh range");
            }
            ((sulfur_vec3f *)property->data)[i] = point;
            break;
        }
        case X3D_NORMAL: {
            sulfur_vec3d normal;
            if (sulfur_vec3d_normalize(x3d_internal_coordinate_value(value), &normal) != SULFUR_STATUS_SUCCESS) {
                return x3d_internal_invalid_field(conversion, property->node, "vector", "Normal must be finite and nonzero");
            }
            ((sulfur_vec3f *)property->data)[i] = (sulfur_vec3f){(float)normal.x, (float)normal.y, (float)normal.z};
            break;
        }
        case X3D_COLOR:
            ((sulfur_vec4f *)property->data)[i] =
                (sulfur_vec4f){(float)value[0], (float)value[1], (float)value[2], tuple == 4 ? (float)value[3] : 1};
            break;
        case X3D_TEXCOORD:
            ((sulfur_vec2f *)property->data)[i] = (sulfur_vec2f){(float)value[0], (float)value[1]};
            break;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status additional_texcoords(struct conversion *conversion, const sulfur_x3d_node *node,
    const struct x3d_topology_input *topology, const struct x3d_property_input *primary, struct x3d_mesh *mesh,
    sulfur_mesh_input_attribute_set **sets, uint32_t *count)
{
    if (primary->texcoord_group == NULL) return SULFUR_STATUS_SUCCESS;
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_node *first = sulfur_x3d_get_node(document,primary->texcoord_group->first_child);
    uint32_t capacity = 0;
    for (const sulfur_x3d_node *child = first != NULL ? sulfur_x3d_get_node(document,first->next_sibling) : NULL;
        child != NULL; child = sulfur_x3d_get_node(document,child->next_sibling)) {
        ++capacity;
    }
    if (capacity == 0) return SULFUR_STATUS_SUCCESS;
    const size_t limit = 256U << 20;
    if (capacity > limit/sizeof(**sets)) return SULFUR_STATUS_INVALID_RANGE;
    size_t bytes = (size_t)capacity*sizeof(**sets);
    *sets = calloc(capacity,sizeof(**sets));
    if (*sets == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    const sulfur_x3d_node *child = sulfur_x3d_get_node(document,first->next_sibling);
    for (uint32_t i = 1; child != NULL; ++i, child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (strcmp(child->type,"TextureCoordinate") != 0) {
            x3d_internal_unsupported(conversion,child,NULL,"Unsupported texture coordinate set");
            continue;
        }
        const sulfur_x3d_node *source = x3d_internal_resolved_node(conversion,child,"texCoord",true);
        if (source == NULL) continue;
        const sulfur_x3d_field *mapping = sulfur_x3d_find_field(document,source->id,"mapping");
        if (mapping != NULL && !x3d_internal_version_four(conversion)) {
            return x3d_internal_invalid_field(conversion,source,"mapping","TextureCoordinate.mapping requires X3D 4.0");
        }
        x3d_internal_inspect_fields(conversion,source,"point mapping");
        x3d_internal_inspect_children(conversion,source);
        struct x3d_property_input property = {.node = source,.per_vertex = true,.index = primary->index,
            .packed_indices = primary->packed_indices,.values = sulfur_x3d_find_field(document,source->id,"point")};
        const size_t values = property.values != NULL ? property.values->count : 0;
        if (values == 0 || values > X3D_GEOMETRY_ITEMS || values > (limit-bytes)/sizeof(sulfur_vec2f)) {
            return x3d_internal_geometry_limit(conversion,source,"point","Invalid additional texture coordinate count");
        }
        if (property.packed_indices != NULL) {
            for (uint32_t j = 0; j < topology->count; ++j) {
                if (property.packed_indices[j] >= values) {
                    return x3d_internal_invalid_field(conversion,source,"point","Texture coordinate index exceeds this set");
                }
            }
        }
        const sulfur_status status = pack_geometry_property(conversion,node,X3D_TEXCOORD,topology,
            topology->faces,&property,mesh);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(property.data);
            return status;
        }
        if (property.attribute.data != NULL) {
            (*sets)[(*count)++] = (sulfur_mesh_input_attribute_set){.kind = SULFUR_MESH_TEXCOORD,.set = i,
                .attribute = property.attribute,.name = mapping != NULL ? mapping->value.strings[0] : NULL};
            bytes += values*sizeof(sulfur_vec2f);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status default_polygon_texcoords(const struct x3d_topology_input *topology,
    const struct x3d_property_input *positions, struct x3d_property_input *texcoords)
{
    const sulfur_vec3f *points = positions->data;
    const uint32_t count = attribute_count(positions);
    sulfur_vec2f *uv = calloc(count, sizeof(*uv));
    if (uv == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_geometry_planar_texcoords_f32(points,count,topology->vertices,topology->count,uv);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(uv);
        return status;
    }
    texcoords->data = uv;
    texcoords->attribute = (sulfur_mesh_attribute){.data = uv, .count = count, .byte_count = count * sizeof(*uv)};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status apply_fog_depths(struct conversion *conversion, const sulfur_x3d_node *node, sulfur_mesh *mesh)
{
    const sulfur_x3d_node *fog = NULL;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child);
        child != NULL; child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
        if (strcmp(child->type,"FogCoordinate") != 0) continue;
        const sulfur_x3d_node *resolved = x3d_internal_resolved_node(conversion,child,"fogCoord",true);
        if (resolved == NULL) continue;
        if (fog != NULL) return x3d_internal_invalid_field(conversion,child,"containerField","Expected only one FogCoordinate");
        fog = resolved;
    }
    if (fog == NULL) return SULFUR_STATUS_SUCCESS;
    struct x3d_binding *binding = conversion->edited_geometry_binding != NULL ? conversion->edited_geometry_binding :
        &conversion->model->bindings[node->id];
    binding->published.fog_coord = fog->id;
    x3d_internal_inspect_fields(conversion,fog,"depth");
    x3d_internal_inspect_children(conversion,fog);
    const sulfur_x3d_field *depth = sulfur_x3d_find_field(conversion->document,fog->id,"depth");
    if (depth == NULL || depth->count == 0 || mesh == NULL) return SULFUR_STATUS_SUCCESS;
    if (depth->count > X3D_GEOMETRY_ITEMS) return x3d_internal_geometry_limit(conversion,fog,"depth","Too many fog coordinates");
    sulfur_mesh_mappings maps;
    sulfur_status status = sulfur_mesh_get_mappings(mesh,&maps);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (maps.attribute_origins == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    float *values = malloc((size_t)maps.vertex_count*sizeof(*values));
    if (values == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t i = 0; i < maps.vertex_count; ++i) {
        const uint32_t source = maps.attribute_origins[i].position;
        const double value = depth->value.numbers[source < depth->count ? source : depth->count-1];
        if (!(value >= 0 && value <= 1)) {
            status = x3d_internal_invalid_field(conversion,fog,"depth","Fog coordinates must be in [0,1]");
            break;
        }
        values[i] = (float)value;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_mesh_set_fog_depths(mesh,values,maps.vertex_count);
    free(values);
    return status;
}

static sulfur_status publish_geometry_attributes(struct conversion *conversion, const sulfur_x3d_node *node,
    bool surface, bool solid, const struct x3d_property_input properties[static X3D_PROPERTY_COUNT], struct x3d_mesh *mesh)
{
    sulfur_x3d_binding *binding = conversion->edited_geometry_binding != NULL ?
        &conversion->edited_geometry_binding->published : &conversion->model->bindings[node->id].published;
    binding->coord = properties[X3D_COORD].node != NULL ? properties[X3D_COORD].node->id : UINT32_MAX;
    binding->normal = properties[X3D_NORMAL].node != NULL ? properties[X3D_NORMAL].node->id : UINT32_MAX;
    binding->color = properties[X3D_COLOR].node != NULL ? properties[X3D_COLOR].node->id : UINT32_MAX;
    binding->texcoord = properties[X3D_TEXCOORD].node != NULL ? properties[X3D_TEXCOORD].node->id : UINT32_MAX;
    if (mesh->explicit_mesh == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_mesh_edit edit;
    const sulfur_status status = sulfur_mesh_get_edit(mesh->explicit_mesh, &edit);
    if (status == SULFUR_STATUS_SUCCESS) {
        mesh->asset = *sulfur_mesh_view(mesh->explicit_mesh);
        edit.sections[0].double_sided = surface && !solid;
        edit.sections[0].single_sided = surface && !edit.sections[0].double_sided;
        edit.sections[0].vertex_color_replaces_diffuse = mesh->asset.colors != NULL;
        edit.sections[0].vertex_alpha_replaces_opacity =
            properties[X3D_COLOR].values != NULL && properties[X3D_COLOR].values->tuple_size == 4;
        edit.sections[0].unlit_uses_emissive = !surface;
    }
    return status;
}

enum x3d_planar_type x3d_internal_planar_geometry(const char *name)
{
    static const char *const names[] = {"Arc2D", "ArcClose2D", "Circle2D", "Disk2D",
        "Polyline2D", "Polypoint2D", "Rectangle2D", "TriangleSet2D"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        if (strcmp(name, names[i]) == 0) return i + 1;
    }
    return X3D_PLANAR_NONE;
}

static size_t generated_geometry_budget(const struct conversion *conversion)
{
    return conversion->composition->config->composition.max_geometry_bytes -
        conversion->composition->geometry_bytes - conversion->model->geometry_bytes;
}

static sulfur_status build_generated_geometry(struct conversion *conversion, const sulfur_x3d_node *node,
    const sulfur_mesh_batch *batch, bool surface, struct x3d_mesh *mesh)
{
    const size_t budget = generated_geometry_budget(conversion);
    if (budget <= sizeof(*mesh)) {
        return x3d_internal_geometry_limit(conversion, node, NULL, "Generated geometry exceeds the composition limit");
    }
    const sulfur_mesh_build_options options = {.limits = {.max_indices = X3D_GEOMETRY_ITEMS,
        .max_retained_bytes = budget - sizeof(*mesh), .max_temporary_bytes = 256U << 20},
        .normals = SULFUR_MESH_NORMAL_KEEP, .deduplication = SULFUR_MESH_DEDUP_SOURCE,
        .preserve_position_ids = true, .retain_attribute_origins = true, .reject_degenerate_primitives = true};
    sulfur_status status = sulfur_mesh_build(batch, &options, NULL, 0, NULL, 0, &mesh->explicit_mesh);
    if (status == SULFUR_STATUS_SUCCESS) {
        struct x3d_property_input properties[X3D_PROPERTY_COUNT] = {0};
        status = publish_geometry_attributes(conversion, node, surface, mesh->solid, properties, mesh);
    } else if (status == SULFUR_STATUS_INVALID_RANGE) {
        status = x3d_internal_geometry_limit(conversion, node, NULL, "Generated geometry exceeds mesh limits or coordinate precision");
    }
    return status;
}

static sulfur_status planar_vertices(struct conversion *conversion, const sulfur_x3d_node *node,
    enum x3d_planar_type type, struct x3d_mesh *mesh)
{
    const bool triangles = type == X3D_TRIANGLE_SET_2D;
    const bool points = type == X3D_POLYPOINT_2D;
    const char *field = triangles ? "vertices" : points ? "point" : "lineSegments";
    x3d_internal_inspect_fields(conversion, node, triangles ? "vertices solid" : field);
    const sulfur_x3d_field *data = sulfur_x3d_find_field(conversion->document, node->id, field);
    size_t count = data != NULL ? data->count : 0;
    if (triangles) count -= count % 3;
    if (count < (points ? 1U : 2U)) return SULFUR_STATUS_SUCCESS;
    if (count > X3D_GEOMETRY_ITEMS / (triangles || points ? 1U : 2U) ||
        count > generated_geometry_budget(conversion) / sizeof(sulfur_vec3f)) {
        return x3d_internal_geometry_limit(conversion, node, field, "Planar coordinates exceed the geometry limit");
    }
    sulfur_vec3f *positions = calloc(count, sizeof(*positions));
    sulfur_vec2f *uv = triangles ? calloc(count, sizeof(*uv)) : NULL;
    uint32_t *indices = triangles ? calloc(count, sizeof(*indices)) : NULL;
    if (positions == NULL || (triangles && (uv == NULL || indices == NULL))) {
        free(indices);
        free(uv);
        free(positions);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0; i < count; ++i) {
        positions[i] = (sulfur_vec3f){(float)data->value.numbers[2 * i], (float)data->value.numbers[2 * i + 1], 0};
    }
    uint32_t corners = (uint32_t)count;
    sulfur_status status = triangles ? sulfur_geometry_planar_triangles_xy_f32(positions, (uint32_t)count,
        uv, indices, &corners) : SULFUR_STATUS_SUCCESS;
    const sulfur_vec3f normal = {0, 0, 1};
    const sulfur_mesh_batch batch = {.positions = {positions, count * sizeof(*positions), .count = (uint32_t)count},
        .normals = {triangles ? &normal : NULL, sizeof(normal), .count = triangles, .rate = SULFUR_MESH_ATTRIBUTE_CONSTANT},
        .texcoords = {uv, count * sizeof(*uv), .count = triangles ? (uint32_t)count : 0},
        .topology = triangles ? SULFUR_MESH_INPUT_TRIANGLES : points ? SULFUR_MESH_INPUT_POINTS : SULFUR_MESH_INPUT_LINE_STRIP,
        .vertices = indices, .corner_count = corners, .material = UINT32_MAX};
    if (status == SULFUR_STATUS_SUCCESS && corners != 0) {
        status = build_generated_geometry(conversion, node, &batch, triangles, mesh);
    }
    free(indices);
    free(uv);
    free(positions);
    return status;
}

static sulfur_status planar_circular(struct conversion *conversion, const sulfur_x3d_node *node,
    enum x3d_planar_type type, struct x3d_mesh *mesh)
{
    enum { TURN_SEGMENTS = 128 };
    const double turn = 2 * SULFUR_MATH_PI_F64;
    const bool disk = type == X3D_DISK_2D, closed_arc = type == X3D_ARC_CLOSE_2D;
    x3d_internal_inspect_fields(conversion, node, disk ? "innerRadius outerRadius solid" :
        closed_arc ? "radius startAngle endAngle closureType solid" :
        type == X3D_ARC_2D ? "radius startAngle endAngle" : "radius");
    const char *radius_field = disk ? "outerRadius" : "radius";
    const double radius = x3d_internal_document_number(conversion, node, radius_field, 1);
    const double inner = disk ? x3d_internal_document_number(conversion, node, "innerRadius", 0) : 0;
    if (!(radius >= 1e-12f && radius <= 1e12f)) {
        return x3d_internal_invalid_field(conversion, node, radius_field, "Radius is outside the supported positive range");
    }
    if (!(inner >= 0 && inner <= radius) || (inner != 0 && inner < 1e-12f)) {
        return x3d_internal_invalid_field(conversion, node, "innerRadius", "Inner radius must be within the disk radius range");
    }
    const bool arc = closed_arc || type == X3D_ARC_2D;
    const sulfur_x3d_field *from = sulfur_x3d_find_field(conversion->document, node->id, "startAngle");
    const sulfur_x3d_field *to = sulfur_x3d_find_field(conversion->document, node->id, "endAngle");
    const double start = from != NULL ? from->value.numbers[0] * conversion->angle_unit : 0;
    const double end = to != NULL ? to->value.numbers[0] * conversion->angle_unit : turn / 4;
    const double difference = end - start;
    if (!isfinite(difference)) return x3d_internal_invalid_field(conversion, node, "endAngle", "Arc angle must be finite");
    double sweep = arc && difference != 0 && fabs(difference) < turn ? difference : turn;
    if (sweep < 0) sweep += turn;
    const bool full = sweep >= turn - 1e-6;
    if (full) sweep = turn;
    const uint32_t segments = (uint32_t)fmax(closed_arc ? 3 : 1, ceil(sweep / turn * TURN_SEGMENTS - 1e-5));
    const sulfur_x3d_field *closure = sulfur_x3d_find_field(conversion->document, node->id, "closureType");
    const bool chord = closure != NULL && strcmp(closure->value.strings[0], "CHORD") == 0;
    if (closure != NULL && !chord && strcmp(closure->value.strings[0], "PIE") != 0) {
        return x3d_internal_invalid_field(conversion, node, "closureType", "Expected PIE or CHORD");
    }
    if ((disk && (float)inner < (float)radius) || (closed_arc && (!chord || full) && sweep >= 1e-7)) {
        const double first = arc ? remainder(start, turn) : 0;
        const sulfur_primitive_disk_desc sector = {.inner_radius = (float)inner, .outer_radius = (float)radius,
            .radial_segments = 1, .angular_segments = segments, .start_angle = first, .end_angle = first + sweep};
        return sulfur_primitive_disk_xy(&sector, NULL, &mesh->primitive);
    }

    sulfur_vec2f uv[TURN_SEGMENTS + 2];
    sulfur_vec3f positions[TURN_SEGMENTS + 2];
    uint32_t count;
    const sulfur_status status = sulfur_geometry_circle_arc_xy_f32((float)radius, arc ? start : 0, sweep, segments,
        closed_arc && !chord, positions, closed_arc ? uv : NULL, TURN_SEGMENTS + 2, &count);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_vec3f normal = {0, 0, 1};
    const sulfur_mesh_batch batch = {.positions = {positions, count * sizeof(*positions), .count = count},
        .normals = {closed_arc ? &normal : NULL, sizeof(normal), .count = closed_arc, .rate = SULFUR_MESH_ATTRIBUTE_CONSTANT},
        .texcoords = {closed_arc ? uv : NULL, count * sizeof(*uv), .count = closed_arc ? count : 0},
        .topology = closed_arc ? SULFUR_MESH_INPUT_POLYGONS : full ? SULFUR_MESH_INPUT_LINE_LOOP : SULFUR_MESH_INPUT_LINE_STRIP,
        .corner_count = count, .polygon_sizes = closed_arc ? &count : NULL, .polygon_count = closed_arc,
        .material = UINT32_MAX};
    return build_generated_geometry(conversion, node, &batch, closed_arc, mesh);
}

static sulfur_status planar_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    enum x3d_planar_type type, struct x3d_mesh *mesh)
{
    x3d_internal_inspect_children(conversion, node);
    mesh->geometry_type = node->type;
    const sulfur_x3d_field *solid = sulfur_x3d_find_field(conversion->document, node->id, "solid");
    mesh->solid = solid != NULL && solid->value.boolean;
    if (type == X3D_RECTANGLE_2D) {
        x3d_internal_inspect_fields(conversion, node, "size solid");
        const sulfur_x3d_field *size = sulfur_x3d_find_field(conversion->document, node->id, "size");
        const float width = size != NULL ? (float)size->value.numbers[0] : 2;
        const float height = size != NULL ? (float)size->value.numbers[1] : 2;
        if (!(width >= 1e-12f && width <= 1e12f && height >= 1e-12f && height <= 1e12f)) {
            return x3d_internal_invalid_field(conversion, node, "size", "Rectangle dimensions are outside the supported positive range");
        }
        const sulfur_primitive_plane_desc desc = {.width = width, .height = height, .x_segments = 1, .y_segments = 1,
            .normal = {0, 0, 1}, .up = {0, 1, 0}};
        return sulfur_primitive_plane(&desc, NULL, &mesh->primitive);
    }
    return type <= X3D_DISK_2D ? planar_circular(conversion, node, type, mesh) : planar_vertices(conversion, node, type, mesh);
}

static void report_polygon(uint32_t face, const sulfur_polygon_result *result, bool omitted, void *user)
{
    if ((result->failure == SULFUR_POLYGON_VALID && !result->removed_closing_vertex) ||
        result->failure == SULFUR_POLYGON_CANCELLED) {
        return;
    }
    struct x3d_polygon_report *report = user;
    char reason[192];
    snprintf(reason, sizeof(reason), "Face %u %s%s", face + 1U, omitted ? "omitted: " : "",
        result->failure == SULFUR_POLYGON_VALID ? "recovered by removing its redundant closing corner" :
            sulfur_polygon_failure_string(result->failure));
    if (omitted) {
        x3d_internal_conversion_warning(report->conversion, report->node, "coordIndex", reason, SULFUR_X3D_DIAGNOSTIC_FIELD, false);
    } else if (result->failure == SULFUR_POLYGON_VALID) {
        sulfur_x3d_document_diagnostic diagnostic;
        x3d_internal_conversion_diagnostic(&diagnostic, SULFUR_X3D_DIAGNOSTIC_FIELD, report->node, "coordIndex", reason);
        x3d_internal_diagnostic_source_at(&diagnostic, report->conversion->document, report->node);
        diagnostic.recovered = true;
        x3d_internal_record_diagnostic(report->conversion->model, &diagnostic);
    } else {
        const bool resource = result->failure == SULFUR_POLYGON_WORK_LIMIT ||
            result->failure == SULFUR_POLYGON_MEMORY_LIMIT || result->failure == SULFUR_POLYGON_ALLOCATION_FAILED ||
            result->failure == SULFUR_POLYGON_INDEX_CAPACITY;
        x3d_internal_conversion_diagnostic(report->conversion->diagnostic, resource ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
            SULFUR_X3D_DIAGNOSTIC_FIELD, report->node, "coordIndex", reason);
        if (report->conversion->diagnostic != NULL) {
            x3d_internal_diagnostic_source_at(report->conversion->diagnostic, report->conversion->document, report->node);
        }
        report->failed = true;
    }
}

static bool conversion_cancelled(void *user)
{
    return x3d_internal_composition_status(user) != SULFUR_STATUS_SUCCESS;
}

static bool geometry_field_has_route(const sulfur_x3d_document *document,const sulfur_x3d_node *node,const char *name)
{
    if (node == NULL || node->def == NULL || name == NULL) return false;
    const uint32_t scope = x3d_document_name_scope(document,node->id);
    const uint32_t count = sulfur_x3d_get_info(document)->node_count;
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_x3d_node *statement = sulfur_x3d_get_node(document,i);
        if (strcmp(statement->type,"ROUTE") != 0 || x3d_document_name_scope(document,i) != scope) continue;
        const sulfur_x3d_field *target = sulfur_x3d_find_field(document,i,"toNode");
        const sulfur_x3d_field *field = sulfur_x3d_find_field(document,i,"toField");
        if (target != NULL && field != NULL && strcmp(target->raw,node->def) == 0) {
            const char *to = strncmp(field->raw,"set_",4) == 0 ? field->raw+4 : field->raw;
            if (strcmp(to,name) == 0) return true;
        }
    }
    return false;
}

static bool coordinate_requires_script(const sulfur_x3d_document *document,const sulfur_x3d_node *coordinate)
{
    return geometry_field_has_route(document,coordinate,"point");
}

sulfur_status x3d_internal_explicit_mesh_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    const struct x3d_geometry_type *type, struct x3d_mesh *mesh)
{
    const bool polygons = type->topology == SULFUR_MESH_INPUT_POLYGONS;
    const bool ifs = polygons && type->face_size == 0;
    const bool lines = type->topology == SULFUR_MESH_INPUT_LINE_STRIP;
    const bool surface = !lines && type->topology != SULFUR_MESH_INPUT_POINTS;
    struct x3d_property_input properties[X3D_PROPERTY_COUNT] = {0};
    struct x3d_topology_input topology = {0};
    x3d_internal_inspect_fields(conversion, node, type->fields);
    sulfur_status status = geometry_properties(conversion, node, surface, true, properties);
    for (unsigned kind = 0; kind < X3D_PROPERTY_COUNT; ++kind) {
        properties[kind].per_vertex = true;
    }
    const bool vertex_normals = x3d_internal_document_boolean(conversion, node, "normalPerVertex");
    properties[X3D_NORMAL].per_vertex = !polygons || vertex_normals;
    properties[X3D_COLOR].per_vertex = !(polygons || (lines && type->index != NULL)) ||
        x3d_internal_document_boolean(conversion, node, "colorPerVertex");
    if (ifs || (lines && type->index != NULL)) {
        for (unsigned kind = X3D_NORMAL; kind < X3D_PROPERTY_COUNT; ++kind) {
            if (ifs || kind == X3D_COLOR) {
                properties[kind].index = sulfur_x3d_find_field(conversion->document, node->id, property_indices[kind]);
            }
        }
    }
    const bool runtime_build = conversion->edited_geometry_binding != NULL;
    mesh->animated_polygon = ifs && (runtime_build ||
        (conversion->composition->config->allow_nonplanar_polygons &&
         coordinate_requires_script(conversion->document,properties[X3D_COORD].node)));
    mesh->reverse_winding = surface && !x3d_internal_document_boolean(conversion, node, "ccw");
    mesh->script_geometry = !runtime_build &&
        (ifs || lines || strcmp(type->name,"IndexedTriangleFanSet") == 0 ||
            strcmp(type->name,"IndexedTriangleStripSet") == 0) &&
        type->index != NULL && properties[X3D_COORD].node != NULL &&
        strcmp(properties[X3D_COORD].node->type,"Coordinate") == 0 &&
        (geometry_field_has_route(conversion->document,node,type->index) ||
            ((lines || attribute_count(&properties[X3D_COORD]) == 0) &&
                coordinate_requires_script(conversion->document,properties[X3D_COORD].node)));
    if (status == SULFUR_STATUS_SUCCESS && !mesh->script_geometry && !runtime_build &&
        x3d_document_dependency_depth(conversion->document,node->id) != 0 &&
        attribute_count(&properties[X3D_COORD]) == 0 &&
        coordinate_requires_script(conversion->document,properties[X3D_COORD].node)) {
        x3d_internal_conversion_warning(conversion,node,type->index,"Prototype geometry requires coordinate data from Script",
            SULFUR_X3D_DIAGNOSTIC_DEFERRED_EXECUTION, false);
    } else if (status == SULFUR_STATUS_SUCCESS &&
        (!mesh->script_geometry || attribute_count(&properties[X3D_COORD]) != 0)) {
        status = geometry_topology(conversion, node, type, properties, &topology);
    }
    const uint32_t face_count = lines ? topology.runs : topology.faces;
    const double pi = 3.141592653589793;
    const bool shared_surface_vertices = type->index != NULL || type->face_size == 0;
    const double crease = ifs ? x3d_internal_document_number(conversion, node, "creaseAngle", 0) :
        vertex_normals && shared_surface_vertices ? pi : 0;
    if (status == SULFUR_STATUS_SUCCESS && crease < 0) {
        status = x3d_internal_invalid_field(conversion, node, "creaseAngle", "Crease angle must be nonnegative");
    }
    const uint64_t available_bytes = conversion->composition->config->composition.max_geometry_bytes -
        conversion->composition->geometry_bytes - conversion->model->geometry_bytes;
    if (status == SULFUR_STATUS_SUCCESS && topology.count != 0 && available_bytes <= sizeof(*mesh)) {
        status = x3d_internal_geometry_limit(conversion, node, NULL, "Generated X3D geometry exceeds the composition limit");
    }
    sulfur_mesh_input_attribute_set *sets = NULL;
    uint32_t set_count = 0;
    if (status == SULFUR_STATUS_SUCCESS && topology.count != 0) {
        for (unsigned kind = 0; kind < X3D_PROPERTY_COUNT && status == SULFUR_STATUS_SUCCESS; ++kind) {
            status = pack_geometry_property(conversion, node, kind, &topology, face_count, &properties[kind], mesh);
        }
        if (status == SULFUR_STATUS_SUCCESS && surface && properties[X3D_TEXCOORD].node == NULL) {
            status = default_polygon_texcoords(&topology, &properties[X3D_COORD], &properties[X3D_TEXCOORD]);
        }
        if (status == SULFUR_STATUS_SUCCESS && lines && (mesh->script_geometry || runtime_build ||
            conversion->composition->config->recover_malformed_assets ||
            x3d_document_dependency_depth(conversion->document,node->id) != 0)) {
            const sulfur_vec3f *points = properties[X3D_COORD].attribute.data;
            const sulfur_vec3f first = points[topology.vertices[0]];
            bool collapsed = true;
            for (uint32_t i = 1; i < topology.count && collapsed; ++i) {
                const sulfur_vec3f next = points[topology.vertices[i]];
                collapsed = first.x == next.x && first.y == next.y && first.z == next.z;
            }
            if (collapsed) {
                if (!mesh->script_geometry && !runtime_build)
                    x3d_internal_conversion_warning(conversion,node,type->index, "Line geometry has no nonzero segments in the authored state",
                        SULFUR_X3D_DIAGNOSTIC_FIELD, false);
                topology.count = 0;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && topology.count != 0) {
            status = additional_texcoords(conversion,node,&topology,&properties[X3D_TEXCOORD],mesh,&sets,&set_count);
        }
        if (status == SULFUR_STATUS_SUCCESS && topology.count != 0) {
            sulfur_mesh_batch batch = {.positions = properties[X3D_COORD].attribute,
                .normals = properties[X3D_NORMAL].attribute, .colors = properties[X3D_COLOR].attribute,
                .texcoords = properties[X3D_TEXCOORD].attribute, .vertices = topology.vertices,
                .corner_count = topology.count, .polygon_sizes = polygons ? topology.sizes : NULL,
                .polygon_count = polygons ? topology.runs : 0, .topology = type->topology, .material = UINT32_MAX,
                .attribute_sets = sets,.attribute_set_count = set_count,
                .reverse_winding = mesh->reverse_winding};
            if (!polygons && type->face_size == 0) {
                batch.run_sizes = topology.sizes;
                batch.run_count = topology.runs;
                batch.map_faces_to_runs = lines;
                if (batch.colors.data != NULL && batch.colors.rate == SULFUR_MESH_ATTRIBUTE_FACE) {
                    batch.colors.rate = SULFUR_MESH_ATTRIBUTE_RUN;
                }
            }
            const sulfur_x3d_config *config = conversion->composition->config;
            struct x3d_polygon_report polygon_report = {conversion, node, false};
            const sulfur_mesh_build_options options = {.limits = {.max_polygon_size = X3D_POLYGON_CORNERS + ifs,
                    .max_retained_bytes = (size_t)(available_bytes - sizeof(*mesh)), .max_temporary_bytes = 256U << 20},
                .normals = !surface || properties[X3D_NORMAL].node != NULL ? SULFUR_MESH_NORMAL_KEEP :
                    crease > 0 ? SULFUR_MESH_NORMAL_MISSING_SMOOTH : SULFUR_MESH_NORMAL_MISSING_FLAT,
                .crease_radians = fmin(crease, pi),
                .polygon_policy = config->allow_nonplanar_polygons ? SULFUR_POLYGON_NONPLANAR : SULFUR_POLYGON_PLANAR,
                .skip_invalid_polygon_faces = ifs && config->skip_invalid_polygon_faces,
                .recover_polygon_closure = ifs,
                .report_polygon = ifs ? report_polygon : NULL, .polygon_user = &polygon_report,
                .polygon_cancelled = conversion_cancelled, .polygon_cancel_user = conversion->composition,
                .deduplication = SULFUR_MESH_DEDUP_SOURCE, .combine_sections = true,
                .preserve_position_ids = true, .retain_attribute_origins = true};
            status = sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh->explicit_mesh);
            if (status == SULFUR_STATUS_RESOURCE_BUSY) {
                status = x3d_internal_composition_status(conversion->composition);
            }
            if (lines && status == SULFUR_STATUS_INVALID_ARGUMENT && conversion->composition->config->recover_malformed_assets) {
                x3d_internal_conversion_warning(conversion,node,type->index, "Skipped invalid line geometry",
                    SULFUR_X3D_DIAGNOSTIC_FIELD, false);
                status = SULFUR_STATUS_SUCCESS;
            }
            if (!polygon_report.failed && (status == SULFUR_STATUS_INVALID_ARGUMENT || status == SULFUR_STATUS_INVALID_RANGE)) {
                x3d_internal_conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_FIELD, node,
                    type->index != NULL ? type->index : type->counts,
                    polygons ? "Cannot build polygon mesh: check attribute indices and mesh limits" :
                    "Cannot build geometry: check degenerate elements, coordinate precision, and mesh limits");
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) status = apply_fog_depths(conversion,node,mesh->explicit_mesh);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_geometry_attributes(conversion, node, surface, x3d_internal_document_boolean(conversion, node, "solid"), properties, mesh);
        if (status == SULFUR_STATUS_SUCCESS && mesh->explicit_mesh == NULL && (mesh->script_geometry || runtime_build)) {
            mesh->sections[0] = (sulfur_mesh_section){.topology = lines ? SULFUR_MESH_LINES : SULFUR_MESH_TRIANGLES,
                .unlit_uses_emissive = !surface};
            mesh->asset.sections = mesh->sections;
            mesh->asset.section_count = 1;
        }
    }
    mesh->geometry_type = type->name;
    for (unsigned kind = 0; kind < X3D_PROPERTY_COUNT; ++kind) {
        free(properties[kind].data);
        free(properties[kind].packed_indices);
    }
    for (uint32_t set = 0; set < set_count; ++set) free((void *)sets[set].attribute.data);
    free(sets);
    free(topology.vertices);
    free(topology.sizes);
    return status;
}

static sulfur_status elevation_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    struct x3d_mesh *mesh)
{
    x3d_internal_inspect_fields(conversion, node, "ccw solid colorPerVertex normalPerVertex creaseAngle height xDimension zDimension xSpacing zSpacing");
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_field *x = sulfur_x3d_find_field(document, node->id, "xDimension");
    const sulfur_x3d_field *z = sulfur_x3d_find_field(document, node->id, "zDimension");
    const sulfur_x3d_field *height = sulfur_x3d_find_field(document, node->id, "height");
    const int32_t columns = x != NULL ? x->value.integers[0] : 0;
    const int32_t rows = z != NULL ? z->value.integers[0] : 0;
    if (columns < 0 || rows < 0) {
        return x3d_internal_invalid_field(conversion, node, columns < 0 ? "xDimension" : "zDimension",
            "Grid dimensions must be nonnegative");
    }
    const float spacing_x = x3d_internal_document_number(conversion, node, "xSpacing", 1);
    const float spacing_z = x3d_internal_document_number(conversion, node, "zSpacing", 1);
    if (!(spacing_x > 0 && spacing_z > 0)) {
        return x3d_internal_invalid_field(conversion, node, !(spacing_x > 0) ? "xSpacing" : "zSpacing",
            "Grid spacing must be greater than zero");
    }
    const double crease = x3d_internal_document_number(conversion, node, "creaseAngle", 0) * conversion->angle_unit;
    if (!isfinite(crease) || crease < 0) {
        return x3d_internal_invalid_field(conversion, node, "creaseAngle", "Crease angle must be finite and nonnegative");
    }
    struct x3d_property_input properties[X3D_PROPERTY_COUNT] = {0};
    sulfur_status status = geometry_properties(conversion, node, true, false, properties);
    if (status != SULFUR_STATUS_SUCCESS || columns < 2 || rows < 2) {
        return status;
    }
    const uint64_t count = (uint64_t)columns * (uint32_t)rows;
    const uint64_t cells = (uint64_t)(columns - 1) * (uint32_t)(rows - 1);
    if (count > X3D_GEOMETRY_ITEMS || cells * 6 > X3D_GEOMETRY_ITEMS) {
        return x3d_internal_geometry_limit(conversion, node, "height", "Grid exceeds the geometry item limit");
    }
    if (height == NULL || height->count != count) {
        return x3d_internal_invalid_field(conversion, node, "height", "Height count must match xDimension times zDimension");
    }
    const size_t available = conversion->composition->config->composition.max_geometry_bytes -
        conversion->composition->geometry_bytes - conversion->model->geometry_bytes;
    if (available <= sizeof(*mesh) || cells * 6 * sizeof(uint32_t) > available - sizeof(*mesh)) {
        return x3d_internal_geometry_limit(conversion, node, "height", "Grid indices exceed the composition geometry limit");
    }

    float *samples = malloc((size_t)count * sizeof(*samples));
    if (samples == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0; i < count; ++i) {
        samples[i] = (float)height->value.numbers[i];
    }
    const sulfur_elevation_frame frame = {.column = {1,0,0}, .row = {0,0,1}, .up = {0,1,0}};
    const sulfur_primitive_elevation_desc grid = {.samples = samples, .sample_count = (size_t)count,
        .columns = (uint32_t)columns, .rows = (uint32_t)rows, .spacing_x = spacing_x, .spacing_z = spacing_z,
        .height_scale = 1, .diagonal = SULFUR_ELEVATION_DIAGONAL_BACKWARD, .frame = &frame,
        .reverse_winding = !x3d_internal_document_boolean(conversion, node, "ccw"), .retain_sources = true,
        .topology_only = true, .max_working_bytes = 64U << 20};
    sulfur_primitive_mesh *primitive = NULL;
    status = sulfur_primitive_elevation_grid(&grid, NULL, &primitive);
    free(samples);
    if (status == SULFUR_STATUS_INVALID_ARGUMENT || status == SULFUR_STATUS_INVALID_RANGE) {
        return x3d_internal_geometry_limit(conversion, node, "height", "Grid exceeds coordinate precision or working memory limits");
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    sulfur_mesh_section section;
    sulfur_mesh_asset grid_asset;
    status = sulfur_mesh_asset_from_primitive(primitive, &section, 1, &grid_asset);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_primitive_mesh_destroy(primitive);
        return status;
    }
    const uint32_t corners = grid_asset.index_count, triangles = corners / 3U;
    const struct x3d_topology_input topology = {.vertices = primitive->indices, .count = corners};
    properties[X3D_NORMAL].per_vertex = x3d_internal_document_boolean(conversion, node, "normalPerVertex");
    properties[X3D_COLOR].per_vertex = x3d_internal_document_boolean(conversion, node, "colorPerVertex");
    properties[X3D_TEXCOORD].per_vertex = true;
    for (unsigned kind = X3D_NORMAL; kind < X3D_PROPERTY_COUNT && status == SULFUR_STATUS_SUCCESS; ++kind) {
        status = pack_geometry_property(conversion, node, kind, &topology, (uint32_t)cells, &properties[kind], mesh);
        sulfur_mesh_attribute *attribute = &properties[kind].attribute;
        if (status == SULFUR_STATUS_SUCCESS && attribute->data != NULL && attribute->rate == SULFUR_MESH_ATTRIBUTE_FACE) {
            attribute->indices = primitive->source_cells;
            attribute->index_count = triangles;
        }
    }
    sulfur_mesh_input_attribute_set *sets = NULL;
    uint32_t set_count = 0;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = additional_texcoords(conversion,node,&topology,&properties[X3D_TEXCOORD],mesh,&sets,&set_count);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint32_t vertices = primitive->geometry.vertex_count;
        const sulfur_mesh_attribute positions = {.data = primitive->positions,
            .byte_count = vertices * sizeof(*primitive->positions), .stride = sizeof(*primitive->positions),
            .count = vertices};
        const sulfur_mesh_attribute default_uv = {.data = grid_asset.texcoords,
            .byte_count = vertices * sizeof(*grid_asset.texcoords), .count = vertices};
        const sulfur_mesh_batch batch = {.positions = positions,
            .normals = properties[X3D_NORMAL].attribute, .colors = properties[X3D_COLOR].attribute,
            .texcoords = properties[X3D_TEXCOORD].node != NULL ? properties[X3D_TEXCOORD].attribute : default_uv,
            .attribute_sets = sets,.attribute_set_count = set_count,
            .vertices = primitive->indices, .corner_count = corners, .face_ids = primitive->source_cells,
            .face_count = triangles, .topology = SULFUR_MESH_INPUT_TRIANGLES, .group = section.group, .material = UINT32_MAX};
        const sulfur_mesh_build_options options = {.limits = {.max_indices = X3D_GEOMETRY_ITEMS,
                .max_retained_bytes = available - sizeof(*mesh), .max_temporary_bytes = 256U << 20},
            .normals = properties[X3D_NORMAL].node != NULL ? SULFUR_MESH_NORMAL_KEEP :
                crease > 0 ? SULFUR_MESH_NORMAL_MISSING_SMOOTH : SULFUR_MESH_NORMAL_MISSING_FLAT,
            .crease_radians = fmin(crease, SULFUR_MATH_PI_F64), .deduplication = SULFUR_MESH_DEDUP_SOURCE,
            .preserve_position_ids = true, .retain_attribute_origins = true};
        status = sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh->explicit_mesh);
        if (status == SULFUR_STATUS_INVALID_RANGE) {
            status = x3d_internal_geometry_limit(conversion, node, "height", "Grid exceeds coordinate precision or mesh limits");
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) status = apply_fog_depths(conversion,node,mesh->explicit_mesh);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_geometry_attributes(conversion, node, true, x3d_internal_document_boolean(conversion, node, "solid"), properties, mesh);
        mesh->geometry_type = "ElevationGrid";
        mesh->elevation_columns = (uint32_t)columns;
        mesh->elevation_count = (uint32_t)count;
        mesh->elevation_dx = spacing_x;
        mesh->elevation_dz = spacing_z;
    }
    for (unsigned kind = X3D_NORMAL; kind < X3D_PROPERTY_COUNT; ++kind) {
        free(properties[kind].data);
    }
    for (uint32_t set = 0; set < set_count; ++set) free((void *)sets[set].attribute.data);
    free(sets);
    sulfur_primitive_mesh_destroy(primitive);
    return status;
}

const char *x3d_internal_extrusion_diagnostic(const sulfur_extrusion_result *result, char *reason, size_t size)
{
    static const char *const fields[] = {
        [SULFUR_EXTRUSION_CROSS_SECTION] = "crossSection", [SULFUR_EXTRUSION_SPINE] = "spine",
        [SULFUR_EXTRUSION_SCALE] = "scale", [SULFUR_EXTRUSION_ORIENTATION] = "orientation",
        [SULFUR_EXTRUSION_FRAME] = "spine", [SULFUR_EXTRUSION_SIDE] = "crossSection",
        [SULFUR_EXTRUSION_BEGIN_CAP] = "crossSection", [SULFUR_EXTRUSION_END_CAP] = "crossSection",
    };
    static const char *const descriptions[] = {
        [SULFUR_EXTRUSION_ARGUMENT] = "Invalid extrusion configuration",
        [SULFUR_EXTRUSION_CROSS_SECTION] = "Invalid or insufficient cross-section coordinates",
        [SULFUR_EXTRUSION_SPINE] = "Invalid spine coordinates or fewer than two distinct positions",
        [SULFUR_EXTRUSION_SCALE] = "Scale must be finite and positive with one value or one per spine point",
        [SULFUR_EXTRUSION_ORIENTATION] = "Orientation requires a finite axis and angle with one value or one per spine point",
        [SULFUR_EXTRUSION_FRAME] = "Cannot construct a finite spine-aligned frame",
        [SULFUR_EXTRUSION_SIDE] = "Side cell triangulation failed",
        [SULFUR_EXTRUSION_BEGIN_CAP] = "Beginning cap triangulation failed",
        [SULFUR_EXTRUSION_END_CAP] = "Ending cap triangulation failed",
        [SULFUR_EXTRUSION_NORMALS] = "Normal generation failed",
        [SULFUR_EXTRUSION_PRECISION] = "Geometry exceeds representable coordinate precision",
        [SULFUR_EXTRUSION_LIMIT] = "Extrusion exceeds its geometry limits",
        [SULFUR_EXTRUSION_ALLOCATION] = "Extrusion allocation failed",
        [SULFUR_EXTRUSION_CANCELLED] = "Extrusion generation cancelled",
    };
    const char *message = descriptions[result->failure];
    size_t used = (size_t)snprintf(reason, size, "%s", message != NULL ? message : "Extrusion generation failed");
    if (result->spine_point != UINT32_MAX && used < size)
        used += (size_t)snprintf(reason + used, size - used, " at spine point %u", result->spine_point + 1U);
    if (result->profile_corner != UINT32_MAX && used < size)
        used += (size_t)snprintf(reason + used, size - used, ", cross-section corner %u", result->profile_corner + 1U);
    if (result->polygon_failure != SULFUR_POLYGON_VALID && used < size)
        snprintf(reason + used, size - used, " (%s)", sulfur_polygon_failure_string(result->polygon_failure));
    return result->failure < sizeof(fields) / sizeof(*fields) ? fields[result->failure] : NULL;
}

const char *x3d_internal_extrusion_split_message(unsigned mask)
{
    return mask == 3 ? "Both caps triangulated as two outlines meeting at one authored point" :
        mask == 1 ? "Beginning cap triangulated as two outlines meeting at one authored point" :
        "Ending cap triangulated as two outlines meeting at one authored point";
}

bool x3d_internal_extrusion_deadline(void *user)
{
    return asset_deadline_status(user) != SULFUR_STATUS_SUCCESS;
}

static sulfur_status extrusion_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    struct x3d_mesh *mesh)
{
    x3d_internal_inspect_fields(conversion, node, "beginCap endCap ccw convex creaseAngle crossSection spine scale orientation solid");
    x3d_internal_inspect_children(conversion, node);
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_field *profile = sulfur_x3d_find_field(document, node->id, "crossSection");
    const sulfur_x3d_field *spine = sulfur_x3d_find_field(document, node->id, "spine");
    const sulfur_x3d_field *scale = sulfur_x3d_find_field(document, node->id, "scale");
    const sulfur_x3d_field *rotation = sulfur_x3d_find_field(document, node->id, "orientation");
    static const sulfur_vec2d default_profile[] = {{1,1},{1,-1},{-1,-1},{-1,1},{1,1}};
    static const sulfur_vec3d default_spine[] = {{0,0,0},{0,1,0}};
    const size_t profile_count = profile != NULL ? profile->count : 5;
    const size_t spine_count = spine != NULL ? spine->count : 2;
    const size_t scale_count = scale != NULL ? scale->count : 0;
    const size_t rotation_count = rotation != NULL ? rotation->count : 0;
    if ((scale_count > 1 && scale_count < spine_count) || (rotation_count > 1 && rotation_count < spine_count)) {
        return x3d_internal_invalid_field(conversion, node, scale_count > 1 && scale_count < spine_count ? "scale" : "orientation",
            "Extrusion requires a single value or at least one value for every spine point");
    }
    const double crease = x3d_internal_document_number(conversion, node, "creaseAngle", 0) * conversion->angle_unit;
    if (!isfinite(crease) || crease < 0) {
        return x3d_internal_invalid_field(conversion, node, "creaseAngle", "Crease angle must be finite and nonnegative");
    }
    if (profile_count > 4096 || spine_count > X3D_GEOMETRY_ITEMS ||
        scale_count > X3D_GEOMETRY_ITEMS || rotation_count > X3D_GEOMETRY_ITEMS ||
        (profile_count > 1 && spine_count > 1 &&
            (uint64_t)(profile_count - 1) * (spine_count - 1) > X3D_GEOMETRY_ITEMS / 6U)) {
        return x3d_internal_geometry_limit(conversion, node, "spine", "Extrusion exceeds the geometry item limit");
    }
    const size_t available = conversion->composition->config->composition.max_geometry_bytes -
        conversion->composition->geometry_bytes - conversion->model->geometry_bytes;
    const uint64_t field_bytes = sizeof(*mesh) + sizeof(struct x3d_extrusion) +
        profile_count * sizeof(sulfur_vec2d) + spine_count * sizeof(sulfur_vec3d) +
        scale_count * sizeof(sulfur_vec2d) + rotation_count * sizeof(sulfur_vec4d);
    if (available <= field_bytes) {
        return x3d_internal_geometry_limit(conversion, node, NULL, "Extrusion exceeds the composition geometry limit");
    }
    sulfur_vec2d *profile_values = profile != NULL && profile_count != 0 ? calloc(profile_count, sizeof(*profile_values)) : NULL;
    sulfur_vec3d *spine_values = spine != NULL && spine_count != 0 ? calloc(spine_count, sizeof(*spine_values)) : NULL;
    sulfur_vec2d *scales = scale_count != 0 ? calloc(scale_count, sizeof(*scales)) : NULL;
    sulfur_vec4d *orientations = rotation_count != 0 ? calloc(rotation_count, sizeof(*orientations)) : NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if ((profile != NULL && profile_count != 0 && profile_values == NULL) || (spine != NULL && spine_count != 0 && spine_values == NULL) ||
        (scale_count != 0 && scales == NULL) || (rotation_count != 0 && orientations == NULL)) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto cleanup;
    }
    for (size_t i = 0; profile != NULL && i < profile_count; ++i) {
        profile_values[i] = (sulfur_vec2d){profile->value.numbers[i * 2], profile->value.numbers[i * 2 + 1]};
    }
    for (size_t i = 0; spine != NULL && i < spine_count; ++i) {
        spine_values[i] = x3d_internal_coordinate_value(spine->value.numbers + i * 3);
    }
    for (size_t i = 0; i < scale_count; ++i) {
        scales[i] = (sulfur_vec2d){scale->value.numbers[i * 2], scale->value.numbers[i * 2 + 1]};
    }
    for (size_t i = 0; i < rotation_count; ++i) {
        const double *r = rotation->value.numbers + i * 4;
        const double angle = r[3] * conversion->angle_unit;
        orientations[i] = (sulfur_vec4d){r[0],r[1],r[2],angle};
    }

    const sulfur_vec2d *points = profile != NULL ? profile_values : default_profile;
    const sulfur_vec3d *path = spine != NULL ? spine_values : default_spine;
    const bool closed_profile = profile_count > 1 && points[0].x == points[profile_count - 1].x &&
        points[0].y == points[profile_count - 1].y;
    const bool closed_spine = spine_count > 1 && path[0].x == path[spine_count - 1].x &&
        path[0].y == path[spine_count - 1].y && path[0].z == path[spine_count - 1].z;
    if (spine_count != 0 && fmax(fabs(path[0].x), fmax(fabs(path[0].y), fabs(path[0].z))) > 65536) {
        mesh->origin = path[0];
        mesh->rebased = true;
    }
    const sulfur_primitive_extrusion_desc extrusion = {.cross_section = points, .spine = path, .scales = scales,
        .orientations = orientations, .cross_section_count = (uint32_t)profile_count, .spine_count = (uint32_t)spine_count,
        .scale_count = (uint32_t)scale_count, .orientation_count = (uint32_t)rotation_count,
        .origin = mesh->origin, .crease_radians = fmin(crease, SULFUR_MATH_PI_F64),
        .max_indices = X3D_GEOMETRY_ITEMS, .max_retained_bytes = available - field_bytes,
        .closed_profile = closed_profile, .closed_spine = closed_spine,
        .begin_cap = x3d_internal_document_boolean(conversion, node, "beginCap"),
        .end_cap = x3d_internal_document_boolean(conversion, node, "endCap"),
        .reverse_winding = !x3d_internal_document_boolean(conversion, node, "ccw"), .retain_sources = true};
    mesh->geometry_type = "Extrusion";
    mesh->solid = x3d_internal_document_boolean(conversion, node, "solid");
    const sulfur_extrusion_options options = {
        .split_touching_caps = conversion->composition->config->recover_malformed_assets,
        .cancelled = conversion_cancelled, .cancel_user = conversion->composition};
    sulfur_extrusion_result result;
    status = sulfur_primitive_extrusion_ex(&extrusion, NULL, &options, &mesh->primitive, &result);
    if (status == SULFUR_STATUS_SUCCESS) {
        mesh->extrusion = malloc(sizeof(*mesh->extrusion));
        if (mesh->extrusion == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            *mesh->extrusion = (struct x3d_extrusion){.desc = extrusion,
                .fields = {profile_values,spine_values,scales,orientations}};
            if (result.split_caps != 0) {
                sulfur_x3d_document_diagnostic diagnostic;
                x3d_internal_conversion_diagnostic(&diagnostic, SULFUR_X3D_DIAGNOSTIC_FIELD, node, "crossSection",
                    x3d_internal_extrusion_split_message(result.split_caps));
                x3d_internal_diagnostic_source_at(&diagnostic, document, node);
                diagnostic.recovered = true;
                x3d_internal_record_diagnostic(conversion->model, &diagnostic);
            }
            return status;
        }
    }
    if (result.failure != SULFUR_EXTRUSION_VALID) {
        char reason[192];
        const char *field = x3d_internal_extrusion_diagnostic(&result, reason, sizeof(reason));
        const bool resource = result.failure == SULFUR_EXTRUSION_LIMIT ||
            result.failure == SULFUR_EXTRUSION_ALLOCATION || result.failure == SULFUR_EXTRUSION_CANCELLED ||
            result.polygon_failure == SULFUR_POLYGON_WORK_LIMIT;
        x3d_internal_conversion_diagnostic(conversion->diagnostic, resource ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
            SULFUR_X3D_DIAGNOSTIC_FIELD, node, field, reason);
        x3d_internal_diagnostic_source_at(conversion->diagnostic, document, node);
    }
cleanup:
    free(orientations);
    free(scales);
    free(spine_values);
    free(profile_values);
    return status;
}

void x3d_internal_nurbs_destroy(struct x3d_nurbs *nurbs)
{
    free(nurbs->knots[1]);
    free(nurbs->knots[0]);
    free(nurbs->weights);
    free(nurbs->points);
}

void x3d_internal_destroy_nurbs_geometry(struct x3d_nurbs_geometry *geometry)
{
    if (geometry == NULL) return;
    x3d_internal_nurbs_destroy(&geometry->control);
    x3d_internal_nurbs_destroy(&geometry->texture);
    free(geometry);
}

static size_t nurbs_retained_bytes(const struct x3d_nurbs *nurbs)
{
    const sulfur_nurbs_surface *surface = &nurbs->surface;
    const size_t points = (size_t)surface->u.count * (surface->v.count != 0 ? surface->v.count : 1);
    return (nurbs->points != NULL ? points*sizeof(*nurbs->points) : 0) +
        (nurbs->weights != NULL ? points*sizeof(*nurbs->weights) : 0) +
        (nurbs->knots[0] != NULL ? surface->u.knot_count*sizeof(*nurbs->knots[0]) : 0) +
        (nurbs->knots[1] != NULL ? surface->v.knot_count*sizeof(*nurbs->knots[1]) : 0);
}

static int32_t nurbs_integer(const struct conversion *conversion, const sulfur_x3d_node *node, const char *name, int32_t fallback)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, node->id, name);
    return field != NULL ? field->value.integers[0] : fallback;
}

static bool nurbs_cancelled(void *user)
{
    return x3d_internal_composition_status(user) != SULFUR_STATUS_SUCCESS;
}

static sulfur_nurbs_tessellation x3d_nurbs_options(struct conversion *conversion, sulfur_vec3d origin, const struct x3d_nurbs *nurbs)
{
    return (sulfur_nurbs_tessellation){.origin = origin, .u_subdivisions = nurbs->subdivisions[0],
        .v_subdivisions = nurbs->subdivisions[1], .limits = {.max_indices = X3D_GEOMETRY_ITEMS,
        .max_retained_bytes = generated_geometry_budget(conversion) - sizeof(struct x3d_mesh),
        .cancelled = nurbs_cancelled, .user = conversion->composition}};
}

sulfur_status x3d_internal_nurbs_child(struct conversion *conversion, const sulfur_x3d_node *child, const char *field,
    const sulfur_x3d_node **target)
{
    const bool implicit_coord = strcmp(field, "controlPoint") == 0 && child->container_field != NULL &&
        strcmp(child->container_field, "coord") == 0 &&
        sulfur_x3d_find_field(conversion->document, child->id, "containerField") == NULL;
    const sulfur_x3d_node *resolved = x3d_internal_resolved_node(conversion, child, implicit_coord ? "coord" : field, true);
    if (resolved == NULL) return SULFUR_STATUS_SUCCESS;
    if (*target != NULL) return x3d_internal_invalid_field(conversion, child, "containerField", "Duplicate NURBS property");
    *target = resolved;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_nurbs_load(struct conversion *conversion, const sulfur_x3d_node *node,
    const sulfur_x3d_field *points, bool surface, bool texture, struct x3d_nurbs *nurbs)
{
    const sulfur_x3d_document *document = conversion->document;
    const char *orders[] = {surface ? "uOrder" : "order", "vOrder"};
    const char *knots[] = {surface ? "uKnot" : "knot", "vKnot"};
    const char *closures[] = {surface ? "uClosed" : "closed", "vClosed"};
    const char *tessellation[] = {surface ? "uTessellation" : "tessellation", "vTessellation"};
    const int32_t u = surface ? nurbs_integer(conversion, node, "uDimension", 0) :
        points != NULL && points->count <= INT32_MAX ? (int32_t)points->count : 0;
    const int32_t v = surface ? nurbs_integer(conversion, node, "vDimension", 0) : 1;
    if (u < 0 || v < 0) return x3d_internal_invalid_field(conversion, node, u < 0 ? "uDimension" : "vDimension",
        "NURBS dimensions must be nonnegative");
    const uint64_t count = (uint64_t)u * v;
    if (count > X3D_NURBS_CONTROLS) return x3d_internal_geometry_limit(conversion, node, "controlPoint", "Too many NURBS controls");
    if (count == 0 || points == NULL || points->count == 0) return SULFUR_STATUS_SUCCESS;
    if (points->count < count) return x3d_internal_invalid_field(conversion, node, "controlPoint", "Incomplete NURBS control grid");
    const sulfur_x3d_field *weight = sulfur_x3d_find_field(document, node->id, "weight");
    const double *weights = weight != NULL && weight->count == count ? weight->value.numbers : NULL;
    for (uint32_t i = 0; weights != NULL && i < count; ++i) {
        if (!(weights[i] > 0 && isfinite(weights[i]))) weights = NULL;
    }
    if (weight != NULL && weight->count != 0 && weights == NULL) {
        x3d_internal_conversion_warning(conversion, node, "weight", "Invalid NURBS weights replaced with unit weights",
                SULFUR_X3D_DIAGNOSTIC_FIELD, true);
    }
    const uint32_t dimensions[] = {(uint32_t)u, (uint32_t)v};
    nurbs->authored_dimensions[0] = dimensions[0];
    nurbs->authored_dimensions[1] = dimensions[1];
    bool periodic[2] = {false, false};
    sulfur_nurbs_axis *axes[] = {&nurbs->surface.u, &nurbs->surface.v};
    for (unsigned a = 0; a < (surface ? 2U : 1U); ++a) {
        const int32_t order = nurbs_integer(conversion, node, orders[a], 3);
        if (order < 2) return x3d_internal_invalid_field(conversion, node, orders[a], "NURBS order must be at least two");
        if (order > SULFUR_NURBS_MAX_ORDER || dimensions[a] < (uint32_t)order) {
            x3d_internal_unsupported(conversion, node, orders[a], "NURBS order exceeds the supported order or control count");
            return SULFUR_STATUS_SUCCESS;
        }
        const int32_t hint = texture ? 1 : nurbs_integer(conversion, node, tessellation[a], 0);
        const uint64_t divisions = hint > 0 ? (uint32_t)hint : (hint == 0 ? 2U : (uint32_t)-(int64_t)hint) * (uint64_t)dimensions[a];
        if (divisions > X3D_NURBS_SUBDIVISIONS) {
            return x3d_internal_geometry_limit(conversion, node, tessellation[a], "NURBS tessellation exceeds the subdivision limit");
        }
        nurbs->subdivisions[a] = (uint32_t)divisions;
        const sulfur_x3d_field *field = sulfur_x3d_find_field(document, node->id, knots[a]);
        *axes[a] = (sulfur_nurbs_axis){field != NULL ? field->value.numbers : NULL, dimensions[a], (uint32_t)order,
            field != NULL ? (uint32_t)field->count : 0};
        sulfur_vec2d domain;
        if (sulfur_nurbs_continuous_axis_domain(axes[a],&domain) != SULFUR_STATUS_SUCCESS) {
            if (field != NULL && field->count != 0) {
                x3d_internal_conversion_warning(conversion, node, knots[a], "Invalid NURBS knots replaced with a uniform vector",
                    SULFUR_X3D_DIAGNOSTIC_FIELD, true);
            }
            const sulfur_x3d_field *closed = texture ? NULL : sulfur_x3d_find_field(document, node->id, closures[a]);
            periodic[a] = closed != NULL && closed->value.boolean && sulfur_nurbs_grid_has_unit_weight_seam_f64(points->value.numbers,
                weights,dimensions[0],dimensions[1],points->tuple_size,(uint32_t)order,a != 0);
            if (periodic[a]) axes[a]->count += (uint32_t)order - 2;
            axes[a]->knot_count = axes[a]->count + (uint32_t)order;
            nurbs->knots[a] = calloc(axes[a]->knot_count, sizeof(*nurbs->knots[a]));
            if (nurbs->knots[a] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            const sulfur_status status = sulfur_nurbs_knots_f64(axes[a]->count, axes[a]->order, !periodic[a], nurbs->knots[a]);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        } else {
            nurbs->knots[a] = malloc(axes[a]->knot_count*sizeof(*nurbs->knots[a]));
            if (nurbs->knots[a] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            memcpy(nurbs->knots[a],axes[a]->knots,axes[a]->knot_count*sizeof(*nurbs->knots[a]));
        }
        axes[a]->knots = nurbs->knots[a];
    }
    const uint32_t columns = axes[0]->count, rows = surface ? axes[1]->count : 1;
    if ((uint64_t)columns * rows > X3D_NURBS_CONTROLS) {
        return x3d_internal_geometry_limit(conversion, node, "controlPoint", "Periodic NURBS controls exceed the control limit");
    }
    const uint32_t stored = columns * rows;
    nurbs->points = calloc(stored, sizeof(*nurbs->points));
    nurbs->weights = weights != NULL ? calloc(stored, sizeof(*nurbs->weights)) : NULL;
    if (nurbs->points == NULL || (weights != NULL && nurbs->weights == NULL)) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t j = 0; j < rows; ++j) {
        for (uint32_t i = 0; i < columns; ++i) {
            const uint32_t source = (periodic[1] ? j % (v - 1) : j) * u + (periodic[0] ? i % (u - 1) : i);
            const double *p = points->value.numbers + (size_t)source * points->tuple_size;
            const double w = weights != NULL ? weights[source] : 1;
            const sulfur_vec3d position = {p[0] / w, p[1] / w, points->tuple_size == 3 ? p[2] / w : 0};
            if (!isfinite(position.x) || !isfinite(position.y) || !isfinite(position.z)) {
                return x3d_internal_geometry_limit(conversion, node, "weight", "NURBS control position exceeds FP64 range");
            }
            nurbs->points[i + j * columns] = position;
            if (weights != NULL) nurbs->weights[i + j * columns] = w;
        }
    }
    nurbs->surface.control_points = nurbs->points;
    nurbs->surface.weights = nurbs->weights;
    nurbs->surface.weight_count = weights != NULL ? stored : 0;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_nurbs_curve x3d_internal_nurbs_curve(const struct x3d_nurbs *nurbs)
{
    return (sulfur_nurbs_curve){nurbs->surface.u, nurbs->surface.control_points, nurbs->surface.weights,
        nurbs->surface.weight_count};
}

bool x3d_internal_nurbs_renderable(const char *name)
{
    return strcmp(name,"NurbsCurve") == 0 || strcmp(name,"NurbsPatchSurface") == 0 ||
        strcmp(name,"NurbsTrimmedSurface") == 0 || strcmp(name,"NurbsSweptSurface") == 0 ||
        strcmp(name,"NurbsSwungSurface") == 0;
}

static sulfur_status nurbs_curve_points(struct conversion *conversion, const sulfur_x3d_node *node, struct nurbs_polyline *line)
{
    const sulfur_x3d_document *document = conversion->document;
    const bool polyline = strcmp(node->type,"ContourPolyline2D") == 0;
    const bool planar = polyline || strcmp(node->type,"NurbsCurve2D") == 0;
    const sulfur_x3d_node *source = node;
    if (!planar) {
        source = NULL;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,node->first_child);
            child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document,child->next_sibling)) {
            if (strcmp(child->type,"Coordinate") == 0 || strcmp(child->type,"CoordinateDouble") == 0) {
                status = x3d_internal_nurbs_child(conversion,child,"controlPoint",&source);
            } else {
                x3d_internal_unsupported(conversion,child,NULL,"Unsupported NURBS curve property");
            }
        }
        if (status != SULFUR_STATUS_SUCCESS || source == NULL) return status;
    }
    x3d_internal_inspect_fields(conversion,node,polyline ? "controlPoint point" :
        planar ? "controlPoint weight knot order closed tessellation" : "weight knot order closed tessellation");
    if (planar) x3d_internal_inspect_children(conversion,node);
    else {
        x3d_internal_inspect_fields(conversion,source,"point");
        x3d_internal_inspect_children(conversion,source);
    }
    const sulfur_x3d_field *points = sulfur_x3d_find_field(document,source->id,planar ? "controlPoint" : "point");
    if (polyline) {
        if (points == NULL) points = sulfur_x3d_find_field(document,source->id,"point");
        if (points == NULL || points->count == 0) return SULFUR_STATUS_SUCCESS;
        if (points->count > 4096) return x3d_internal_geometry_limit(conversion,node,"controlPoint","Too many contour points");
        line->points = calloc(points->count,sizeof(*line->points));
        if (line->points == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        for (size_t i = 0; i < points->count; ++i) {
            const sulfur_vec3d p = {points->value.numbers[2*i],points->value.numbers[2*i+1],0};
            if (line->count == 0 || !sulfur_polyline_points_match_f64(p,line->points[line->count-1],1e-12)) line->points[line->count++] = p;
        }
        return SULFUR_STATUS_SUCCESS;
    }

    struct x3d_nurbs input = {0};
    sulfur_status status = x3d_internal_nurbs_load(conversion,node,points,false,false,&input);
    if (status == SULFUR_STATUS_SUCCESS && input.points != NULL) {
        const sulfur_nurbs_curve curve = x3d_internal_nurbs_curve(&input);
        const sulfur_nurbs_limits limits = {.max_samples = 4096, .cancelled = nurbs_cancelled, .user = conversion->composition};
        status = sulfur_nurbs_curve_polyline_f64(&curve,input.subdivisions[0],1e-12,&limits,&line->points,&line->count);
        if (status == SULFUR_STATUS_UNSUPPORTED) status = x3d_internal_invalid_field(conversion,node,"knot","Disconnected NURBS segments");
    }
    x3d_internal_nurbs_destroy(&input);
    return status;
}

static sulfur_status nurbs_read_contour(struct conversion *conversion, const sulfur_x3d_node *node, sulfur_contour_f64 *contour)
{
    x3d_internal_inspect_fields(conversion,node,"");
    const sulfur_x3d_document *document = conversion->document;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (const sulfur_x3d_node *source = sulfur_x3d_get_node(document,node->first_child);
        source != NULL && status == SULFUR_STATUS_SUCCESS; source = sulfur_x3d_get_node(document,source->next_sibling)) {
        if (strcmp(source->type,"ContourPolyline2D") != 0 && strcmp(source->type,"NurbsCurve2D") != 0) {
            x3d_internal_unsupported(conversion,source,NULL,"Unsupported contour segment");
            continue;
        }
        const sulfur_x3d_node *curve = x3d_internal_resolved_node(conversion,source,"children",true);
        if (curve == NULL) continue;
        struct nurbs_polyline line = {0};
        status = nurbs_curve_points(conversion,curve,&line);
        if (status == SULFUR_STATUS_SUCCESS && line.count < 2) {
            status = x3d_internal_invalid_field(conversion,curve,"controlPoint","Empty contour segment");
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_contour_append_planar_f64(contour,line.points,line.count,1025,1e-12);
            if (status == SULFUR_STATUS_INVALID_ARGUMENT)
                status = x3d_internal_invalid_field(conversion,curve,"controlPoint","Contour segments must meet");
            if (status == SULFUR_STATUS_INVALID_RANGE)
                status = x3d_internal_geometry_limit(conversion,curve,"controlPoint","Contour exceeds sample limit");
        }
        free(line.points);
    }
    if (status == SULFUR_STATUS_SUCCESS && !sulfur_contour_close_f64(contour,1e-12)) {
        status = x3d_internal_invalid_field(conversion,node,"children","Contour must form a closed loop");
    }
    return status;
}

static sulfur_status nurbs_trimmed_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    const sulfur_nurbs_surface *surface, const sulfur_nurbs_tessellation *settings, sulfur_primitive_mesh **mesh)
{
    const sulfur_x3d_document *document = conversion->document;
    sulfur_contour_f64 contours[64] = {0};
    size_t count = 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,node->first_child);
        child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (strcmp(child->type,"Contour2D") != 0) continue;
        const sulfur_x3d_node *contour = x3d_internal_resolved_node(conversion,child,"trimmingContour",true);
        if (contour == NULL) continue;
        if (count == sizeof(contours)/sizeof(*contours)) {
            status = x3d_internal_geometry_limit(conversion,node,"trimmingContour","Too many trimming contours");
        } else {
            status = nurbs_read_contour(conversion,contour,&contours[count++]);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_nurbs_trimmed_surface_tessellate(surface,settings,contours,count,mesh);
        if (status == SULFUR_STATUS_INVALID_ARGUMENT) {
            status = x3d_internal_invalid_field(conversion,node,"trimmingContour","Invalid domain, intersections, nesting or contour winding");
        }
    }
    for (size_t i = 0; i < count; ++i) free(contours[i].points);
    return status;
}

static sulfur_status nurbs_sweep_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    bool swung, struct x3d_mesh *mesh)
{
    x3d_internal_inspect_fields(conversion,node,"ccw solid");
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_node *profile = NULL, *trajectory = NULL;
    const char *profile_field = swung ? "profileCurve" : "crossSectionCurve";
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,node->first_child);
        child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document,child->next_sibling)) {
        const bool named = sulfur_x3d_find_field(document,child->id,"containerField") != NULL;
        const bool planar = strcmp(child->type,"NurbsCurve2D") == 0 || strcmp(child->type,"ContourPolyline2D") == 0;
        const bool path = planar ? swung && (named ? strcmp(child->container_field,"trajectoryCurve") == 0 : profile != NULL) :
            !swung && strcmp(child->type,"NurbsCurve") == 0;
        if (planar || path) {
            const char *field = named ? (path ? "trajectoryCurve" : profile_field) :
                (planar ? "children" : "geometry");
            status = x3d_internal_nurbs_child(conversion,child,field,path ? &trajectory : &profile);
        } else {
            x3d_internal_unsupported(conversion,child,NULL,"Unsupported NURBS sweep property");
        }
    }
    if (status != SULFUR_STATUS_SUCCESS || profile == NULL || trajectory == NULL) return status;
    if (generated_geometry_budget(conversion) <= sizeof(*mesh)) {
        return x3d_internal_geometry_limit(conversion,node,NULL,"NURBS sweep exceeds the composition limit");
    }
    struct nurbs_polyline section = {0}, spine = {0};
    status = nurbs_curve_points(conversion,profile,&section);
    if (status == SULFUR_STATUS_SUCCESS) status = nurbs_curve_points(conversion,trajectory,&spine);
    sulfur_vec2d *points = NULL;
    if (status == SULFUR_STATUS_SUCCESS && section.count >= 2 && spine.count >= 2) {
        points = calloc(section.count,sizeof(*points));
        if (points == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else {
            for (uint32_t i = 0; i < section.count; ++i) {
                const sulfur_vec3d p = section.points[i];
                points[i] = swung ? (sulfur_vec2d){p.y,p.x} : (sulfur_vec2d){-p.x,p.y};
            }
            if (swung) {
                for (uint32_t i = 0; i < spine.count; ++i) {
                    spine.points[i] = (sulfur_vec3d){spine.points[i].x,0,spine.points[i].y};
                }
            }
            const bool closed_section = sulfur_polyline_points_match_f64(section.points[0],section.points[section.count-1],1e-12);
            const bool closed_spine = sulfur_polyline_points_match_f64(spine.points[0],spine.points[spine.count-1],1e-12);
            if (closed_section) points[section.count-1] = points[0];
            if (closed_spine) spine.points[spine.count-1] = spine.points[0];
            const sulfur_vec3d first = spine.points[0];
            if (fmax(fabs(first.x),fmax(fabs(first.y),fabs(first.z))) > 65536) {
                mesh->origin = first;
                mesh->rebased = true;
            }
            const sulfur_primitive_extrusion_desc desc = {.cross_section = points, .cross_section_count = section.count,
                .spine = spine.points, .spine_count = spine.count, .closed_profile = closed_section, .closed_spine = closed_spine,
                .origin = mesh->origin, .crease_radians = SULFUR_MATH_PI_F64, .max_indices = X3D_GEOMETRY_ITEMS,
                .max_retained_bytes = generated_geometry_budget(conversion)-sizeof(*mesh),
                .reverse_winding = !x3d_internal_document_boolean(conversion,node,"ccw")};
            status = sulfur_primitive_extrusion(&desc,NULL,&mesh->primitive);
            if (status == SULFUR_STATUS_INVALID_RANGE) status = x3d_internal_geometry_limit(conversion,node,NULL,"NURBS sweep exceeds geometry limits");
            mesh->solid = x3d_internal_document_boolean(conversion,node,"solid");
            mesh->geometry_type = node->type;
        }
    }
    free(points);
    free(spine.points);
    free(section.points);
    return status;
}

static sulfur_status nurbs_set_collect(struct conversion *conversion, const sulfur_x3d_node *set,
    sulfur_nurbs_subdivision_plan *plan)
{
    enum { MAX_PATCHES = 64 };
    const sulfur_x3d_document *document = conversion->document;
    x3d_internal_inspect_fields(conversion,set,"tessellationScale bboxCenter bboxSize");
    const float scale = x3d_internal_document_number(conversion,set,"tessellationScale",1);
    if (!isfinite(scale) || scale < 0) return x3d_internal_invalid_field(conversion,set,"tessellationScale","Expected a nonnegative scale");
    struct { const sulfur_x3d_node *node; struct x3d_nurbs patch; } members[MAX_PATCHES] = {0};
    sulfur_nurbs_patch_subdivisions patches[MAX_PATCHES];
    uint32_t count = 0, patch_count = 0;
    size_t control_budget = (64U << 20) / (sizeof(sulfur_vec3d) + sizeof(double));
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,set->first_child);
        child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (strcmp(child->type,"NurbsPatchSurface") != 0 && strcmp(child->type,"NurbsTrimmedSurface") != 0) {
            x3d_internal_unsupported(conversion,child,NULL,"Unsupported NurbsSet member");
            continue;
        }
        const sulfur_x3d_node *node = x3d_internal_resolved_node(conversion,child,"geometry",true);
        if (node == NULL) continue;
        bool seen = false;
        for (unsigned i = 0; i < count; ++i) seen |= members[i].node == node;
        if (seen) continue;
        if (count == MAX_PATCHES) {
            status = x3d_internal_geometry_limit(conversion,set,"geometry","Too many patches in one NurbsSet");
            break;
        }
        const sulfur_x3d_node *control = NULL;
        for (const sulfur_x3d_node *value = sulfur_x3d_get_node(document,node->first_child);
            value != NULL && status == SULFUR_STATUS_SUCCESS; value = sulfur_x3d_get_node(document,value->next_sibling)) {
            if (strcmp(value->type,"Coordinate") == 0 || strcmp(value->type,"CoordinateDouble") == 0) {
                status = x3d_internal_nurbs_child(conversion,value,"controlPoint",&control);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS || control == NULL) continue;
        const sulfur_x3d_field *points = sulfur_x3d_find_field(document,control->id,"point");
        if (points != NULL && points->count > control_budget) {
            status = x3d_internal_geometry_limit(conversion,set,"geometry","NurbsSet exceeds the combined control-point limit");
            break;
        }
        struct x3d_nurbs *patch = &members[count].patch;
        members[count++].node = node;
        status = x3d_internal_nurbs_load(conversion,node,points,true,false,patch);
        if (patch->points != NULL) {
            const size_t stored = (size_t)patch->surface.u.count * patch->surface.v.count;
            if (stored > control_budget) status = x3d_internal_geometry_limit(conversion,set,"geometry","NurbsSet exceeds the combined control-point limit");
            else control_budget -= stored;
        }
        if (status == SULFUR_STATUS_SUCCESS && patch->points != NULL) {
            const double u = fmax(1, ceil((double)patch->subdivisions[0] * scale));
            const double v = fmax(1, ceil((double)patch->subdivisions[1] * scale));
            if (u > X3D_NURBS_SUBDIVISIONS || v > X3D_NURBS_SUBDIVISIONS) {
                status = x3d_internal_geometry_limit(conversion,set,"tessellationScale","Coordinated tessellation exceeds the subdivision limit");
            } else {
                patches[patch_count++] = (sulfur_nurbs_patch_subdivisions){&patch->surface, node->id, (uint32_t)u, (uint32_t)v};
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_nurbs_subdivision_plan_connect(plan, patches, patch_count, conversion_cancelled,
            conversion->composition);
        if (status == SULFUR_STATUS_RESOURCE_BUSY) status = x3d_internal_composition_status(conversion->composition);
    }
    for (unsigned i = 0; i < count; ++i) x3d_internal_nurbs_destroy(&members[i].patch);
    return status;
}

sulfur_status x3d_internal_nurbs_sets(struct conversion *conversion, uint32_t count)
{
    sulfur_nurbs_subdivision_plan *plan = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(conversion->document, i);
        if (node == NULL || node->use != NULL || strcmp(node->type, "NurbsSet") != 0) continue;
        if (plan == NULL) status = sulfur_nurbs_subdivision_plan_create(count, &plan);
        if (status == SULFUR_STATUS_SUCCESS) status = nurbs_set_collect(conversion, node, plan);
    }
    for (uint32_t i = 0; plan != NULL && status == SULFUR_STATUS_SUCCESS && i < count; ++i) {
        status = sulfur_nurbs_subdivision_plan_get(plan, i, conversion->model->bindings[i].nurbs_divisions);
    }
    sulfur_nurbs_subdivision_plan_destroy(plan);
    return status;
}

static sulfur_status nurbs_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    struct x3d_mesh *mesh)
{
    const bool surface = strcmp(node->type, "NurbsCurve") != 0;
    const bool trimmed = strcmp(node->type, "NurbsTrimmedSurface") == 0;
    const bool swung = strcmp(node->type, "NurbsSwungSurface") == 0;
    if (swung || strcmp(node->type, "NurbsSweptSurface") == 0) {
        return nurbs_sweep_from_document(conversion, node, swung, mesh);
    }
    x3d_internal_inspect_fields(conversion, node, surface ? "solid weight uDimension vDimension uOrder vOrder uKnot vKnot "
        "uClosed vClosed uTessellation vTessellation" : "weight knot order closed tessellation");
    const sulfur_x3d_node *control = NULL, *texture = NULL;
    const sulfur_x3d_document *document = conversion->document;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child);
        child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document, child->next_sibling)) {
        if (strcmp(child->type, "Coordinate") == 0 || strcmp(child->type, "CoordinateDouble") == 0) {
            status = x3d_internal_nurbs_child(conversion, child, "controlPoint", &control);
        } else if (surface && (strcmp(child->type, "TextureCoordinate") == 0 || strcmp(child->type, "NurbsTextureCoordinate") == 0)) {
            status = x3d_internal_nurbs_child(conversion, child, "texCoord", &texture);
        } else if (!trimmed || strcmp(child->type, "Contour2D") != 0) {
            x3d_internal_unsupported(conversion, child, NULL, "Unsupported NURBS property");
        }
    }
    if (status != SULFUR_STATUS_SUCCESS || control == NULL) return status;
    if (generated_geometry_budget(conversion) <= sizeof(*mesh)) {
        return x3d_internal_geometry_limit(conversion, node, NULL, "NURBS geometry exceeds the composition limit");
    }
    x3d_internal_inspect_fields(conversion, control, "point");
    x3d_internal_inspect_children(conversion, control);
    const sulfur_x3d_field *points = sulfur_x3d_find_field(document, control->id, "point");
    struct x3d_nurbs nurbs = {0}, tex = {0};
    status = x3d_internal_nurbs_load(conversion, node, points, surface, false, &nurbs);
    double linear_knots[] = {0, 0, 1, 1};
    sulfur_vec3d linear_points[4];
    if (status == SULFUR_STATUS_SUCCESS && texture != NULL && nurbs.points != NULL) {
        x3d_internal_inspect_children(conversion, texture);
        if (strcmp(texture->type, "NurbsTextureCoordinate") == 0) {
            x3d_internal_inspect_fields(conversion, texture, "controlPoint weight uDimension vDimension uOrder vOrder uKnot vKnot");
            status = x3d_internal_nurbs_load(conversion, texture, sulfur_x3d_find_field(document, texture->id, "controlPoint"),
                true, true, &tex);
        } else {
            x3d_internal_inspect_fields(conversion, texture, "point mapping");
            const sulfur_x3d_field *uv = sulfur_x3d_find_field(document, texture->id, "point");
            if (uv != NULL && uv->count == 4) {
                for (uint32_t i = 0; i < 4; ++i) {
                    linear_points[i] = (sulfur_vec3d){uv->value.numbers[2 * i], uv->value.numbers[2 * i + 1], 0};
                }
                const sulfur_nurbs_axis linear = {linear_knots, 2, 2, 4};
                tex.surface = (sulfur_nurbs_surface){.u = linear, .v = linear, .control_points = linear_points};
            } else {
                x3d_internal_conversion_warning(conversion, texture, "point", "Expected four texture corners in U-fast order",
                    SULFUR_X3D_DIAGNOSTIC_FIELD, false);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && nurbs.points != NULL) {
        const sulfur_vec3d first = nurbs.points[0];
        if (fmax(fabs(first.x), fmax(fabs(first.y), fabs(first.z))) > 65536) {
            mesh->origin = first;
            mesh->rebased = true;
        }
        if (surface) {
            for (unsigned a = 0; a < 2; ++a) {
                const uint32_t divisions = conversion->model->bindings[node->id].nurbs_divisions[a];
                if (divisions != 0) nurbs.subdivisions[a] = divisions;
            }
        }
        sulfur_nurbs_tessellation settings = x3d_nurbs_options(conversion, mesh->origin, &nurbs);
        settings.texture = tex.surface.control_points != NULL ? &tex.surface : NULL;
        if (surface) {
            status = trimmed ? nurbs_trimmed_from_document(conversion, node, &nurbs.surface, &settings, &mesh->primitive) :
                sulfur_nurbs_surface_tessellate(&nurbs.surface, &settings, &mesh->primitive);
        } else {
            const sulfur_nurbs_curve curve = x3d_internal_nurbs_curve(&nurbs);
            status = sulfur_nurbs_curve_tessellate(&curve, &settings, &mesh->primitive);
        }
        if (status == SULFUR_STATUS_INVALID_RANGE) {
            status = x3d_internal_geometry_limit(conversion, node, NULL, "NURBS tessellation exceeds precision or geometry limits");
        }
        sulfur_x3d_binding *binding = &conversion->model->bindings[node->id].published;
        binding->coord = control->id;
        if (texture != NULL) binding->texcoord = texture->id;
        mesh->solid = surface && x3d_internal_document_boolean(conversion, node, "solid");
        mesh->geometry_type = node->type;
        if (status == SULFUR_STATUS_SUCCESS && surface && !trimmed && mesh->primitive != NULL) {
            struct x3d_nurbs_geometry *geometry = calloc(1,sizeof(*geometry));
            if (geometry == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
            else {
                geometry->control = nurbs;
                geometry->texture = tex;
                geometry->settings = settings;
                geometry->settings.limits.cancelled = NULL;
                geometry->settings.limits.user = NULL;
                geometry->settings.texture = settings.texture != NULL ? &geometry->texture.surface : NULL;
                if (tex.surface.control_points == linear_points) {
                    memcpy(geometry->linear_points,linear_points,sizeof(linear_points));
                    memcpy(geometry->linear_knots,linear_knots,sizeof(linear_knots));
                    geometry->texture.surface.control_points = geometry->linear_points;
                    geometry->texture.surface.u.knots = geometry->linear_knots;
                    geometry->texture.surface.v.knots = geometry->linear_knots;
                }
                mesh->nurbs = geometry;
                return status;
            }
        }
    }
    x3d_internal_nurbs_destroy(&tex);
    x3d_internal_nurbs_destroy(&nurbs);
    return status;
}

static sulfur_status text_from_document(struct conversion *conversion, const sulfur_x3d_node *node, struct x3d_mesh *mesh)
{
    mesh->is_text = true;
    mesh->geometry_type = "Text";
    sulfur_x3d *model = conversion->model;
    const sulfur_x3d_document *document = conversion->document;
    mesh->routed_text = geometry_field_has_route(document,node,"string");
    const sulfur_x3d_node *style = NULL;
    x3d_internal_inspect_fields(conversion, node, "string length maxExtent solid");
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child); child != NULL;
         child = sulfur_x3d_get_node(document, child->next_sibling)) {
        if (strcmp(child->type, "FontStyle") != 0) {
            x3d_internal_unsupported(conversion, child, NULL, "Unsupported Text child");
            continue;
        }
        const sulfur_x3d_node *resolved = x3d_internal_resolved_node(conversion, child, "fontStyle", true);
        if (resolved == NULL) continue;
        if (style != NULL) return x3d_internal_invalid_field(conversion, child, "containerField", "Text has more than one FontStyle");
        style = resolved;
    }

    sulfur_spatial_text_options options = sulfur_spatial_text_options_default();
    sulfur_font_style face = SULFUR_FONT_PLAIN;
    struct x3d_binding *style_binding = style != NULL ? &model->bindings[style->id] : NULL;
    if (style_binding != NULL && style_binding->published.font_style == UINT32_MAX) {
        x3d_internal_inspect_fields(conversion, style, "family style size spacing horizontal leftToRight topToBottom justify language");
        x3d_internal_inspect_children(conversion, style);
        options.size = x3d_internal_document_number(conversion, style, "size", 1);
        options.spacing = x3d_internal_document_number(conversion, style, "spacing", 1);
        if (!(options.size > 0)) return x3d_internal_invalid_field(conversion, style, "size", "FontStyle size must be positive");
        if (!(options.spacing >= 0)) return x3d_internal_invalid_field(conversion, style, "spacing", "FontStyle spacing cannot be negative");
        options.horizontal = x3d_internal_document_boolean(conversion, style, "horizontal");
        options.left_to_right = x3d_internal_document_boolean(conversion, style, "leftToRight");
        options.top_to_bottom = x3d_internal_document_boolean(conversion, style, "topToBottom");
        const sulfur_x3d_field *justify = sulfur_x3d_find_field(document, style->id, "justify");
        if (justify != NULL) {
            if (justify->count > 2) return x3d_internal_invalid_field(conversion, style, "justify", "FontStyle accepts two alignment values");
            const char *names[] = {"BEGIN","FIRST","MIDDLE","END"};
            sulfur_text_alignment *alignment[] = {&options.major,&options.minor};
            for (size_t i = 0; i < justify->count; ++i) {
                const char *name = justify->value.strings[i];
                if (*name == '\0') continue;
                unsigned j = 0;
                while (j < sizeof(names) / sizeof(*names) && strcmp(name, names[j]) != 0) ++j;
                if (j == sizeof(names) / sizeof(*names)) {
                    return x3d_internal_invalid_field(conversion, style, "justify", "Unknown FontStyle alignment");
                }
                *alignment[i] = (sulfur_text_alignment)j;
            }
        }
        const sulfur_x3d_field *font_style = sulfur_x3d_find_field(document, style->id, "style");
        if (font_style != NULL) {
            const char *name = font_style->value.strings[0];
            if (strcmp(name, "BOLD") == 0) face = SULFUR_FONT_BOLD;
            else if (strcmp(name, "ITALIC") == 0) face = SULFUR_FONT_ITALIC;
            else if (strcmp(name, "BOLDITALIC") == 0) face = SULFUR_FONT_BOLD_ITALIC;
            else if (*name != '\0' && strcmp(name, "PLAIN") != 0) {
                return x3d_internal_invalid_field(conversion, style, "style", "Unknown FontStyle face");
            }
        }
        const sulfur_x3d_field *language = sulfur_x3d_find_field(document, style->id, "language");
        if (language != NULL && *language->value.strings[0] != '\0') {
            style_binding->language = strdup(language->value.strings[0]);
            if (style_binding->language == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            if (strcmp(style_binding->language, "en") != 0 && strncmp(style_binding->language, "en-", 3) != 0) {
                x3d_internal_unsupported(conversion, style, "language", "Language-specific text shaping is unavailable");
            }
        }
        style_binding->text_options = options;
        style_binding->font_face = face;
        style_binding->published.font_style = style->id;
    } else if (style_binding != NULL) {
        options = style_binding->text_options;
        face = style_binding->font_face;
    }
    if (style != NULL) model->bindings[node->id].published.font_style = style->id;

    const sulfur_x3d_field *lengths = sulfur_x3d_find_field(document, node->id, "length");
    if (lengths != NULL) {
        for (size_t i = 0; i < lengths->count; ++i) {
            if (lengths->value.numbers[i] < 0) return x3d_internal_invalid_field(conversion, node, "length", "Text length cannot be negative");
        }
    }
    options.max_extent = x3d_internal_document_number(conversion, node, "maxExtent", 0);
    if (options.max_extent < 0) return x3d_internal_invalid_field(conversion, node, "maxExtent", "Text maxExtent cannot be negative");
    const sulfur_x3d_field *solid = sulfur_x3d_find_field(document, node->id, "solid");
    options.solid = solid != NULL && solid->value.boolean;
    const sulfur_x3d_field *strings = sulfur_x3d_find_field(document, node->id, "string");
    if ((strings == NULL || strings->count == 0) && !mesh->routed_text) return SULFUR_STATUS_SUCCESS;

    sulfur_font *font = style_binding != NULL ? style_binding->font : NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (font == NULL) {
        if (style_binding != NULL && style_binding->font_resolved) return SULFUR_STATUS_SUCCESS;
        const sulfur_x3d_field *families = style != NULL ? sulfur_x3d_find_field(document, style->id, "family") : NULL;
        if (conversion->composition->font_cache == NULL) {
            status = sulfur_font_cache_create(&conversion->composition->font_cache);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_font_cache_resolve(conversion->composition->font_cache, families != NULL ? families->value.strings : NULL,
                families != NULL ? families->count : 0, face, &font);
        }
        if (status == SULFUR_STATUS_UNSUPPORTED) {
            if (style_binding != NULL) style_binding->font_resolved = true;
            x3d_internal_conversion_warning(conversion, style != NULL ? style : node, style != NULL ? "family" : NULL, "No compatible TrueType font",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY, false);
            return SULFUR_STATUS_SUCCESS;
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (style_binding != NULL) {
            style_binding->font = font;
            style_binding->font_resolved = true;
        }
    }

    const sulfur_mesh_limits limits = {.max_indices = 262144, .max_retained_bytes = 16U << 20, .max_temporary_bytes = 32U << 20};
    mesh->text_font = font;
    mesh->text_layout = options;
    status = sulfur_spatial_text_build(font, strings != NULL ? strings->value.strings : NULL, strings != NULL ? strings->count : 0,
        lengths != NULL ? lengths->value.numbers : NULL, lengths != NULL ? lengths->count : 0, &options, &limits, &mesh->text);
    if (status == SULFUR_STATUS_INVALID_RANGE) return x3d_internal_geometry_limit(conversion, node, "string", "Text exceeds its layout or geometry limits");
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (mesh->text.missing_glyphs != 0) x3d_internal_conversion_warning(conversion, node, "string", "Missing glyphs use the font's fallback character",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY, true);
    if (mesh->text.mesh != NULL) {
        mesh->explicit_mesh = mesh->text.mesh;
        mesh->asset = *sulfur_mesh_view(mesh->text.mesh);
    } else if (mesh->routed_text) {
        mesh->sections[0] = (sulfur_mesh_section){.topology = SULFUR_MESH_TRIANGLES};
        mesh->asset.sections = mesh->sections;
        mesh->asset.section_count = 1;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool same_geometry_fields(const sulfur_x3d_document *document,const sulfur_x3d_node *a,const sulfur_x3d_node *b)
{
    if (a->field_count != b->field_count) return false;
    for (size_t i = 0; i < a->field_count; ++i) {
        const sulfur_x3d_field *left = sulfur_x3d_get_field(document,a->first_field+i);
        const sulfur_x3d_field *right = sulfur_x3d_get_field(document,b->first_field+i);
        if (strcmp(left->name,right->name) != 0 || strcmp(left->raw,right->raw) != 0) return false;
    }
    return true;
}

sulfur_status x3d_internal_resolve_geometry(struct conversion *conversion, const sulfur_x3d_node *node)
{
    struct x3d_binding *binding = &conversion->model->bindings[node->id];
    if (binding->resource_ready) {
        return SULFUR_STATUS_SUCCESS;
    }
    binding->resource_ready = true;
    const sulfur_x3d_document *document = conversion->document;
    const uint32_t origin = x3d_document_original_node(document,node->id);
    const char *defining_source = x3d_document_node_source(document,node->id);
    if (origin != node->id && x3d_internal_primitive_type(node->type) != X3D_UNKNOWN && node->first_child == UINT32_MAX) {
        for (struct x3d_mesh *candidate = conversion->model->meshes; candidate != NULL; candidate = candidate->next) {
            const sulfur_x3d_node *previous = sulfur_x3d_get_node(document,candidate->geometry_source);
            if (previous != NULL && x3d_document_original_node(document,previous->id) == origin &&
                x3d_document_node_source(document,previous->id) == defining_source &&
                same_geometry_fields(document,node,previous)) {
                binding->geometry = candidate;
                return SULFUR_STATUS_SUCCESS;
            }
        }
    }

    struct x3d_mesh *mesh = calloc(1, sizeof(*mesh));
    if (mesh == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    mesh->geometry_source = node->id;
    mesh->index = UINT32_MAX;
    const struct x3d_geometry_type *type = x3d_internal_explicit_geometry(node->type);
    const enum x3d_planar_type planar = x3d_internal_planar_geometry(node->type);
    sulfur_status status = strcmp(node->type, "Text") == 0 ? text_from_document(conversion, node, mesh) :
        strcmp(node->type, "ElevationGrid") == 0 ? elevation_from_document(conversion, node, mesh) :
        strcmp(node->type, "Extrusion") == 0 ? extrusion_from_document(conversion, node, mesh) :
        planar != X3D_PLANAR_NONE ? planar_from_document(conversion, node, planar, mesh) :
        x3d_internal_nurbs_renderable(node->type) ?
            nurbs_from_document(conversion, node, mesh) :
        type == NULL ? geometry_from_document(conversion, node, mesh) :
            x3d_internal_explicit_mesh_from_document(conversion, node, type, mesh);
    uint64_t bytes = sizeof(*mesh);
    if (mesh->nurbs != NULL)
        bytes += sizeof(*mesh->nurbs) + nurbs_retained_bytes(&mesh->nurbs->control) + nurbs_retained_bytes(&mesh->nurbs->texture);
    if (mesh->extrusion != NULL) {
        const sulfur_primitive_extrusion_desc *desc = &mesh->extrusion->desc;
        bytes += sizeof(*mesh->extrusion) + (uint64_t)desc->cross_section_count*sizeof(*desc->cross_section) +
            (uint64_t)desc->spine_count*sizeof(*desc->spine) + (uint64_t)desc->scale_count*sizeof(*desc->scales) +
            (uint64_t)desc->orientation_count*sizeof(*desc->orientations);
    }
    if (status == SULFUR_STATUS_SUCCESS && mesh->primitive != NULL) {
        status = sulfur_mesh_asset_from_primitive(mesh->primitive, mesh->sections,
            sizeof(mesh->sections) / sizeof(*mesh->sections), &mesh->asset);
        const sulfur_mesh_asset *asset = &mesh->asset;
        bytes += (uint64_t)asset->vertex_count * (2 * sizeof(sulfur_vec3f) + sizeof(sulfur_vec2f) +
            (asset->colors != NULL ? sizeof(sulfur_vec4f) : 0) + (asset->tangents != NULL ? sizeof(sulfur_vec4f) : 0) +
            (mesh->primitive->source_vertices != NULL ? sizeof(uint32_t) : 0) +
            (mesh->primitive->position_ids != NULL ? sizeof(uint32_t) : 0)) +
            (uint64_t)asset->index_count * sizeof(uint32_t) +
            (mesh->primitive->source_cells != NULL ? (uint64_t)(asset->index_count / 3U) * sizeof(uint32_t) : 0) +
            sizeof(*mesh->primitive) + mesh->primitive->section_count * sizeof(*mesh->primitive->sections);
    } else if (status == SULFUR_STATUS_SUCCESS && mesh->explicit_mesh != NULL) {
        sulfur_mesh_memory memory;
        status = sulfur_mesh_get_memory(mesh->explicit_mesh, &memory);
        if (status == SULFUR_STATUS_SUCCESS) {
            bytes += memory.retained_bytes;
        }
    }
    bytes += mesh->text.line_count * sizeof(*mesh->text.lines);
    if (status == SULFUR_STATUS_SUCCESS && mesh->extrusion != NULL && mesh->primitive != NULL) {
        size_t mapped;
        const size_t available = conversion->composition->config->composition.max_geometry_bytes -
            conversion->composition->geometry_bytes - conversion->model->geometry_bytes;
        status = sulfur_mesh_map_primitive_sources(mesh->primitive, bytes < available ? available - (size_t)bytes : 0,
            &mesh->extrusion->mappings, &mesh->extrusion->mapping_storage, &mapped);
        if (status == SULFUR_STATUS_INVALID_RANGE)
            status = x3d_internal_geometry_limit(conversion, node, "crossSection", "Extrusion source maps exceed the composition limit");
        bytes += mapped;
    }
    if (status == SULFUR_STATUS_SUCCESS && (mesh->asset.section_count != 0 || mesh->is_text ||
        (mesh->extrusion != NULL && node->def != NULL))) {
        if (bytes > conversion->composition->config->composition.max_geometry_bytes -
        conversion->composition->geometry_bytes - conversion->model->geometry_bytes) {
            x3d_internal_conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, node, NULL,
                "Generated X3D geometry exceeds the composition limit");
            status = SULFUR_STATUS_INVALID_RANGE;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            conversion->model->geometry_bytes += bytes;
            mesh->first_shape = UINT32_MAX;
            mesh->next = conversion->model->meshes;
            conversion->model->meshes = mesh;
            binding->geometry = mesh;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    sulfur_primitive_mesh_destroy(mesh->primitive);
    x3d_internal_destroy_extrusion(mesh->extrusion);
    x3d_internal_destroy_nurbs_geometry(mesh->nurbs);
    if (mesh->is_text) sulfur_spatial_text_destroy(&mesh->text);
    else sulfur_mesh_destroy(mesh->explicit_mesh);
    free(mesh);
    return status;
}

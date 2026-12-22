#define _GNU_SOURCE
#include "x3d_internal.h"

#include "src/scene/scene_internal.h"

struct x3d_hanim_joint {
    const sulfur_x3d_node *node;
    sulfur_skin_joint binding;
    sulfur_mat4d inverse_bind;
};

struct x3d_hanim_skin {
    struct x3d_hanim_joint *joints;
    uint32_t count, capacity;
    const sulfur_x3d_node *coordinate, *normal;
    const sulfur_x3d_field *bind_points, *bind_normals;
    const sulfur_x3d_field *joint_fields[3];
    uint32_t *joint_order;
    uint32_t joint_order_count;
    uint32_t point_count;
    uint32_t humanoid_definition;
    sulfur_skin_weights weights;
};

struct x3d_hanim_displacer {
    const sulfur_x3d_node *node;
    uint32_t joint;
};

struct x3d_hanim_geometry {
    const struct x3d_hanim_skin *skin;
    const sulfur_x3d_node *coordinate;
    uint32_t point_count;
    struct x3d_hanim_displacer *displacers;
    uint32_t count, capacity, visits;
};

static const struct x3d_interpolator_type interpolator_types[] = {
    {"ScalarInterpolator", SULFUR_X3D_SFFLOAT, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 1},
    {"PositionInterpolator", SULFUR_X3D_SFVEC3F, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 3},
    {"PositionInterpolator2D", SULFUR_X3D_SFVEC2F, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 2},
    {"OrientationInterpolator", SULFUR_X3D_SFROTATION, SULFUR_ANIMATION_INTERPOLATE_ROTATION, .components = 4},
    {"ColorInterpolator", SULFUR_X3D_SFCOLOR, SULFUR_ANIMATION_INTERPOLATE_COLOR, .components = 3},
    {"CoordinateInterpolator", SULFUR_X3D_MFVEC3F, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 3, .array = true},
    {"CoordinateInterpolator2D", SULFUR_X3D_MFVEC2F, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 2, .array = true},
    {"NormalInterpolator", SULFUR_X3D_MFVEC3F, SULFUR_ANIMATION_INTERPOLATE_NORMALS, .components = 3, .array = true},
    {"SplineScalarInterpolator", SULFUR_X3D_SFFLOAT, SULFUR_ANIMATION_INTERPOLATE_SPLINE, .components = 1},
    {"SplinePositionInterpolator", SULFUR_X3D_SFVEC3F, SULFUR_ANIMATION_INTERPOLATE_SPLINE, .components = 3},
    {"SplinePositionInterpolator2D", SULFUR_X3D_SFVEC2F, SULFUR_ANIMATION_INTERPOLATE_SPLINE, .components = 2},
    {"SquadOrientationInterpolator", SULFUR_X3D_SFROTATION, SULFUR_ANIMATION_INTERPOLATE_SQUAD, .components = 4},
    {"EaseInEaseOut", SULFUR_X3D_SFFLOAT, SULFUR_ANIMATION_INTERPOLATE_EASE, .components = 2},
    {"NurbsPositionInterpolator", SULFUR_X3D_SFVEC3F, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 3, .nurbs = true},
    {"NurbsOrientationInterpolator", SULFUR_X3D_SFROTATION, SULFUR_ANIMATION_INTERPOLATE_ROTATION, .components = 4, .nurbs = true},
    {"NurbsSurfaceInterpolator", SULFUR_X3D_SFVEC3F, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 3, .nurbs = true, .surface = true},
};

const struct x3d_interpolator_type *x3d_internal_interpolator_type(const char *name)
{
    for (size_t i = 0; i < sizeof(interpolator_types)/sizeof(interpolator_types[0]); ++i) {
        if (strcmp(interpolator_types[i].name, name) == 0) {
            return &interpolator_types[i];
        }
    }
    return NULL;
}

void x3d_internal_interpolator_destroy(struct x3d_interpolator *interpolator)
{
    if (interpolator != NULL) {
        free((void *)interpolator->info.def);
        sulfur_animation_interpolator_destroy(interpolator->keys);
        free(interpolator->authored_values);
        x3d_internal_nurbs_destroy(&interpolator->nurbs);
        free(interpolator);
    }
}

static uint64_t x3d_key_bytes(const struct x3d_interpolator_type *type, const sulfur_x3d_interpolator_values *values)
{
    const uint64_t outputs = values->key_count != 0 ? values->value_count / values->key_count : 0;
    return sizeof(double) * ((uint64_t)values->key_count + (uint64_t)type->components *
        ((uint64_t)values->value_count + values->velocity_count)) + sizeof(float)*type->components*outputs;
}

static sulfur_status x3d_repair_rotation_axes(const struct conversion *conversion, const struct x3d_interpolator_type *type,
    const sulfur_x3d_interpolator_values *values, double **out)
{
    *out = NULL;
    const sulfur_x3d_configuration *config = conversion->composition->config;
    if (type->output != SULFUR_X3D_SFROTATION || type->components != 4 || values->values == NULL ||
        values->value_count == 0 || config == NULL ||
        (!config->recover_malformed_assets && !config->skip_invalid_interpolators)) {
        return SULFUR_STATUS_SUCCESS;
    }
    bool repair = false;
    for (uint32_t i = 0; i < values->value_count; ++i) {
        const double *rotation = values->values + (size_t)i * 4;
        const sulfur_vec3d axis = {rotation[0], rotation[1], rotation[2]};
        if (rotation[3] != 0 && sulfur_vec3d_length(axis) <= 1e-12) repair = true;
    }
    if (!repair) return SULFUR_STATUS_SUCCESS;
    double *copy = malloc((size_t)values->value_count * 4 * sizeof(*copy));
    if (copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    memcpy(copy, values->values, (size_t)values->value_count * 4 * sizeof(*copy));
    for (uint32_t i = 0; i < values->value_count; ++i) {
        double *rotation = copy + (size_t)i * 4;
        const sulfur_vec3d axis = {rotation[0], rotation[1], rotation[2]};
        if (rotation[3] != 0 && sulfur_vec3d_length(axis) <= 1e-12) {
            rotation[0] = 0;
            rotation[1] = 0;
            rotation[2] = 1;
            rotation[3] = 0;
        }
    }
    *out = copy;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status x3d_interpolator_keys(const struct x3d_interpolator *interpolator,
    const sulfur_x3d_interpolator_values *values, sulfur_animation_interpolator **sampler)
{
    const struct x3d_interpolator_type *type = interpolator->type;
    if ((!type->array && values->key_count != values->value_count) ||
        (values->key_count != 0 && values->keys == NULL) ||
        (values->value_count != 0 && values->values == NULL) ||
        (values->velocity_count != 0 && values->velocities == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (values->key_count > 65536 || x3d_key_bytes(type, values) > X3D_INTERPOLATOR_BYTES) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (uint32_t i = 0; i < values->key_count; ++i) {
        if (fabs(values->keys[i]) > FLT_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    const sulfur_animation_interpolator_description description = {
        .mode = type->mode, .keys = values->keys, .values = values->values, .velocities = values->velocities,
        .key_count = values->key_count, .value_count = values->value_count, .velocity_count = values->velocity_count,
        .components = type->components, .closed = values->closed, .normalize_velocity = values->normalize_velocity,
    };
    return type->output == SULFUR_X3D_SFROTATION ?
        sulfur_animation_interpolator_create_axis_angle(&description, interpolator->angle_unit, sampler) :
        sulfur_animation_interpolator_create(&description, sampler);
}

static sulfur_status x3d_load_interpolator(struct conversion *conversion, const sulfur_x3d_node *node,
    const struct x3d_interpolator_type *type)
{
    sulfur_x3d *model = conversion->model;
    const sulfur_x3d_document *document = conversion->document;
    if (model->interpolator_count + conversion->composition->interpolator_count >= X3D_INTERPOLATOR_COUNT) {
        return x3d_internal_geometry_limit(conversion, node, NULL, "Composed interpolator count limit exceeded");
    }
    const bool easing = type->mode == SULFUR_ANIMATION_INTERPOLATE_EASE;
    struct x3d_interpolator *interpolator = calloc(1, sizeof(*interpolator));
    if (interpolator == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    model->bindings[node->id].interpolator = interpolator;
    interpolator->type = type;
    interpolator->angle_unit = conversion->angle_unit;
    interpolator->info = (sulfur_x3d_interpolator_information){.node_type = type->name, .source_node = node->id,
        .input_field = "set_fraction", .input_type = type->surface ? SULFUR_X3D_SFVEC2F : SULFUR_X3D_SFFLOAT,
        .output_field = type->surface ? "position_changed" : easing ? "modifiedFraction_changed" : "value_changed",
        .output_type = type->output, .normal_field = type->surface ? "normal_changed" : NULL,
        .normal_type = type->surface ? SULFUR_X3D_SFVEC3F : SULFUR_X3D_RAW,
        .upper = {1,1}};
    if (node->def != NULL) {
        interpolator->info.def = strdup(node->def);
        if (interpolator->info.def == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    uint64_t bytes = sizeof(*interpolator);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (type->nurbs) {
        const sulfur_x3d_node *control = NULL;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child);
             child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document, child->next_sibling)) {
            if (strcmp(child->type,"Coordinate") == 0 || strcmp(child->type,"CoordinateDouble") == 0) {
                status = x3d_internal_nurbs_child(conversion, child, "controlPoint", &control);
            } else if (strncmp(child->type,"Metadata",8) != 0) {
                x3d_internal_unsupported(conversion, child, NULL, "Unsupported NURBS interpolator child");
            }
        }
        const sulfur_x3d_field *points = control != NULL ? sulfur_x3d_find_field(document, control->id, "point") : NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = x3d_internal_nurbs_load(conversion, node, points, type->surface, true, &interpolator->nurbs);
        }
        struct x3d_nurbs *nurbs = &interpolator->nurbs;
        if (status == SULFUR_STATUS_SUCCESS && nurbs->points != NULL) {
            sulfur_nurbs_axis *axes[] = {&nurbs->surface.u, &nurbs->surface.v};
            bytes += (size_t)axes[0]->count*(type->surface ? axes[1]->count : 1U) * sizeof(sulfur_vec3d) +
                nurbs->surface.weight_count*sizeof(double);
            for (unsigned i = 0; i < (type->surface ? 2U : 1U); ++i) {
                sulfur_nurbs_axis *axis = axes[i];
                bytes += (size_t)axis->knot_count*sizeof(double);
                if (nurbs->knots[i] == NULL) {
                    nurbs->knots[i] = malloc(axis->knot_count*sizeof(double));
                    if (nurbs->knots[i] == NULL) {
                        return SULFUR_STATUS_ALLOCATION_FAILED;
                    }
                    memcpy(nurbs->knots[i], axis->knots, axis->knot_count*sizeof(double));
                    axis->knots = nurbs->knots[i];
                }
                sulfur_vec2d domain;
                if (sulfur_nurbs_axis_domain(axis, &domain) != SULFUR_STATUS_SUCCESS) {
                    return x3d_internal_invalid_field(conversion, node, "knot", "Invalid NURBS interpolator domain");
                }
                if (i == 0) {
                    interpolator->info.lower.x = domain.x;
                    interpolator->info.upper.x = domain.y;
                } else {
                    interpolator->info.lower.y = domain.x;
                    interpolator->info.upper.y = domain.y;
                }
            }
        }
    } else {
        const sulfur_x3d_field *key = sulfur_x3d_find_field(document, node->id, "key");
        const sulfur_x3d_field *value = sulfur_x3d_find_field(document, node->id, easing ? "easeInEaseOut" : "keyValue");
        const sulfur_x3d_field *velocity = sulfur_x3d_find_field(document, node->id, "keyVelocity");
        const sulfur_x3d_field *closed = sulfur_x3d_find_field(document, node->id, "closed");
        const sulfur_x3d_field *normalize = sulfur_x3d_find_field(document, node->id, "normalizeVelocity");
        sulfur_x3d_interpolator_values fields = {
            .keys = key != NULL ? key->value.numbers : NULL, .key_count = key != NULL ? key->count : 0,
            .values = value != NULL ? value->value.numbers : NULL, .value_count = value != NULL ? value->count : 0,
            .velocities = velocity != NULL ? velocity->value.numbers : NULL, .velocity_count = velocity != NULL ? velocity->count : 0,
            .closed = closed != NULL && closed->value.boolean, .normalize_velocity = normalize != NULL && normalize->value.boolean};
        double *repaired_rotations = NULL;
        status = x3d_repair_rotation_axes(conversion, type, &fields, &repaired_rotations);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (repaired_rotations != NULL) fields.values = repaired_rotations;
        const size_t key_components = fields.key_count;
        const size_t value_components = (size_t)fields.value_count*type->components;
        const size_t velocity_components = (size_t)fields.velocity_count*type->components;
        const size_t components = key_components + value_components + velocity_components;
        bytes += x3d_key_bytes(type, &fields) + components*sizeof(double);
        if (bytes <= X3D_INTERPOLATOR_BYTES - conversion->composition->interpolator_bytes - model->interpolator_bytes) {
            status = x3d_interpolator_keys(interpolator, &fields, &interpolator->keys);
            if (status == SULFUR_STATUS_SUCCESS && components != 0) {
                double *retained = malloc(components*sizeof(*retained));
                if (retained == NULL) {
                    free(repaired_rotations);
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                interpolator->authored_values = retained;
                interpolator->authored = fields;
                if (key_components != 0) memcpy(retained,fields.keys,key_components*sizeof(*retained));
                if (value_components != 0) memcpy(retained+key_components,fields.values,value_components*sizeof(*retained));
                if (velocity_components != 0)
                    memcpy(retained+key_components+value_components,fields.velocities,velocity_components*sizeof(*retained));
                interpolator->authored.keys = key_components != 0 ? retained : NULL;
                interpolator->authored.values = value_components != 0 ? retained+key_components : NULL;
                interpolator->authored.velocities = velocity_components != 0 ? retained+key_components+value_components : NULL;
            }
        }
        if (status == SULFUR_STATUS_INVALID_ARGUMENT) {
            free(repaired_rotations);
            return x3d_internal_invalid_field(conversion, node, "keyValue", "Invalid interpolator keys or values");
        }
        if (fields.key_count != 0) {
            interpolator->info.key_count = fields.key_count;
            interpolator->info.lower.x = fields.keys[0];
            interpolator->info.upper.x = fields.keys[fields.key_count-1];
        }
        free(repaired_rotations);
    }
    if (status == SULFUR_STATUS_INVALID_RANGE ||
        bytes > X3D_INTERPOLATOR_BYTES - conversion->composition->interpolator_bytes - model->interpolator_bytes) {
        return x3d_internal_geometry_limit(conversion, node, NULL, "Interpolator data exceeds the composition limit");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        ++model->interpolator_count;
        model->interpolator_bytes += bytes;
        x3d_internal_inspect_fields(conversion, node, type->nurbs ? "knot order weight uDimension vDimension uOrder vOrder uKnot vKnot" :
            "key keyValue keyVelocity closed normalizeVelocity easeInEaseOut");
    }
    return status;
}

sulfur_status x3d_internal_prepare_interpolators(struct conversion *conversion, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(conversion->document, i);
        const struct x3d_interpolator_type *type = node->use == NULL ? x3d_internal_interpolator_type(node->type) : NULL;
        if (type == NULL) {
            continue;
        }
        const sulfur_x3d_node *parent = sulfur_x3d_get_node(conversion->document, node->parent);
        while (parent != NULL && strcmp(parent->type, "ProtoDeclare") != 0 &&
            strcmp(parent->type, "ExternProtoDeclare") != 0 && strcmp(parent->type, "Script") != 0) {
            parent = sulfur_x3d_get_node(conversion->document, parent->parent);
        }
        if (parent == NULL) {
            sulfur_x3d_document_diagnostic ignored = {0};
            sulfur_x3d_document_diagnostic *diagnostic = conversion->diagnostic;
            const bool skip = conversion->composition->config->skip_invalid_interpolators;
            if (skip) conversion->diagnostic = &ignored;
            const sulfur_status status = x3d_load_interpolator(conversion, node, type);
            conversion->diagnostic = diagnostic;
            if (skip && status == SULFUR_STATUS_INVALID_ARGUMENT) {
                struct x3d_binding *binding = &conversion->model->bindings[i];
                x3d_internal_interpolator_destroy(binding->interpolator);
                binding->interpolator = NULL;
                x3d_internal_conversion_warning(conversion,node,ignored.field, "Skipped interpolator with invalid keys or values",
                SULFUR_X3D_DIAGNOSTIC_FIELD, false);
                continue;
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                if (skip && diagnostic != NULL) *diagnostic = ignored;
                return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_publish_interpolators(struct composition *composition)
{
    sulfur_x3d *model = composition->root;
    if (composition->interpolator_count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    model->interpolators = calloc(composition->interpolator_count, sizeof(*model->interpolators));
    if (model->interpolators == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    model->authored_interpolator_count = model->interpolator_count = composition->interpolator_count;
    uint32_t index = 0;
    for (sulfur_x3d *source = model; source != NULL; source = source->next_document) {
        for (uint32_t i = 0; i < source->binding_count; ++i) {
            struct x3d_interpolator *interpolator = source->bindings[i].interpolator;
            if (interpolator != NULL) {
                interpolator->index = index;
                interpolator->info.document = source->document_index;
                model->interpolators[index++] = interpolator;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool hanim_container(const sulfur_x3d_node *node,const char *field)
{
    return node->container_field != NULL && strcmp(node->container_field,field) == 0;
}

static const sulfur_x3d_node *hanim_child(struct conversion *conversion,const sulfur_x3d_node *parent,
    const char *field,const char *types)
{
    const sulfur_x3d_document *document = conversion->document;
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(document,parent->first_child); node != NULL;
        node = sulfur_x3d_get_node(document,node->next_sibling)) {
        if (!hanim_container(node,field)) continue;
        if (!x3d_internal_token_in(types,node->type)) {
            x3d_internal_conversion_warning(conversion,node,"containerField", "Unexpected HAnim property node type",
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE, false);
            continue;
        }
        return x3d_internal_resolved_node(conversion,node,field,true);
    }
    return NULL;
}

static const double *hanim_binding_values(const sulfur_x3d_field *field,uint32_t slot,unsigned tuple)
{
    if (field == NULL || field->count == 0) return NULL;
    if (field->count == 1) return field->value.numbers;
    return slot < field->count ? field->value.numbers+(size_t)slot*tuple : NULL;
}

static sulfur_status hanim_joint_bindings(struct conversion *conversion,struct x3d_hanim_skin *skin,
    uint32_t definition,sulfur_mat4d parent)
{
    const sulfur_status active = x3d_internal_composition_status(conversion->composition);
    if (active != SULFUR_STATUS_SUCCESS) return active;
    const sulfur_scene *scene = conversion->model->scene;
    const sulfur_scene_node *entry = sulfur_scene_get_definition(scene,definition);
    if (entry == NULL || !entry->joint) return SULFUR_STATUS_SUCCESS;
    const sulfur_x3d_node *joint = sulfur_x3d_get_node(conversion->document,(uint32_t)entry->id);
    if (joint == NULL || skin->count >= X3D_HANIM_JOINT_LIMIT) {
        return x3d_internal_geometry_limit(conversion,joint,NULL,"HAnim skeleton exceeds the joint limit");
    }
    for (uint32_t i = 0; i < skin->count; ++i) {
        if (skin->joints[i].binding.node == definition) {
            return x3d_internal_invalid_field(conversion,joint,NULL,"Skin joint appears at multiple positions in the same skeleton");
        }
    }
    uint32_t slot = UINT32_MAX;
    for (uint32_t i = 0; i < skin->joint_order_count; ++i) {
        if (skin->joint_order[i] == joint->id) {
            slot = i;
            break;
        }
    }
    const double *translation = hanim_binding_values(skin->joint_fields[0],slot,3);
    const double *rotation = hanim_binding_values(skin->joint_fields[1],slot,4);
    const double *scale = hanim_binding_values(skin->joint_fields[2],slot,3);
    sulfur_spatial_transform transform = {
        .translation = translation != NULL ? x3d_internal_coordinate_value(translation) : (sulfur_vec3d){0},
        .center = x3d_internal_transform_vector(conversion,joint,"center",(sulfur_vec3d){0}),
        .scale = scale != NULL ? x3d_internal_coordinate_value(scale) : (sulfur_vec3d){1,1,1},
        .rotation = {0,0,0,1},
    };
    sulfur_status status = x3d_internal_transform_rotation(conversion,joint,"scaleOrientation",&transform.scale_orientation);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (rotation != NULL && rotation[3] != 0 &&
        sulfur_quatd_from_axis_angle(x3d_internal_coordinate_value(rotation),rotation[3]*conversion->angle_unit,&transform.rotation) != SULFUR_STATUS_SUCCESS) {
        return x3d_internal_invalid_field(conversion,joint,"jointBindingRotations","A nonzero binding rotation requires a nonzero axis");
    }
    if (transform.scale.x <= 0 || transform.scale.y <= 0 || transform.scale.z <= 0) {
        return x3d_internal_invalid_field(conversion,joint,"jointBindingScales","Joint binding scale components must be positive");
    }
    sulfur_mat4d local, bind, inverse;
    status = sulfur_transform_spatial_f64(&transform,&local);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    bind = sulfur_mat4d_multiply(parent,local);
    status = sulfur_transform_inverse_f64(bind,&inverse);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    struct x3d_hanim_joint record = {.node = joint,.inverse_bind = inverse,.binding = {.node = definition}};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_relative_f32(bind,(sulfur_vec3d){0},&record.binding.bind_world);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_relative_f32(inverse,(sulfur_vec3d){0},&record.binding.inverse_bind);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    void *grown = x3d_internal_grow(skin->joints,skin->count,&skin->capacity,sizeof(*skin->joints));
    if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    skin->joints = grown;
    skin->joints[skin->count++] = record;
    uint32_t count;
    const uint32_t *children = sulfur_scene_get_definition_children(scene,definition,&count);
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = hanim_joint_bindings(conversion,skin,children[i],bind);
    }
    return status;
}

static sulfur_status hanim_influences(struct conversion *conversion,struct x3d_hanim_skin *skin)
{
    if (skin->count == 0) return SULFUR_STATUS_SUCCESS;
    const sulfur_x3d_document *document = conversion->document;
    sulfur_skin_joint_weights *groups = calloc(skin->count,sizeof(*groups));
    if (groups == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t j = 0; j < skin->count; ++j) {
        const sulfur_x3d_node *joint = skin->joints[j].node;
        const sulfur_x3d_field *index = sulfur_x3d_find_field(document,joint->id,"skinCoordIndex");
        const sulfur_x3d_field *weight = sulfur_x3d_find_field(document,joint->id,"skinCoordWeight");
        const size_t count = index != NULL ? index->count : 0;
        if (count != (weight != NULL ? weight->count : 0)) {
            if (weight == NULL || weight->count < count || !conversion->composition->config->recover_malformed_assets) {
                free(groups);
                return x3d_internal_invalid_field(conversion,joint,"skinCoordWeight","Each skin coordinate index needs a matching weight");
            }
            x3d_internal_conversion_warning(conversion,joint,"skinCoordWeight", "Ignored surplus skin weights without matching coordinate indices",
                SULFUR_X3D_DIAGNOSTIC_FIELD, true);
        }
        groups[j] = (sulfur_skin_joint_weights){index != NULL ? index->value.integers : NULL,
            weight != NULL ? weight->value.numbers : NULL,count};
    }
    uint32_t invalid;
    const sulfur_status status = sulfur_skin_weights_from_joints(groups,skin->count,skin->point_count,
        X3D_GEOMETRY_ITEMS,&skin->weights,&invalid);
    free(groups);
    if (invalid == UINT32_MAX) return status == SULFUR_STATUS_INVALID_RANGE ?
        x3d_internal_geometry_limit(conversion,skin->joints[0].node,"skinCoordWeight","Skin influence limit exceeded") : status;
    const sulfur_x3d_node *joint = skin->joints[invalid].node;
    if (status == SULFUR_STATUS_INVALID_RANGE)
        return x3d_internal_invalid_field(conversion,joint,"skinCoordIndex","Skin coordinate index exceeds the source coordinate array");
    return x3d_internal_invalid_field(conversion,joint,"skinCoordWeight","Skin weights must be within [0, 1]");
}

static sulfur_status hanim_skin_mesh(struct conversion *conversion,const sulfur_x3d_node *node,
    const struct x3d_hanim_skin *skin,const sulfur_mesh_mappings *mapping,sulfur_mat4d geometry,
    struct x3d_deformation *deform)
{
    if (skin->count == 0) return SULFUR_STATUS_SUCCESS;
    const size_t joint_bytes = (size_t)skin->count*sizeof(*deform->joints);
    const size_t available = conversion->composition->config->composition.max_geometry_bytes -
        conversion->composition->geometry_bytes - conversion->model->geometry_bytes;
    sulfur_skin_weights weights;
    const sulfur_status remapped = joint_bytes <= available ?
        sulfur_skin_weights_remap(&skin->weights,mapping,X3D_GEOMETRY_ITEMS,available-joint_bytes,&weights) :
        SULFUR_STATUS_INVALID_RANGE;
    if (remapped == SULFUR_STATUS_INVALID_ARGUMENT)
        return x3d_internal_invalid_field(conversion,node,"skinCoord","Skin mesh does not use the humanoid coordinate array");
    if (remapped == SULFUR_STATUS_INVALID_RANGE)
        return x3d_internal_geometry_limit(conversion,node,"skinCoord","Generated skin exceeds the composition geometry limit");
    if (remapped != SULFUR_STATUS_SUCCESS) return remapped;
    deform->first_influence = weights.offsets;
    deform->influences = weights.influences;
    deform->joints = malloc(joint_bytes);
    if (deform->joints == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t j = 0; j < skin->count; ++j) {
        deform->joints[j] = skin->joints[j].binding;
        const sulfur_mat4d map = sulfur_mat4d_multiply(skin->joints[j].inverse_bind,geometry);
        const sulfur_status status = sulfur_transform_relative_f32(map,(sulfur_vec3d){0},&deform->joints[j].geometry_to_joint);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    deform->skin = (sulfur_scene_skin){.joints = deform->joints,.joint_count = skin->count,
        .first_influence = deform->first_influence,.influences = deform->influences,.influence_count = weights.influence_count,
        .joints_are_definitions = true,.relative_definitions = true,
        .skeleton_definition = skin->humanoid_definition,
        .binding_definition = conversion->model->bindings[node->id].published.definition};
    conversion->model->geometry_bytes += joint_bytes + ((size_t)weights.vertex_count+1U)*sizeof(*weights.offsets) +
        (size_t)weights.influence_count*sizeof(*weights.influences);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status hanim_collect_displacers(struct conversion *conversion,const sulfur_x3d_node *owner,
    uint32_t joint,struct x3d_hanim_geometry *geometry)
{
    const sulfur_x3d_document *document = conversion->document;
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(document,owner->first_child); node != NULL;
        node = sulfur_x3d_get_node(document,node->next_sibling)) {
        if (strcmp(node->type,"HAnimDisplacer") != 0 || !hanim_container(node,"displacers")) continue;
        const sulfur_x3d_node *source = x3d_internal_resolved_node(conversion,node,"displacers",true);
        if (source == NULL) continue;
        if (geometry->count >= X3D_HANIM_JOINT_LIMIT) {
            return x3d_internal_geometry_limit(conversion,source,"displacers","HAnim displacer limit exceeded");
        }
        void *grown = x3d_internal_grow(geometry->displacers,geometry->count,&geometry->capacity,sizeof(*geometry->displacers));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        geometry->displacers = grown;
        geometry->displacers[geometry->count++] = (struct x3d_hanim_displacer){source,joint};
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status hanim_morph_mesh(struct conversion *conversion,const struct x3d_hanim_geometry *source,
    const sulfur_mesh_mappings *mapping,sulfur_mat4d geometry,struct x3d_deformation *deform)
{
    const uint32_t count = source->count, vertices = mapping->vertex_count;
    if (count == 0) return SULFUR_STATUS_SUCCESS;
    const uint64_t bytes = (uint64_t)count *
        (sizeof(*deform->morphs)+sizeof(*deform->shapes)+sizeof(*deform->sources)+(uint64_t)vertices*sizeof(sulfur_vec3f));
    if (bytes > conversion->composition->config->composition.max_geometry_bytes - conversion->composition->geometry_bytes -
        conversion->model->geometry_bytes) {
        return x3d_internal_geometry_limit(conversion,source->displacers[0].node,"displacers","Generated morph data exceeds the composition geometry limit");
    }
    deform->morphs = calloc(count,sizeof(*deform->morphs));
    deform->shapes = calloc(count,sizeof(*deform->shapes));
    deform->sources = calloc(count,sizeof(*deform->sources));
    if (deform->morphs == NULL || deform->shapes == NULL || deform->sources == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_mat4d inverse = sulfur_mat4d_identity();
    if (source->skin == NULL) {
        const sulfur_status status = sulfur_transform_inverse_f64(geometry,&inverse);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    deform->morph_to_geometry = inverse;
    deform->source_points = source->point_count;
    sulfur_vec3f *points = calloc(source->point_count,sizeof(*points));
    if (points == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const sulfur_x3d_document *document = conversion->document;
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_x3d_node *node = source->displacers[i].node;
        const sulfur_x3d_field *index = sulfur_x3d_find_field(document,node->id,"coordIndex");
        const sulfur_x3d_field *delta = sulfur_x3d_find_field(document,node->id,"displacements");
        const sulfur_x3d_field *name = sulfur_x3d_find_field(document,node->id,"name");
        const size_t length = index != NULL ? index->count : 0;
        const float weight = x3d_internal_document_number(conversion,node,"weight",0);
        if (!isfinite(weight) || (delta != NULL && delta->count != 0 && delta->count != length)) {
            status = x3d_internal_invalid_field(conversion,node,"displacements","Displacers require finite weights and matching coordinate indices and offsets");
            break;
        }
        sulfur_vec3f *offsets = malloc((size_t)vertices*sizeof(*offsets));
        if (offsets == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        status = sulfur_mesh_map_sparse_offsets(mapping,source->point_count,
            index != NULL ? index->value.integers : NULL,length,
            delta != NULL ? delta->value.numbers : NULL,delta != NULL ? delta->count : 0,inverse,points,offsets);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(offsets);
            const bool bad_index = status == SULFUR_STATUS_INVALID_RANGE;
            status = x3d_internal_invalid_field(conversion,node,bad_index ? "coordIndex" : "displacements",
                bad_index ? "Displacer index exceeds the source coordinate array" :
                    "Displacer offsets exceed the mesh position range");
            break;
        }
        const char *label = name != NULL ? name->value.strings[0] : node->def;
        char *stored_name = label != NULL ? strdup(label) : NULL;
        if (label != NULL && stored_name == NULL) {
            free(offsets);
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        deform->shapes[i] = (sulfur_morph_shape){.weight = 1,.positions = offsets};
        deform->morphs[i] = (sulfur_scene_morph){.name = stored_name,.id = node->id,.shapes = &deform->shapes[i],
            .shape_count = 1,.default_weight = weight,.min_weight = -FLT_MAX,.max_weight = FLT_MAX,
            .joint_space = source->skin != NULL,.joint = source->displacers[i].joint};
        deform->sources[i] = node->id;
        ++deform->morph_count;
    }
    free(points);
    if (status == SULFUR_STATUS_SUCCESS) conversion->model->geometry_bytes += (size_t)bytes;
    return status;
}

static sulfur_status hanim_binding_geometry(struct conversion *conversion,const sulfur_x3d_node *node,
    const struct x3d_hanim_skin *skin,const sulfur_mesh_mappings *mapping,const struct x3d_mesh *mesh,
    struct x3d_deformation *deform,sulfur_mesh_asset *output)
{
    if (skin->bind_points == NULL && skin->bind_normals == NULL) return SULFUR_STATUS_SUCCESS;
    const uint32_t count = mapping->vertex_count;
    const size_t bytes = (size_t)count*sizeof(sulfur_vec3f)*((skin->bind_points != NULL)+(skin->bind_normals != NULL));
    if (bytes > conversion->composition->config->composition.max_geometry_bytes - conversion->composition->geometry_bytes -
        conversion->model->geometry_bytes) {
        return x3d_internal_geometry_limit(conversion,node,"skinBindingCoords","Binding geometry exceeds the composition geometry limit");
    }
    for (unsigned normal = 0; normal < 2; ++normal) {
        const sulfur_x3d_field *field = normal ? skin->bind_normals : skin->bind_points;
        if (field == NULL) continue;
        sulfur_vec3f **buffer = normal ? &deform->normals : &deform->positions;
        const sulfur_vec3f *original = normal ? output->normals : output->positions;
        if (normal && original == NULL) continue;
        *buffer = malloc((size_t)count*sizeof(**buffer));
        if (*buffer == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        const sulfur_status status = sulfur_mesh_map_vertex_vectors_ex(mapping,field->value.numbers,field->count,
            normal ? SULFUR_MESH_VECTOR_NORMAL : SULFUR_MESH_VECTOR_POSITION,
            mesh->rebased ? mesh->origin : (sulfur_vec3d){0},normal ? original : NULL,*buffer,count);
        if (status != SULFUR_STATUS_SUCCESS)
            return x3d_internal_invalid_field(conversion,node,field->name,"Binding geometry has an invalid source index or vector");
        if (normal) output->normals = *buffer;
        else output->positions = *buffer;
    }
    conversion->model->geometry_bytes += bytes;
    return sulfur_mesh_asset_recalculate_bounds(output);
}

static sulfur_status hanim_publish_geometry(struct conversion *conversion,struct x3d_hanim_geometry *source,
    uint32_t definition,sulfur_mat4d parent)
{
    const sulfur_status active = x3d_internal_composition_status(conversion->composition);
    if (active != SULFUR_STATUS_SUCCESS) return active;
    if (source->visits++ >= X3D_SCENE_OCCURRENCES) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_scene *scene = conversion->model->scene;
    const sulfur_scene_node *entry = sulfur_scene_get_definition(scene,definition);
    if (entry == NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_mat4d local = sulfur_transform_widen_f32(entry->local);
    if (entry->placement.enabled) {
        local.m[3] += entry->placement.position.x;
        local.m[7] += entry->placement.position.y;
        local.m[11] += entry->placement.position.z;
    }
    const sulfur_mat4d world = sulfur_mat4d_multiply(parent,local);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (entry->mesh != UINT32_MAX && entry->id < conversion->model->binding_count) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(conversion->document,(uint32_t)entry->id);
        struct x3d_binding *binding = &conversion->model->bindings[entry->id];
        struct x3d_mesh *mesh = binding->shape_geometry;
        if (mesh != NULL && mesh->explicit_mesh != NULL && source->coordinate != NULL && binding->published.coord == source->coordinate->id &&
            binding->deformation == NULL) {
            sulfur_mesh_mappings mapping;
            status = sulfur_mesh_get_mappings(mesh->explicit_mesh,&mapping);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (mapping.attribute_origins == NULL) return x3d_internal_invalid_field(conversion,node,"coord","Deformed meshes require source coordinate identities");
            for (uint32_t i = 0; i < mapping.vertex_count; ++i) {
                if (mapping.attribute_origins[i].position >= source->point_count) {
                    return x3d_internal_invalid_field(conversion,node,"coord","Deformed mesh contains an invalid source coordinate");
                }
            }
            struct x3d_deformation *deform = calloc(1,sizeof(*deform));
            if (deform == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            binding->deformation = deform;
            deform->source_mesh = mesh;
            sulfur_scene_mesh descriptor = x3d_internal_scene_mesh_descriptor(mesh);
            const sulfur_mat4d geometry = sulfur_mat4d_multiply(world,sulfur_transform_widen_f32(entry->geometry_to_node));
            if (source->skin != NULL) {
                status = hanim_binding_geometry(conversion,node,source->skin,&mapping,mesh,deform,&descriptor.geometry);
                if (status == SULFUR_STATUS_SUCCESS) status = hanim_skin_mesh(conversion,node,source->skin,&mapping,geometry,deform);
                if (deform->skin.joint_count != 0) descriptor.skin = &deform->skin;
            }
            if (status == SULFUR_STATUS_SUCCESS) status = hanim_morph_mesh(conversion,source,&mapping,geometry,deform);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            descriptor.morphs = deform->morphs;
            descriptor.morph_count = deform->morph_count;
            sulfur_scene_node updated = *entry;
            status = sulfur_scene_add_mesh(scene,&descriptor,&updated.mesh);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_set_definition(scene,definition,&updated);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            binding->published.mesh = updated.mesh;
        } else if (source->skin != NULL && source->coordinate != NULL && binding->published.coord != source->coordinate->id) {
            x3d_internal_conversion_warning(conversion,node,"coord", "Skin geometry does not reference the humanoid skinCoord array",
                SULFUR_X3D_DIAGNOSTIC_REFERENCE, false);
        }
    }
    uint32_t count;
    const uint32_t *children = sulfur_scene_get_definition_children(scene,definition,&count);
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = hanim_publish_geometry(conversion,source,children[i],world);
    }
    return status;
}

static sulfur_status hanim_humanoid_meshes(struct conversion *conversion,const sulfur_x3d_node *node,uint32_t definition)
{
    const sulfur_x3d_document *document = conversion->document;
    struct x3d_hanim_skin skin = {
        .humanoid_definition = definition,
        .coordinate = hanim_child(conversion,node,"skinCoord","Coordinate CoordinateDouble"),
        .normal = hanim_child(conversion,node,"skinNormal","Normal"),
    };
    const sulfur_x3d_node *bind_coords = hanim_child(conversion,node,"skinBindingCoords","Coordinate CoordinateDouble");
    const sulfur_x3d_node *bind_normals = hanim_child(conversion,node,"skinBindingNormals","Normal");
    skin.bind_points = bind_coords != NULL ? sulfur_x3d_find_field(document,bind_coords->id,"point") : NULL;
    skin.bind_normals = bind_normals != NULL ? sulfur_x3d_find_field(document,bind_normals->id,"vector") : NULL;
    if (skin.coordinate == NULL) return SULFUR_STATUS_SUCCESS;
    const sulfur_x3d_field *points = sulfur_x3d_find_field(document,skin.coordinate->id,"point");
    const sulfur_x3d_field *normals = skin.normal != NULL ? sulfur_x3d_find_field(document,skin.normal->id,"vector") : NULL;
    if (points == NULL || points->count == 0) return SULFUR_STATUS_SUCCESS;
    if (points->count > X3D_GEOMETRY_ITEMS) return x3d_internal_geometry_limit(conversion,node,"skinCoord","HAnim coordinate limit exceeded");
    skin.point_count = (uint32_t)points->count;
    if ((skin.bind_points != NULL && skin.bind_points->count != points->count) ||
        (skin.bind_normals != NULL && (normals == NULL || skin.bind_normals->count != normals->count))) {
        return x3d_internal_invalid_field(conversion,node,"skinBindingCoords","Binding arrays must match the skin coordinate and normal arrays");
    }
    uint32_t ordered[X3D_HANIM_JOINT_LIMIT];
    skin.joint_order = ordered;
    bool has_skin = false;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,node->first_child); child != NULL;
        child = sulfur_x3d_get_node(document,child->next_sibling)) {
        has_skin |= hanim_container(child,"skin");
        if (!hanim_container(child,"joints") || strcmp(child->type,"HAnimJoint") != 0 || child->use == NULL) continue;
        if (skin.joint_order_count == X3D_HANIM_JOINT_LIMIT) return x3d_internal_geometry_limit(conversion,node,"joints","HAnim joint list limit exceeded");
        ordered[skin.joint_order_count++] = child->use_target;
    }
    if (!has_skin) return SULFUR_STATUS_SUCCESS;
    const char *const fields[] = {"jointBindingPositions","jointBindingRotations","jointBindingScales"};
    for (unsigned i = 0; i < 3; ++i) {
        skin.joint_fields[i] = sulfur_x3d_find_field(document,node->id,fields[i]);
        const sulfur_x3d_field *field = skin.joint_fields[i];
        if (field != NULL && field->count > 1 && field->count != skin.joint_order_count) {
            return x3d_internal_invalid_field(conversion,node,fields[i],"Binding transforms must supply one value or use the joints list order");
        }
    }
    sulfur_scene *scene = conversion->model->scene;
    uint32_t child_count;
    const uint32_t *children = sulfur_scene_get_definition_children(scene,definition,&child_count);
    const sulfur_mat4d identity = sulfur_mat4d_identity();
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < child_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = hanim_joint_bindings(conversion,&skin,children[i],identity);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = hanim_influences(conversion,&skin);
    struct x3d_hanim_geometry source = {.skin = &skin,.coordinate = skin.coordinate,.point_count = skin.point_count};
    for (uint32_t j = 0; j < skin.count && status == SULFUR_STATUS_SUCCESS; ++j) {
        status = hanim_collect_displacers(conversion,skin.joints[j].node,j,&source);
    }
    const bool needs_deformation = source.count != 0 || skin.bind_points != NULL || skin.bind_normals != NULL ||
        skin.weights.influence_count != 0;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,node->first_child); child != NULL && status == SULFUR_STATUS_SUCCESS;
        child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (!needs_deformation || !hanim_container(child,"skin")) continue;
        const uint32_t id = child->use != NULL ? child->use_target : child->id;
        status = hanim_publish_geometry(conversion,&source,conversion->model->bindings[id].published.definition,identity);
    }
    free(source.displacers);
    sulfur_skin_weights_destroy(&skin.weights);
    free(skin.joints);
    return status;
}

sulfur_status x3d_internal_hanim_meshes(struct conversion *conversion)
{
    const sulfur_x3d_document *document = conversion->document;
    sulfur_x3d *model = conversion->model;
    for (uint32_t i = 0; i < model->binding_count; ++i) {
        const uint32_t definition = model->bindings[i].published.definition;
        if (definition == UINT32_MAX) continue;
        const sulfur_x3d_node *node = sulfur_x3d_get_node(document,i);
        if (node->use != NULL) continue;
        if (strcmp(node->type,"HAnimHumanoid") == 0) {
            const sulfur_status status = hanim_humanoid_meshes(conversion,node,definition);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        } else if (strcmp(node->type,"HAnimSegment") == 0) {
            struct x3d_hanim_geometry source = {.coordinate = hanim_child(conversion,node,"coord","Coordinate CoordinateDouble")};
            sulfur_status status = hanim_collect_displacers(conversion,node,UINT32_MAX,&source);
            if (status == SULFUR_STATUS_SUCCESS && source.count != 0) {
                const sulfur_x3d_field *points = source.coordinate != NULL ? sulfur_x3d_find_field(document,source.coordinate->id,"point") : NULL;
                if (points != NULL && points->count > X3D_GEOMETRY_ITEMS) {
                    status = x3d_internal_geometry_limit(conversion,node,"coord","HAnim segment coordinate limit exceeded");
                } else if (points != NULL && points->count != 0) {
                    source.point_count = (uint32_t)points->count;
                    status = hanim_publish_geometry(conversion,&source,definition,sulfur_mat4d_identity());
                } else {
                    x3d_internal_conversion_warning(conversion,node,"coord", "Segment displacers require a coordinate array",
                SULFUR_X3D_DIAGNOSTIC_REFERENCE, false);
                }
            }
            free(source.displacers);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

void x3d_internal_release_motion(struct x3d_motion *motion)
{
    if (motion == NULL) return;
    for (uint32_t i = 0; i < motion->group_count; ++i) free(motion->groups[i].name);
    free(motion->groups);
    free(motion->name);
    free(motion->description);
    free(motion->joints);
    free(motion->channels);
    free(motion->values);
    free(motion->enabled_channels);
    free(motion);
}

static size_t motion_token(const char **cursor,const char **token)
{
    const char *const separator = " ,\t\r\n";
    *token = *cursor+strspn(*cursor,separator);
    const size_t length = strcspn(*token,separator);
    *cursor = *token+length;
    return length;
}

static int motion_channel(const char *name,size_t length)
{
    static const char *const kinds[] = {"position","rotation","scale","translation"};
    if (length == 0 || name[0] < 'X' || name[0] > 'Z') return -1;
    for (unsigned i = 0; i < sizeof(kinds)/sizeof(*kinds); ++i) {
        if (length == strlen(kinds[i])+1 && memcmp(name+1,kinds[i],length-1) == 0) {
            return (int)((i == 3 ? 0 : 3*i)+(unsigned)(name[0]-'X'));
        }
    }
    return -1;
}

static sulfur_status motion_layout(struct x3d_motion *motion)
{
    const char *joints = motion->joints, *channels = motion->channels, *token;
    uint32_t capacity = 0;
    for (size_t length = motion_token(&joints,&token); length != 0; length = motion_token(&joints,&token)) {
        if (motion->group_count == X3D_MOTION_GROUPS || length > 255) return SULFUR_STATUS_INVALID_RANGE;
        const char *size_token;
        size_t size_length = motion_token(&channels,&size_token);
        if (size_length != 1 || *size_token < '0' || *size_token > '9') return SULFUR_STATUS_INVALID_ARGUMENT;
        void *grown = x3d_internal_grow(motion->groups,motion->group_count,&capacity,sizeof(*motion->groups));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        motion->groups = grown;
        struct x3d_motion_group *group = &motion->groups[motion->group_count++];
        *group = (struct x3d_motion_group){.first = motion->channel_count,.count = (uint8_t)(*size_token-'0')};
        group->name = strndup(token,length);
        if (group->name == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        unsigned used = 0;
        for (unsigned i = 0; i < group->count; ++i) {
            const char *channel;
            const size_t channel_length = motion_token(&channels,&channel);
            const int id = motion_channel(channel,channel_length);
            if (id < 0 || (used & (1U << id)) != 0) return SULFUR_STATUS_INVALID_ARGUMENT;
            used |= 1U << id;
            group->channels[i] = (uint8_t)id;
        }
        motion->channel_count += group->count;
    }
    if (motion_token(&channels,&token) != 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    motion->bytes = sizeof(*motion)+(size_t)capacity*sizeof(*motion->groups)+strlen(motion->name)+1+
        strlen(motion->description)+1+strlen(motion->joints)+1+strlen(motion->channels)+1;
    for (uint32_t i = 0; i < motion->group_count; ++i) motion->bytes += strlen(motion->groups[i].name)+1;
    return SULFUR_STATUS_SUCCESS;
}

static const char *motion_string(const sulfur_x3d_document *document,uint32_t node,const char *name)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(document,node,name);
    return field != NULL ? field->value.strings[0] : "";
}

static int32_t motion_integer(const sulfur_x3d_document *document,uint32_t node,const char *name,int32_t fallback)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(document,node,name);
    return field != NULL ? field->value.integers[0] : fallback;
}

static sulfur_status motion_frame_data(struct x3d_motion *motion,const double *values,size_t length)
{
    if (length > X3D_GEOMETRY_ITEMS || (length != 0 && (motion->channel_count == 0 || length%motion->channel_count != 0))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_animation_frames frames = {values,
        motion->channel_count != 0 ? (uint32_t)(length / motion->channel_count) : 0, motion->channel_count};
    for (uint32_t g = 0; g < motion->group_count; ++g) {
        const struct x3d_motion_group *group = &motion->groups[g];
        const sulfur_status status = sulfur_animation_validate_transform_frames(frames, group->first,
            group->channels, group->count, FLT_MAX, true);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    motion->frame_count = frames.frame_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_prepare_motion(struct conversion *conversion,const sulfur_x3d_node *source,struct x3d_motion **out)
{
    const sulfur_x3d_document *document = conversion->document;
    const uint32_t id = source->id;
    const sulfur_x3d_field *data = sulfur_x3d_find_field(document,id,"values");
    const sulfur_x3d_field *mask = sulfur_x3d_find_field(document,id,"channelsEnabled");
    const sulfur_x3d_field *loop = sulfur_x3d_find_field(document,id,"loop");
    const sulfur_x3d_field *duration = sulfur_x3d_find_field(document,id,"frameDuration");
    const size_t length = data != NULL ? data->count : 0;
    const size_t flags = mask != NULL ? mask->count : 0;
    const size_t bytes = length*sizeof(double)+flags*sizeof(bool);
    const size_t available = X3D_INTERPOLATOR_BYTES-conversion->composition->interpolator_bytes;
    if (bytes > available) {
        return x3d_internal_geometry_limit(conversion,source,"values","HAnim motion data exceeds the composition animation limit");
    }
    struct x3d_motion *motion = calloc(1,sizeof(*motion));
    if (motion == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *out = motion;
    motion->name = strdup(motion_string(document,id,"name"));
    motion->description = strdup(motion_string(document,id,"description"));
    motion->joints = strdup(motion_string(document,id,"joints"));
    motion->channels = strdup(motion_string(document,id,"channels"));
    if (motion->name == NULL || motion->description == NULL || motion->joints == NULL || motion->channels == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = motion_layout(motion);
    if (status == SULFUR_STATUS_INVALID_ARGUMENT) return x3d_internal_invalid_field(conversion,source,"channels","Invalid HAnim joint or channel layout");
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (motion->bytes > available-bytes) return x3d_internal_geometry_limit(conversion,source,"channels","HAnim layout exceeds the composition animation limit");
    status = motion_frame_data(motion,data != NULL ? data->value.numbers : NULL,length);
    if (status != SULFUR_STATUS_SUCCESS) return x3d_internal_invalid_field(conversion,source,"values","Invalid HAnim frame data or cardinality");
    motion->duration = duration != NULL ? duration->value.numbers[0] : .1;
    const int32_t loa = motion_integer(document,id,"loa",-1);
    if (!(motion->duration > 0) || loa < -1 || loa > 4) return x3d_internal_invalid_field(conversion,source,
        loa < -1 || loa > 4 ? "loa" : "frameDuration","Invalid HAnim articulation level or frame duration");
    motion->loa = loa;
    if (length != 0) {
        motion->values = malloc(length*sizeof(*motion->values));
        if (motion->values == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(motion->values,data->value.numbers,length*sizeof(*motion->values));
    }
    motion->enabled_count = (uint32_t)(flags < motion->channel_count ? flags : motion->channel_count);
    if (motion->enabled_count != 0) {
        motion->enabled_channels = malloc(motion->enabled_count*sizeof(*motion->enabled_channels));
        if (motion->enabled_channels == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(motion->enabled_channels,mask->value.booleans,motion->enabled_count*sizeof(*motion->enabled_channels));
    }
    motion->enabled = x3d_internal_document_boolean(conversion,source,"enabled");
    motion->loop = loop != NULL && loop->value.boolean;
    motion->start = motion_integer(document,id,"startFrame",0);
    motion->end = motion_integer(document,id,"endFrame",motion->frame_count != 0 ? (int32_t)motion->frame_count-1 : 0);
    motion->frame = motion_integer(document,id,"frameIndex",0);
    motion->authored_frame = sulfur_x3d_find_field(document,id,"frameIndex") != NULL;
    motion->increment = motion_integer(document,id,"frameIncrement",1);
    motion->bytes += bytes;
    conversion->composition->interpolator_bytes += motion->bytes;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status collect_motion_joints(struct conversion *conversion,const struct inline_instance *scope,
    struct x3d_motion_association *association,uint32_t definition)
{
    const sulfur_scene *scene = scope->model->scene;
    const sulfur_scene_node *joint = sulfur_scene_get_definition(scene,definition);
    if (joint == NULL || !joint->joint) return SULFUR_STATUS_SUCCESS;
    if (association->joint_count == X3D_MOTION_GROUPS) return SULFUR_STATUS_INVALID_RANGE;
    const size_t bytes = 2*sizeof(*association->joints)+strlen(joint->name)+1;
    if (bytes > X3D_INTERPOLATOR_BYTES-conversion->composition->interpolator_bytes) return SULFUR_STATUS_INVALID_RANGE;
    const sulfur_x3d_node *source = sulfur_x3d_get_node(scope->document,(uint32_t)joint->id);
    uint32_t route;
    sulfur_status status = x3d_internal_prepare_route_field(conversion,scope,source,ROUTE_TRANSFORM,NULL,&route);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    void *grown = x3d_internal_grow(association->joints,association->joint_count,&association->joint_capacity,sizeof(*association->joints));
    if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    association->joints = grown;
    char *name = strdup(joint->name);
    if (name == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    association->joints[association->joint_count++] = (struct x3d_motion_joint){name,route};
    conversion->composition->interpolator_bytes += bytes;
    uint32_t count;
    const uint32_t *children = sulfur_scene_get_definition_children(scene,definition,&count);
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = collect_motion_joints(conversion,scope,association,children[i]);
    }
    return status;
}

static int compare_motion_joints(const void *left,const void *right)
{
    return strcmp(((const struct x3d_motion_joint *)left)->name,((const struct x3d_motion_joint *)right)->name);
}

static uint32_t motion_joint(const struct x3d_motion_association *association,const char *name)
{
    if (strcmp(name,"IGNORED") == 0) return UINT32_MAX;
    struct x3d_motion_joint key = {.name = (char *)name};
    if (association->joint_count == 0) return UINT32_MAX;
    const struct x3d_motion_joint *joint = bsearch(&key,association->joints,association->joint_count,
        sizeof(*association->joints),compare_motion_joints);
    if (joint == NULL && strcmp(name,"HumanoidRoot") == 0) {
        key.name = "humanoid_root";
        joint = bsearch(&key,association->joints,association->joint_count,sizeof(*association->joints),compare_motion_joints);
    }
    if (joint == NULL || (joint != association->joints && strcmp(joint[-1].name,key.name) == 0) ||
        (joint+1 != association->joints+association->joint_count && strcmp(joint[1].name,key.name) == 0)) return UINT32_MAX;
    return joint->route_node;
}

sulfur_status x3d_internal_prepare_motion_associations(struct conversion *conversion,const struct inline_instance *scope)
{
    sulfur_x3d *root = conversion->composition->root;
    const sulfur_x3d_document *document = scope->document;
    for (uint32_t i = 0; i < scope->model->binding_count; ++i) {
        const sulfur_x3d_node *humanoid = sulfur_x3d_get_node(document,i);
        const uint32_t definition = scope->model->bindings[i].published.definition;
        if (definition == UINT32_MAX || humanoid->use != NULL || strcmp(humanoid->type,"HAnimHumanoid") != 0) continue;
        const sulfur_x3d_field *mask = sulfur_x3d_find_field(document,i,"motionsEnabled");
        uint32_t slot = 0;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,humanoid->first_child); child != NULL;
            child = sulfur_x3d_get_node(document,child->next_sibling)) {
            if (strcmp(child->type,"HAnimMotion") != 0 || !hanim_container(child,"motions")) continue;
            const sulfur_x3d_node *motion = x3d_internal_resolved_node(conversion,child,"motions",true);
            if (motion == NULL) continue;
            if (root->motion_count == X3D_MOTION_GROUPS) return SULFUR_STATUS_INVALID_RANGE;
            uint32_t motion_node, owner;
            sulfur_status status = x3d_internal_prepare_route_field(conversion,scope,motion,ROUTE_MOTION,NULL,&motion_node);
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_prepare_route_field(conversion,scope,humanoid,ROUTE_TRANSFORM,NULL,&owner);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            void *grown = x3d_internal_grow(root->motions,root->motion_count,&root->motion_capacity,sizeof(*root->motions));
            if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            root->motions = grown;
            struct x3d_motion_association *entry = &root->motions[root->motion_count++];
            *entry = (struct x3d_motion_association){.motion_node = motion_node,.humanoid = owner,.slot = slot,
                .enabled = mask == NULL || slot >= mask->count || mask->value.booleans[slot]};
            ++slot;
            uint32_t count;
            const uint32_t *children = sulfur_scene_get_definition_children(scope->model->scene,definition,&count);
            for (uint32_t j = 0; j < count && status == SULFUR_STATUS_SUCCESS; ++j) {
                status = collect_motion_joints(conversion,scope,entry,children[j]);
            }
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (entry->joint_count > 1) qsort(entry->joints,entry->joint_count,sizeof(*entry->joints),compare_motion_joints);
            const struct x3d_motion *data = root->route_nodes[motion_node].motion;
            for (uint32_t j = 0; j < data->group_count; ++j) {
                const char *name = data->groups[j].name;
                if (strcmp(name,"IGNORED") != 0 && motion_joint(entry,name) == UINT32_MAX) {
                    if (!conversion->composition->config->recover_malformed_assets) {
                        return x3d_internal_invalid_field(conversion,motion,"joints","HAnimMotion joint is missing or ambiguous in its humanoid");
                    }
                    x3d_internal_conversion_warning(conversion,motion,"joints", "Ignored a motion channel with a missing or ambiguous joint name",
                SULFUR_X3D_DIAGNOSTIC_REFERENCE, false);
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

void x3d_internal_release_x3d_interpolation(void *data)
{
    struct x3d_interpolation_workspace *workspace = data;
    for (uint32_t i = 0; i < workspace->count; ++i) {
        struct x3d_interpolator_state *state = &workspace->states[i];
        free(state->authored_edits[0]);
        free(state->authored_edits[1]);
        sulfur_animation_interpolator_destroy(state->keys);
        x3d_internal_nurbs_destroy(&state->nurbs);
        free(state->buffer);
    }
    free(workspace);
}

uint32_t sulfur_x3d_interpolator_count(const sulfur_x3d *model)
{
    return model != NULL ? model->interpolator_count : 0;
}

const sulfur_x3d_interpolator_information *sulfur_x3d_get_interpolator(const sulfur_x3d *model, uint32_t index)
{
    return index < sulfur_x3d_interpolator_count(model) ? &model->interpolators[index]->info : NULL;
}

sulfur_status sulfur_x3d_find_interpolator(const sulfur_x3d *model, uint32_t document, uint32_t source_node,
    uint32_t *index)
{
    if (model == NULL || index == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_x3d *source = x3d_internal_document_model(model, document);
    if (source == NULL || source_node >= source->binding_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint32_t canonical = source->bindings[source_node].published.source_node;
    const struct x3d_interpolator *interpolator = canonical < source->binding_count ?
        source->bindings[canonical].interpolator : NULL;
    if (interpolator == NULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *index = interpolator->index;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status x3d_interpolation_workspace(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, struct x3d_interpolation_workspace **out)
{
    if (model == NULL || instance == NULL || sulfur_scene_instance_get_source_asset(instance) != model->asset) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= model->interpolator_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct x3d_interpolation_workspace *workspace = sulfur_scene_get_interpolation_workspace(instance);
    if (workspace == NULL) {
        workspace = calloc(1, sizeof(*workspace) + model->interpolator_count*sizeof(*workspace->states));
        if (workspace == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        workspace->count = model->interpolator_count;
        sulfur_scene_set_interpolation_workspace(instance, workspace, x3d_internal_release_x3d_interpolation);
    }
    *out = workspace;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status x3d_sample_nurbs(const struct x3d_interpolator *interpolator, const struct x3d_nurbs *nurbs,
    sulfur_vec2d lower, sulfur_vec2d upper, sulfur_vec2f fraction, float output[4],
    sulfur_x3d_interpolator_result *result)
{
    sulfur_vec3d position;
    if (interpolator->type->surface) {
        sulfur_nurbs_surface_result evaluated;
        const sulfur_status status = sulfur_animation_sample_surface(&nurbs->surface, lower, upper,
            (sulfur_vec2d){fraction.x, fraction.y}, &evaluated);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        position = evaluated.position;
        result->has_normal = evaluated.normal_defined;
        result->normal = (sulfur_vec3f){(float)evaluated.normal.x,(float)evaluated.normal.y,(float)evaluated.normal.z};
    } else {
        const sulfur_nurbs_curve curve = x3d_internal_nurbs_curve(nurbs);
        const bool orient = result->type == SULFUR_X3D_SFROTATION;
        sulfur_quatd rotation;
        const sulfur_status status = sulfur_animation_sample_curve(&curve, (sulfur_vec2d){lower.x, upper.x}, fraction.x,
            orient ? &(const sulfur_vec3d){0, 0, 1} : NULL, &position, orient ? &rotation : NULL);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (orient) {
            return sulfur_animation_rotation_axis_angle(rotation, interpolator->angle_unit, output);
        }
    }
    if (fabs(position.x) > FLT_MAX || fabs(position.y) > FLT_MAX || fabs(position.z) > FLT_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    memcpy(output,(float[]){(float)position.x,(float)position.y,(float)position.z},3*sizeof(float));
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_evaluate_interpolator(const struct x3d_interpolator *interpolator,
    struct x3d_interpolation_workspace *workspace, sulfur_vec2f fraction, double timestamp, bool initial)
{
    struct x3d_interpolator_state *state = &workspace->states[interpolator->index];
    const struct x3d_interpolator_type *type = interpolator->type;
    const sulfur_animation_interpolator *keys = state->replaced ? state->keys : interpolator->keys;
    const struct x3d_nurbs *nurbs = state->replaced ? &state->nurbs : &interpolator->nurbs;
    const sulfur_vec2d lower = state->replaced ? state->lower : interpolator->info.lower;
    const sulfur_vec2d upper = state->replaced ? state->upper : interpolator->info.upper;
    const size_t size = type->nurbs ? (nurbs->points != NULL ? type->components : 0) :
        sulfur_animation_interpolator_output_size(keys);
    const unsigned components = type->mode == SULFUR_ANIMATION_INTERPOLATE_EASE ? 1 : type->components;
    sulfur_x3d_interpolator_result result = {.type = type->output, .components = components,
        .key_count = state->replaced ? state->key_count : interpolator->info.key_count,
        .fraction = fraction, .timestamp = timestamp, .has_event = !initial && size != 0};
    const size_t output_size = size != 0 ? size : (type->array ? 0 : components);
    float *buffer = state->buffer;
    if (output_size > state->capacity) {
        if (workspace->buffer_bytes + output_size*sizeof(float) > X3D_INTERPOLATOR_BYTES) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        buffer = malloc(output_size*sizeof(float));
        if (buffer == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (size == 0 || (initial && (type->nurbs || type->mode == SULFUR_ANIMATION_INTERPOLATE_EASE))) {
        if (output_size != 0) {
            memset(buffer, 0, output_size*sizeof(float));
            if (type->output == SULFUR_X3D_SFROTATION) {
                buffer[2] = 1;
            }
        }
    } else if (type->nurbs) {
        float output[4];
        status = x3d_sample_nurbs(interpolator, nurbs, lower, upper, fraction, output, &result);
        if (status == SULFUR_STATUS_SUCCESS) {
            memcpy(buffer, output, size*sizeof(float));
        }
    } else {
        const double parameter = initial ? nextafter(lower.x, -INFINITY) : fraction.x;
        status = type->output == SULFUR_X3D_SFROTATION ?
            sulfur_animation_interpolator_sample_axis_angle(keys, parameter, interpolator->angle_unit, buffer) :
            sulfur_animation_interpolator_sample(keys, parameter, buffer, output_size);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (buffer != state->buffer) {
            free(buffer);
        }
        return status;
    }
    if (buffer != state->buffer) {
        free(state->buffer);
        workspace->buffer_bytes += (output_size-state->capacity)*sizeof(float);
        state->buffer = buffer;
        state->capacity = output_size;
    }
    result.values = output_size != 0 ? buffer : NULL;
    result.count = (uint32_t)(output_size/components);
    state->result = result;
    state->initialized = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_x3d_interpolator_sample(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, sulfur_vec2f fraction, double timestamp)
{
    if (!isfinite(fraction.x) || !isfinite(timestamp)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_x3d_interpolator_information *info = sulfur_x3d_get_interpolator(model, index);
    if (info != NULL && info->input_type == SULFUR_X3D_SFFLOAT) {
        fraction.y = 0;
    } else if (!isfinite(fraction.y)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct x3d_interpolation_workspace *workspace;
    const sulfur_status status = x3d_interpolation_workspace(model, instance, index, &workspace);
    return status == SULFUR_STATUS_SUCCESS ?
        x3d_internal_evaluate_interpolator(model->interpolators[index], workspace, fraction, timestamp, false) : status;
}

sulfur_status sulfur_x3d_interpolator_get_result(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, sulfur_x3d_interpolator_result *result)
{
    if (result == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct x3d_interpolation_workspace *workspace;
    sulfur_status status = x3d_interpolation_workspace(model, instance, index, &workspace);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const struct x3d_interpolator_state *state = &workspace->states[index];
    if (!state->initialized) {
        status = x3d_internal_evaluate_interpolator(model->interpolators[index], workspace, (sulfur_vec2f){0,0}, 0, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *result = state->result;
    }
    return status;
}

static void commit_interpolator_replacement(struct x3d_interpolation_workspace *workspace,
    struct x3d_interpolator_state *state, size_t bytes, sulfur_vec2d lower, sulfur_vec2d upper, uint32_t key_count)
{
    workspace->override_bytes = workspace->override_bytes - state->override_bytes + bytes;
    state->override_bytes = bytes;
    state->lower = lower;
    state->upper = upper;
    state->key_count = key_count;
    state->replaced = true;
    state->initialized = false;
}

sulfur_status sulfur_x3d_interpolator_replace(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, const sulfur_x3d_interpolator_values *values)
{
    if (values == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct x3d_interpolation_workspace *workspace;
    sulfur_status status = x3d_interpolation_workspace(model, instance, index, &workspace);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const struct x3d_interpolator *interpolator = model->interpolators[index];
    const struct x3d_interpolator_type *type = interpolator->type;
    if (type->nurbs || (values->closed && type->mode != SULFUR_ANIMATION_INTERPOLATE_SPLINE) ||
        (values->normalize_velocity && type->mode != SULFUR_ANIMATION_INTERPOLATE_SPLINE &&
            type->mode != SULFUR_ANIMATION_INTERPOLATE_SQUAD)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct x3d_interpolator_state *state = &workspace->states[index];
    const uint64_t bytes = x3d_key_bytes(type, values);
    if (bytes > X3D_INTERPOLATOR_BYTES - workspace->override_bytes + state->override_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_animation_interpolator *sampler;
    status = x3d_interpolator_keys(interpolator, values, &sampler);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_animation_interpolator_destroy(state->keys);
        state->keys = sampler;
        commit_interpolator_replacement(workspace, state, bytes,
            (sulfur_vec2d){values->key_count != 0 ? values->keys[0] : 0,0},
            (sulfur_vec2d){values->key_count != 0 ? values->keys[values->key_count-1] : 1,1}, values->key_count);
    }
    return status;
}

sulfur_status sulfur_x3d_interpolator_replace_nurbs(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, const sulfur_nurbs_surface *description)
{
    if (description == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct x3d_interpolation_workspace *workspace;
    sulfur_status status = x3d_interpolation_workspace(model, instance, index, &workspace);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const struct x3d_interpolator_type *type = model->interpolators[index]->type;
    if (!type->nurbs || (!type->surface && description->v.count != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct x3d_interpolator_state *state = &workspace->states[index];
    const uint64_t count = (uint64_t)description->u.count*(type->surface ? description->v.count : 1);
    if (count > X3D_NURBS_CONTROLS) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct x3d_nurbs nurbs = {0};
    if (count == 0) {
        if (description->u.count != 0 || description->v.count != 0 || description->weight_count != 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        x3d_internal_nurbs_destroy(&state->nurbs);
        state->nurbs = nurbs;
        commit_interpolator_replacement(workspace, state, 0, (sulfur_vec2d){0,0}, (sulfur_vec2d){1,1}, 0);
        return SULFUR_STATUS_SUCCESS;
    }
    if (description->control_points == NULL || (description->weight_count != 0 &&
        (description->weights == NULL || description->weight_count != count))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_nurbs_axis *axes[] = {&description->u, &description->v};
    const unsigned axis_count = type->surface ? 2 : 1;
    sulfur_vec2d domains[2] = {{0,1},{0,1}};
    size_t bytes = count*sizeof(sulfur_vec3d) + description->weight_count*sizeof(double);
    for (unsigned i = 0; i < axis_count; ++i) {
        if (sulfur_nurbs_continuous_axis_domain(axes[i],&domains[i]) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        bytes += axes[i]->knot_count*sizeof(double);
    }
    if (bytes > X3D_INTERPOLATOR_BYTES - workspace->override_bytes + state->override_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_vec3d p = description->control_points[i];
        if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z) ||
            (description->weight_count != 0 && !(description->weights[i] > 0 && isfinite(description->weights[i])))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    nurbs.surface = *description;
    nurbs.points = malloc(count*sizeof(*nurbs.points));
    if (description->weight_count != 0) {
        nurbs.weights = malloc(count*sizeof(*nurbs.weights));
    }
    if (nurbs.points == NULL || (description->weight_count != 0 && nurbs.weights == NULL)) {
        x3d_internal_nurbs_destroy(&nurbs);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(nurbs.points, description->control_points, count*sizeof(*nurbs.points));
    if (nurbs.weights != NULL) {
        memcpy(nurbs.weights, description->weights, count*sizeof(*nurbs.weights));
    }
    nurbs.surface.control_points = nurbs.points;
    nurbs.surface.weights = nurbs.weights;
    sulfur_nurbs_axis *destination[] = {&nurbs.surface.u, &nurbs.surface.v};
    for (unsigned i = 0; i < axis_count; ++i) {
        const size_t size = axes[i]->knot_count*sizeof(double);
        nurbs.knots[i] = malloc(size);
        if (nurbs.knots[i] == NULL) {
            x3d_internal_nurbs_destroy(&nurbs);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(nurbs.knots[i], axes[i]->knots, size);
        destination[i]->knots = nurbs.knots[i];
    }
    x3d_internal_nurbs_destroy(&state->nurbs);
    state->nurbs = nurbs;
    commit_interpolator_replacement(workspace, state, bytes,
        (sulfur_vec2d){domains[0].x,domains[1].x}, (sulfur_vec2d){domains[0].y,domains[1].y}, 0);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_time_sensor_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_time_sensor_inputs *inputs, const char **out_description)
{
    x3d_internal_inspect_fields(conversion,node,"cycleInterval enabled loop startTime stopTime pauseTime resumeTime description");
    const char *const names[] = {"cycleInterval","startTime","stopTime","pauseTime","resumeTime"};
    *inputs = (sulfur_time_sensor_inputs) {.cycle_interval = 1,.enabled = x3d_internal_document_boolean(conversion,node,"enabled")};
    double *values[] = {&inputs->cycle_interval,&inputs->start_time,&inputs->stop_time,&inputs->pause_time,&inputs->resume_time};
    for (unsigned i = 0; i < sizeof(names)/sizeof(names[0]); ++i) {
        const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document,node->id,names[i]);
        if (field != NULL) *values[i] = field->value.numbers[0];
    }
    if (!(inputs->cycle_interval > 0)) return x3d_internal_invalid_field(conversion,node,"cycleInterval","Cycle interval must be positive");
    const sulfur_x3d_field *loop = sulfur_x3d_find_field(conversion->document,node->id,"loop");
    inputs->loop = loop != NULL && loop->value.boolean;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child); child != NULL;
        child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
        if (strncmp(child->type,"Metadata",8) != 0) x3d_internal_unsupported(conversion,child,NULL,"Unsupported TimeSensor child");
    }
    const sulfur_x3d_field *description = sulfur_x3d_find_field(conversion->document,node->id,"description");
    *out_description = description != NULL ? description->value.strings[0] : "";
    return SULFUR_STATUS_SUCCESS;
}

void x3d_internal_receive_time_output(const sulfur_time_sensor_event *event,void *user)
{
    sulfur_x3d_runtime *runtime = user;
    if (runtime->error != SULFUR_STATUS_SUCCESS || event->sensor >= runtime->sensor_count) return;
    const uint32_t node = runtime->timer_nodes[event->sensor];
    if (node != UINT32_MAX) {
        static const char *const fields[] = {"fraction_changed","time","cycleTime","elapsedTime","isActive","isPaused"};
        const double value = event->output == SULFUR_TIME_FRACTION ? event->value.fraction :
            event->output >= SULFUR_TIME_IS_ACTIVE ? event->value.boolean : event->value.seconds;
        runtime->error = x3d_internal_emit_route_field(runtime,node,fields[event->output],event->timestamp,
            &(const struct x3d_event_value){.count = 1,.scalar = {value}});
    }
    for (uint32_t i = 0; i < runtime->inline_count && runtime->error == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted == NULL) continue;
        mounted->error = SULFUR_STATUS_SUCCESS;
        x3d_internal_receive_time_output(event,mounted);
        runtime->error = mounted->error;
    }
}

sulfur_status x3d_internal_apply_time_input(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,
    double value,bool *accepted)
{
    static const char *const fields[] = {"cycleInterval","startTime","stopTime","pauseTime","resumeTime","enabled","loop"};
    for (unsigned i = 0; i < sizeof(fields)/sizeof(*fields); ++i) {
        if (strcmp(name,fields[i]) == 0) {
            const sulfur_time_sensor_value input = i >= SULFUR_TIME_ENABLED ?
                (sulfur_time_sensor_value){.boolean = value != 0} : (sulfur_time_sensor_value){.seconds = value};
            const sulfur_status status = sulfur_time_sensor_set(runtime->instance,runtime->nodes[node].sensor,
                (sulfur_time_sensor_input)i,input,x3d_internal_receive_time_output,runtime,accepted);
            return status == SULFUR_STATUS_SUCCESS ? runtime->error : status;
        }
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status x3d_internal_interpolate_route(sulfur_x3d_runtime *runtime,uint32_t node,double timestamp,const double *value)
{
    const uint32_t index = runtime->model->route_nodes[node].interpolator;
    if (index == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    const sulfur_x3d_interpolator_information *info = sulfur_x3d_get_interpolator(runtime->model,index);
    const sulfur_vec2f fraction = {(float)value[0],info->input_type == SULFUR_X3D_SFVEC2F ? (float)value[1] : 0};
    sulfur_x3d_interpolator_result result;
    sulfur_status status;
    if (runtime->interpolation != NULL) {
        status = x3d_internal_evaluate_interpolator(runtime->model->interpolators[index],runtime->interpolation,fraction,timestamp,false);
        result = runtime->interpolation->states[index].result;
    } else {
        status = sulfur_x3d_interpolator_sample(runtime->model,runtime->instance,index,fraction,timestamp);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_x3d_interpolator_get_result(runtime->model,runtime->instance,index,&result);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS || !result.has_event) return status;
    struct x3d_event_value output = {.count = (size_t)result.count*result.components};
    double *array = NULL;
    double *values = output.scalar;
    if (output.count > 4) {
        array = malloc(output.count*sizeof(*array));
        if (array == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        output.values = values = array;
    }
    for (size_t i = 0; i < output.count; ++i) values[i] = result.values[i];
    status = x3d_internal_emit_route_field(runtime,node,info->output_field,timestamp,&output);
    free(array);
    if (status == SULFUR_STATUS_SUCCESS && result.has_normal) {
        output = (struct x3d_event_value){.count = 3,.scalar = {result.normal.x,result.normal.y,result.normal.z}};
        status = x3d_internal_emit_route_field(runtime,node,info->normal_field,timestamp,&output);
    }
    return status;
}

sulfur_status x3d_internal_update_interpolator_route(sulfur_x3d_runtime *runtime, uint32_t node,
    bool update_keys, const double *values, size_t count)
{
    const uint32_t index = runtime->model->route_nodes[node].interpolator;
    if (index == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    const struct x3d_interpolator *source = runtime->model->interpolators[index];
    struct x3d_interpolation_workspace *workspace = runtime->interpolation;
    if (workspace == NULL) {
        const sulfur_status status = x3d_interpolation_workspace(runtime->model,runtime->instance,index,&workspace);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    const unsigned slot = update_keys ? 0 : 1;
    const unsigned tuple = update_keys ? 1 : source->type->components;
    if (count % tuple != 0 || count / tuple > UINT32_MAX || (update_keys && count > 65536)) return SULFUR_STATUS_INVALID_RANGE;
    if (update_keys) {
        for (size_t i = 0; i < count; ++i) {
            if (!isfinite(values[i]) || fabs(values[i]) > FLT_MAX || (i != 0 && values[i] < values[i-1]))
                return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    struct x3d_interpolator_state *state = &workspace->states[index];
    const size_t previous = (size_t)state->authored_edit_counts[slot]*tuple*sizeof(double);
    const size_t edit_bytes = count*sizeof(double);
    if (edit_bytes > X3D_INTERPOLATOR_BYTES - (workspace->authored_edit_bytes - previous))
        return SULFUR_STATUS_INVALID_RANGE;
    double *copy = count != 0 ? malloc(edit_bytes) : NULL;
    if (count != 0 && copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (copy != NULL) memcpy(copy,values,edit_bytes);
    sulfur_x3d_interpolator_values input = source->authored;
    if (update_keys || state->has_authored_edit[0]) {
        input.keys = update_keys ? copy : state->authored_edits[0];
        input.key_count = update_keys ? (uint32_t)count : state->authored_edit_counts[0];
    }
    if (!update_keys || state->has_authored_edit[1]) {
        input.values = update_keys ? state->authored_edits[1] : copy;
        input.value_count = update_keys ? state->authored_edit_counts[1] : (uint32_t)(count/tuple);
    }
    const bool compatible = source->type->array ?
        (input.key_count == 0 ? input.value_count == 0 : input.value_count % input.key_count == 0) :
        input.key_count == input.value_count;
    if (compatible) {
        const uint64_t bytes = x3d_key_bytes(source->type,&input);
        sulfur_animation_interpolator *sampler;
        const sulfur_status status = bytes > X3D_INTERPOLATOR_BYTES - workspace->override_bytes + state->override_bytes ?
            SULFUR_STATUS_INVALID_RANGE : x3d_interpolator_keys(source,&input,&sampler);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(copy);
            return status;
        }
        sulfur_animation_interpolator_destroy(state->keys);
        state->keys = sampler;
        commit_interpolator_replacement(workspace,state,bytes,
            (sulfur_vec2d){input.key_count != 0 ? input.keys[0] : 0,0},
            (sulfur_vec2d){input.key_count != 0 ? input.keys[input.key_count-1] : 1,1},input.key_count);
    }
    free(state->authored_edits[slot]);
    state->authored_edits[slot] = copy;
    state->authored_edit_counts[slot] = (uint32_t)(count/tuple);
    state->has_authored_edit[slot] = true;
    workspace->authored_edit_bytes = workspace->authored_edit_bytes - previous + edit_bytes;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status apply_route_transform(sulfur_x3d_runtime *runtime,uint32_t index,sulfur_spatial_transform transform)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    sulfur_mat4d local;
    sulfur_status status = sulfur_transform_spatial_f64(&transform,&local);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_placement placement = {.enabled = true,.position = {local.m[3],local.m[7],local.m[11]}};
        local.m[3] = local.m[7] = local.m[11] = 0;
        status = sulfur_scene_instance_set_definition_local_f64(runtime->instance,node->definition,local);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instance_set_definition_placement(runtime->instance,node->definition,&placement);
        }
        if (status == SULFUR_STATUS_SUCCESS && node->kind == ROUTE_TRANSFORM) {
            status = sulfur_scene_instance_set_definition_visible(runtime->instance,node->definition,state->visible &&
                transform.scale.x != 0 && transform.scale.y != 0 && transform.scale.z != 0);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) state->transform = transform;
    return status;
}

sulfur_status x3d_internal_update_route_transform(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,const double *value)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    sulfur_spatial_transform transform = state->transform;
    if (strcmp(name,"visible") == 0) {
        const bool visible = value[0] != 0;
        const sulfur_status status = sulfur_scene_instance_set_definition_visible(runtime->instance,node->definition,
            visible && transform.scale.x != 0 && transform.scale.y != 0 && transform.scale.z != 0);
        if (status == SULFUR_STATUS_SUCCESS) {
            state->visible = visible;
        }
        return status;
    }
    const sulfur_vec3d vector = {value[0],value[1],value[2]};
    if (strcmp(name,"translation") == 0 || strcmp(name,"position") == 0) transform.translation = vector;
    else if (strcmp(name,"center") == 0) transform.center = vector;
    else if (strcmp(name,"scale") == 0) transform.scale = vector;
    else {
        sulfur_quatd *rotation = strcmp(name,"scaleOrientation") == 0 ? &transform.scale_orientation : &transform.rotation;
        if (value[3] == 0) {
            *rotation = (sulfur_quatd){0,0,0,1};
        } else {
            const sulfur_status status = sulfur_quatd_from_axis_angle(vector,value[3]*node->angle_unit,rotation);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    const sulfur_status status = apply_route_transform(runtime,index,transform);
    if (status == SULFUR_STATUS_SUCCESS && strcmp(name,"rotation") == 0) state->rotation_baseline = transform.rotation;
    return status;
}

sulfur_status x3d_internal_update_integer_sequence(sulfur_x3d_runtime *runtime, uint32_t index,
    const char *name, double time, const double *values, size_t count)
{
    const struct x3d_route_node *authored = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    const bool keys = strcmp(name, "key") == 0;
    if (keys || strcmp(name, "keyValue") == 0) {
        const sulfur_status status = sulfur_animation_validate_integer_sequence(values,count,keys);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        double *copy = count != 0 ? malloc(count*sizeof(*copy)) : NULL;
        if (count != 0 && copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        if (count != 0) memcpy(copy, values, count*sizeof(*copy));
        const unsigned slot = keys ? 0 : 1;
        free(state->sequence[slot]);
        state->sequence[slot] = copy;
        state->sequence_count[slot] = count;
        state->sequence_edited[slot] = true;
        state->sequence_index = 0;
        state->sequence_emitted = false;
        return SULFUR_STATUS_SUCCESS;
    }
    const size_t keys_count = state->sequence_edited[0] ? state->sequence_count[0] : authored->sequence_count[0];
    const size_t values_count = state->sequence_edited[1] ? state->sequence_count[1] : authored->sequence_count[1];
    if (keys_count == 0 || keys_count != values_count) return SULFUR_STATUS_SUCCESS;
    const bool seek = strcmp(name,"set_fraction") == 0;
    if (!seek && values[0] == 0) return SULFUR_STATUS_SUCCESS;
    const sulfur_animation_sequence_action action = seek ? SULFUR_ANIMATION_SEQUENCE_SEEK :
        strcmp(name,"next") == 0 ? SULFUR_ANIMATION_SEQUENCE_NEXT : SULFUR_ANIMATION_SEQUENCE_PREVIOUS;
    const double *key = state->sequence_edited[0] ? state->sequence[0] : authored->sequence[0];
    if (!sulfur_animation_step_sequence(key,keys_count,action,values[0],&state->sequence_index,
        &state->sequence_emitted)) return SULFUR_STATUS_SUCCESS;
    const double *samples = state->sequence_edited[1] ? state->sequence[1] : authored->sequence[1];
    return x3d_internal_emit_route_field(runtime,index,"value_changed",time,
        &(const struct x3d_event_value){.count = 1,.scalar = {samples[state->sequence_index]}});
}

sulfur_status x3d_internal_update_displacer(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,const double *values,size_t count)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    if (strcmp(field,"weight") == 0) {
        if (fabs(values[0]) > FLT_MAX) return SULFUR_STATUS_INVALID_RANGE;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        for (uint32_t i = 0; i < node->target_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scene_instance_set_definition_morph(runtime->instance,node->targets[i],node->morph_channels[i],(float)values[0]);
        }
        return status;
    }
    const bool coordinates = strcmp(field,"coordIndex") == 0;
    const int32_t *old_indices = state->displacer_indices != NULL ? state->displacer_indices : node->displacer_indices;
    const double *old_deltas = state->displacements != NULL ? state->displacements : node->displacements;
    const size_t index_count = coordinates ? count : state->displacer_indices != NULL ? state->displacer_index_count : node->displacer_index_count;
    const size_t delta_count = !coordinates ? count/3 : state->displacements != NULL ? state->displacement_count : node->displacement_count;
    if (index_count > X3D_GEOMETRY_ITEMS || delta_count > X3D_GEOMETRY_ITEMS) return SULFUR_STATUS_INVALID_RANGE;
    int32_t *indices = coordinates ? malloc((count == 0 ? 1 : count)*sizeof(*indices)) : NULL;
    double *deltas = !coordinates ? malloc((count == 0 ? 1 : count)*sizeof(*deltas)) : NULL;
    if ((coordinates && indices == NULL) || (!coordinates && deltas == NULL)) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; coordinates && i < count; ++i) {
        if (values[i] < 0 || values[i] > INT32_MAX || trunc(values[i]) != values[i]) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        indices[i] = (int32_t)values[i];
    }
    if (!coordinates && count != 0) memcpy(deltas,values,count*sizeof(*deltas));
    const int32_t *selected = coordinates ? indices : old_indices;
    const double *offsets = coordinates ? old_deltas : deltas;
    sulfur_scene_morph_position_update *updates = node->target_count != 0 ? calloc(node->target_count,sizeof(*updates)) : NULL;
    if (node->target_count != 0 && updates == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    size_t scratch = 0;
    for (uint32_t j = 0; j < node->target_count && status == SULFUR_STATUS_SUCCESS; ++j) {
        const struct x3d_deformation *deform = node->target_deformations[j];
        sulfur_mesh_mappings map;
        status = sulfur_mesh_get_mappings(deform->source_mesh->explicit_mesh,&map);
        if (status != SULFUR_STATUS_SUCCESS) break;
        const size_t bytes = (size_t)map.vertex_count*sizeof(sulfur_vec3f);
        if (bytes > (64U<<20)-scratch) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        scratch += bytes;
        sulfur_vec3f *points = calloc(deform->source_points,sizeof(*points));
        sulfur_vec3f *positions = calloc(map.vertex_count,sizeof(*positions));
        if (points == NULL || positions == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_map_sparse_offsets(&map,deform->source_points,selected,index_count,
                offsets,delta_count,deform->morph_to_geometry,points,positions);
        }
        free(points);
        updates[j] = (sulfur_scene_morph_position_update){node->targets[j],node->morph_channels[j],0,map.vertex_count,positions};
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_set_morph_positions(runtime->instance,updates,node->target_count);
    for (uint32_t i = 0; updates != NULL && i < node->target_count; ++i) free((void *)updates[i].positions);
    free(updates);
    if (status == SULFUR_STATUS_SUCCESS) {
        if (coordinates) {
            free(state->displacer_indices);
            state->displacer_indices = indices;
            state->displacer_index_count = count;
        } else {
            free(state->displacements);
            state->displacements = deltas;
            state->displacement_count = count/3;
        }
    } else {
        free(indices);
        free(deltas);
    }
    return status;
}

static const struct x3d_motion *runtime_motion(const sulfur_x3d_runtime *runtime,uint32_t node)
{
    return runtime->nodes[node].edited_motion != NULL ? runtime->nodes[node].edited_motion : runtime->model->route_nodes[node].motion;
}

static uint32_t clamp_motion_frame(int32_t frame,uint32_t count)
{
    return frame < 0 || count == 0 ? 0 : (uint32_t)frame < count ? (uint32_t)frame : count-1;
}

static sulfur_status motion_output(sulfur_x3d_runtime *runtime,uint32_t node,const char *field,double time,double value)
{
    return x3d_internal_emit_route_field(runtime,node,field,time,&(const struct x3d_event_value){.count = 1,.scalar = {value}});
}

static sulfur_status apply_motion_frame(sulfur_x3d_runtime *runtime,const struct x3d_motion_association *association,
    const struct x3d_motion *motion,uint32_t frame,double time)
{
    const sulfur_animation_frames frames = {motion->values,motion->frame_count,motion->channel_count};
    const double *values = sulfur_animation_frame_values(frames,frame);
    if (values == NULL) return SULFUR_STATUS_SUCCESS;
    for (uint32_t g = 0; g < motion->group_count; ++g) {
        const struct x3d_motion_group *group = &motion->groups[g];
        const uint32_t joint = motion_joint(association,group->name);
        if (joint == UINT32_MAX) continue;
        const struct x3d_runtime_node *state = &runtime->nodes[joint];
        sulfur_spatial_transform transform = state->transform;
        bool changed;
        sulfur_status status = sulfur_animation_frame_transform(frames,frame,group->first,group->channels,group->count,
            motion->enabled_channels,motion->enabled_count,360.0,state->rotation_baseline,&transform,&changed);
        if (status == SULFUR_STATUS_SUCCESS && changed) status = apply_route_transform(runtime,joint,transform);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return motion_output(runtime,association->motion_node,"frameIndex",time,frame);
}

void x3d_internal_initialize_motion_state(struct x3d_motion_state *state,const struct x3d_motion *motion,bool associated)
{
    *state = (struct x3d_motion_state){.enabled = motion->enabled,.associated = associated,
        .player = {.loop = motion->loop,
            .first = clamp_motion_frame(motion->start,motion->frame_count),.last = clamp_motion_frame(motion->end,motion->frame_count),
            .increment = motion->increment,.duration = motion->duration,.deadline = INFINITY}};
    state->player.frame = motion->authored_frame ? clamp_motion_frame(motion->frame,motion->frame_count) :
        state->player.increment < 0 && state->player.first <= state->player.last ? state->player.last : state->player.first;
}

sulfur_status x3d_internal_update_motion(sulfur_x3d_runtime *runtime,uint32_t node,const char *field,double time,
    const struct x3d_event_value *payload)
{
    const double *values = payload->values != NULL ? payload->values : payload->scalar;
    const struct x3d_motion *motion = runtime_motion(runtime,node);
    const bool mask = strcmp(field,"channelsEnabled") == 0;
    const bool frame_data = strcmp(field,"values") == 0;
    const bool joints = strcmp(field,"joints") == 0;
    const bool channels = strcmp(field,"channels") == 0;
    const bool name = strcmp(field,"name") == 0;
    if ((joints || channels || name || strcmp(field,"description") == 0) && payload->text == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (strcmp(field,"loa") == 0) {
        if (values[0] < -1 || values[0] > 4) return SULFUR_STATUS_INVALID_RANGE;
        runtime->nodes[node].motion_loa = (int32_t)values[0];
        runtime->nodes[node].has_motion_loa = true;
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(field,"description") == 0) {
        char *edited = strdup(payload->text);
        if (edited == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        free(runtime->nodes[node].motion_description);
        runtime->nodes[node].motion_description = edited;
        return SULFUR_STATUS_SUCCESS;
    }
    if (mask || frame_data || joints || channels || name) {
        const uint32_t old_frames = motion->frame_count;
        struct x3d_motion *edited = calloc(1,sizeof(*edited));
        if (edited == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        *edited = *motion;
        edited->groups = NULL;
        edited->group_count = edited->channel_count = 0;
        edited->enabled_channels = NULL;
        edited->values = NULL;
        edited->name = strdup(name ? payload->text : motion->name);
        edited->description = strdup(motion->description);
        edited->joints = strdup(joints ? payload->text : motion->joints);
        edited->channels = strdup(channels ? payload->text : motion->channels);
        sulfur_status status = edited->name != NULL && edited->description != NULL && edited->joints != NULL && edited->channels != NULL ?
            motion_layout(edited) : SULFUR_STATUS_ALLOCATION_FAILED;
        const size_t length = frame_data ? payload->count : (size_t)old_frames*motion->channel_count;
        const double *data = frame_data ? values : motion->values;
        if (status == SULFUR_STATUS_SUCCESS) status = motion_frame_data(edited,data,length);
        struct x3d_motion *previous = runtime->nodes[node].edited_motion;
        const size_t prior_bytes = previous != NULL ? previous->bytes : 0;
        const size_t flags = mask ? payload->count : motion->enabled_count;
        if (status == SULFUR_STATUS_SUCCESS) {
            edited->enabled_count = (uint32_t)(flags < edited->channel_count ? flags : edited->channel_count);
            edited->bytes += length*sizeof(*edited->values)+edited->enabled_count*sizeof(*edited->enabled_channels);
            if (edited->bytes > X3D_INTERPOLATOR_BYTES-runtime->root->motion_edit_bytes+prior_bytes) {
                status = SULFUR_STATUS_INVALID_RANGE;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && (channels || joints)) {
            for (uint32_t i = 0; i < runtime->model->motion_count && status == SULFUR_STATUS_SUCCESS; ++i) {
                const struct x3d_motion_association *entry = &runtime->model->motions[i];
                if (entry->motion_node != node) continue;
                for (uint32_t g = 0; g < edited->group_count; ++g) {
                    const char *joint = edited->groups[g].name;
                    if (strcmp(joint,"IGNORED") != 0 && motion_joint(entry,joint) == UINT32_MAX) {
                        status = SULFUR_STATUS_INVALID_ARGUMENT;
                        break;
                    }
                }
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && length != 0) {
            edited->values = malloc(length*sizeof(*edited->values));
            if (edited->values == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
            else memcpy(edited->values,data,length*sizeof(*edited->values));
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            if (edited->enabled_count != 0) {
                edited->enabled_channels = malloc(edited->enabled_count*sizeof(*edited->enabled_channels));
                if (edited->enabled_channels == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
                else for (uint32_t i = 0; i < edited->enabled_count; ++i) {
                    edited->enabled_channels[i] = mask ? values[i] != 0 : motion->enabled_channels[i];
                }
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            x3d_internal_release_motion(edited);
            return status;
        }
        x3d_internal_release_motion(previous);
        runtime->root->motion_edit_bytes = runtime->root->motion_edit_bytes-prior_bytes+edited->bytes;
        runtime->nodes[node].edited_motion = edited;
        motion = edited;
        if (old_frames != motion->frame_count) {
            status = motion_output(runtime,node,"frameCount",time,motion->frame_count);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            for (uint32_t i = 0; i < runtime->model->motion_count; ++i) {
                if (runtime->model->motions[i].motion_node != node) continue;
                struct x3d_motion_state *state = &runtime->motions[i];
                state->player.last = motion->frame_count != 0 ? motion->frame_count-1 : 0;
                state->player.first = clamp_motion_frame((int32_t)state->player.first,motion->frame_count);
                state->player.frame = clamp_motion_frame((int32_t)state->player.frame,motion->frame_count);
            }
        }
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->model->motion_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_motion_association *association = &runtime->model->motions[i];
        if (association->motion_node != node) continue;
        struct x3d_motion_state *state = &runtime->motions[i];
        bool sample = mask || frame_data || joints || channels;
        if (strcmp(field,"enabled") == 0) {
            if (state->enabled != (values[0] != 0)) {
                state->enabled = values[0] != 0;
                state->player.running = false;
                state->player.deadline = INFINITY;
            }
        } else if (strcmp(field,"loop") == 0) {
            state->player.loop = values[0] != 0;
        } else if (strcmp(field,"frameDuration") == 0) {
            if (!(values[0] > 0 && isfinite(values[0]))) return SULFUR_STATUS_INVALID_RANGE;
            state->player.duration = values[0];
            if (state->player.increment != 0) sulfur_animation_frame_player_reschedule(&state->player,time);
        } else if (strcmp(field,"frameIncrement") == 0) {
            state->player.increment = (int32_t)values[0];
            sulfur_animation_frame_player_reschedule(&state->player,time);
        } else if (strcmp(field,"startFrame") == 0) {
            state->player.first = clamp_motion_frame((int32_t)values[0],motion->frame_count);
        } else if (strcmp(field,"endFrame") == 0) {
            state->player.last = clamp_motion_frame((int32_t)values[0],motion->frame_count);
        } else if (strcmp(field,"frameIndex") == 0) {
            if (motion->frame_count == 0) {
                state->player.frame = 0;
                state->player.seek_pending = false;
            } else {
                sample = sulfur_animation_frame_player_seek(&state->player,
                    clamp_motion_frame((int32_t)values[0],motion->frame_count),motion->frame_count);
            }
        } else if ((strcmp(field,"next") == 0 || strcmp(field,"previous") == 0) && values[0] != 0) {
            const int32_t step = strcmp(field,"next") == 0 ? 1 : -1;
            state->player.seek_pending = false;
            state->player.frame = sulfur_animation_frame_advance(state->player.frame,state->player.first,state->player.last,
                state->player.first <= state->player.last ? step : -step,true,NULL);
            sample = true;
        }
        if (sample && association->joint_count != 0) status = apply_motion_frame(runtime,association,motion,state->player.frame,time);
    }
    return status;
}

sulfur_status x3d_internal_advance_motion_frames(sulfur_x3d_runtime *runtime,double time)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->model->motion_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_motion_association *association = &runtime->model->motions[i];
        struct x3d_motion_state *state = &runtime->motions[i];
        const uint32_t node = association->motion_node;
        const struct x3d_motion *motion = runtime_motion(runtime,node);
        if (!state->enabled || !state->associated || !x3d_internal_active_scope(runtime,runtime->model->route_nodes[node].scope) ||
            motion->frame_count == 0) continue;
        const sulfur_animation_frame_event event = sulfur_animation_frame_player_step(&state->player,motion->frame_count,time);
        if (event == SULFUR_ANIMATION_FRAME_IDLE) continue;
        if (event == SULFUR_ANIMATION_FRAME_STARTED) status = motion_output(runtime,node,"frameCount",time,motion->frame_count);
        if (status == SULFUR_STATUS_SUCCESS && (event == SULFUR_ANIMATION_FRAME_STARTED || event == SULFUR_ANIMATION_FRAME_LOOPED))
            status = motion_output(runtime,node,"cycleTime",time,time);
        if (status == SULFUR_STATUS_SUCCESS) status = apply_motion_frame(runtime,association,motion,state->player.frame,time);
        if (status == SULFUR_STATUS_SUCCESS) status = motion_output(runtime,node,"elapsedTime",time,state->player.elapsed);
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *child = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (child != NULL) status = x3d_internal_advance_motion_frames(child,time);
    }
    return status;
}

uint32_t sulfur_x3d_runtime_motion_count(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL) return 0;
    uint32_t count = runtime->model->motion_count;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        count += sulfur_x3d_runtime_motion_count(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted);
    }
    return count;
}

sulfur_status sulfur_x3d_runtime_get_motion(const sulfur_x3d_runtime *runtime,uint32_t index,sulfur_x3d_motion_information *info)
{
    if (runtime == NULL || info == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (index < runtime->model->motion_count) {
        const struct x3d_motion_state *state = &runtime->motions[index];
        const uint32_t route_node = runtime->model->motions[index].motion_node;
        const struct x3d_motion *motion = runtime_motion(runtime,route_node);
        const struct x3d_runtime_node *node = &runtime->nodes[route_node];
        *info = (sulfur_x3d_motion_information){.name = motion->name,.frame = state->player.frame,.frame_count = motion->frame_count,
            .description = node->motion_description != NULL ? node->motion_description : motion->description,
            .loa = node->has_motion_loa ? node->motion_loa : motion->loa,
            .start_frame = state->player.first,.end_frame = state->player.last,.frame_increment = state->player.increment,.frame_duration = state->player.duration,
            .elapsed_time = state->player.running ? state->player.elapsed : 0,.enabled = state->enabled && state->associated,
            .running = state->player.running && isfinite(state->player.deadline),.loop = state->player.loop};
        return SULFUR_STATUS_SUCCESS;
    }
    index -= runtime->model->motion_count;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        const uint32_t count = sulfur_x3d_runtime_motion_count(mounted);
        if (index < count) return sulfur_x3d_runtime_get_motion(mounted,index,info);
        index -= count;
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

double sulfur_x3d_runtime_motion_deadline(const sulfur_x3d_runtime *runtime)
{
    double next = INFINITY;
    if (runtime == NULL) return next;
    for (uint32_t i = 0; i < runtime->model->motion_count; ++i) {
        const struct x3d_motion_state *state = &runtime->motions[i];
        if (state->enabled && state->associated) next = fmin(next,state->player.deadline);
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        next = fmin(next,sulfur_x3d_runtime_motion_deadline(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted));
    }
    return next;
}

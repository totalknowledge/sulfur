#define _GNU_SOURCE
#include "x3d_internal.h"

static sulfur_status physics_unsupported(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field)
{
    x3d_internal_conversion_diagnostic(conversion->diagnostic, field == NULL ? SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_NODE :
        SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_FIELD, node, field, "Unsupported authored rigid-body physics");
    x3d_internal_diagnostic_source_at(conversion->diagnostic, conversion->document, node);
    return SULFUR_STATUS_UNSUPPORTED;
}

static sulfur_status physics_fields(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *supported)
{
    for (size_t i = 0; i < node->field_count; ++i) {
        const sulfur_x3d_field *field = sulfur_x3d_get_field(conversion->document, node->first_field + i);
        if (!x3d_internal_token_in("DEF USE class id style containerField", field->name) && !x3d_internal_token_in(supported, field->name)) {
            return physics_unsupported(conversion, node, field->name);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_x3d_node *physics_child(const sulfur_x3d_document *document,
    const sulfur_x3d_node *parent, const char *container)
{
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(document, parent->first_child);
         node != NULL; node = sulfur_x3d_get_node(document, node->next_sibling)) {
        const bool implicit_shape = strcmp(container, "shape") == 0 && strcmp(node->type, "Shape") == 0 &&
            sulfur_x3d_find_field(document, node->id, "containerField") == NULL;
        if (implicit_shape || (node->container_field != NULL && strcmp(node->container_field, container) == 0)) {
            return node->use == NULL ? node : sulfur_x3d_get_node(document, node->use_target);
        }
    }
    return NULL;
}

static sulfur_status physics_shape(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_physics_shape *shape)
{
    if (strcmp(node->type, "CollidableShape") != 0) {
        return physics_unsupported(conversion, node, NULL);
    }
    sulfur_status status = physics_fields(conversion, node, "enabled");
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_x3d_node *graphics = physics_child(conversion->document, node, "shape");
    if (graphics == NULL || strcmp(graphics->type, "Shape") != 0) {
        return physics_unsupported(conversion, node, "shape");
    }
    const sulfur_x3d_node *geometry = physics_child(conversion->document, graphics, "geometry");
    if (geometry == NULL) {
        return physics_unsupported(conversion, graphics, "geometry");
    }
    if (strcmp(geometry->type, "Box") == 0) {
        shape->kind = SULFUR_PHYSICS_BOX;
        shape->half_extents = sulfur_vec3d_scale(x3d_internal_transform_vector(conversion, geometry, "size",
            (sulfur_vec3d){2, 2, 2}), 0.5);
    } else if (strcmp(geometry->type, "Sphere") == 0) {
        shape->kind = SULFUR_PHYSICS_SPHERE;
        shape->radius = x3d_internal_document_number(conversion, geometry, "radius", 1);
    } else {
        return physics_unsupported(conversion, geometry, NULL);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status visit_physics_body(struct conversion *conversion, const sulfur_x3d_node *body,
    const sulfur_scene_document_physics_visitor *visitor)
{
    const sulfur_x3d_document *document = conversion->document;
    sulfur_status status = physics_fields(conversion, body,
        "enabled fixed position orientation mass inertia linearVelocity angularVelocity");
    sulfur_physics_body_description desc = {.motion = SULFUR_PHYSICS_DYNAMIC, .mass = 1, .layers = 1,
        .mask = UINT64_MAX, .inertia = {1, 1, 1}};
    if (status != SULFUR_STATUS_SUCCESS || !x3d_internal_document_boolean(conversion, body, "enabled")) {
        return status;
    }
    const sulfur_x3d_field *fixed = sulfur_x3d_find_field(document, body->id, "fixed");
    if (fixed != NULL && fixed->value.boolean) {
        desc.motion = SULFUR_PHYSICS_STATIC;
    }
    const sulfur_x3d_field *inertia = sulfur_x3d_find_field(document, body->id, "inertia");
    if (inertia != NULL) {
        const double *matrix = inertia->value.numbers;
        if (matrix[1] != 0 || matrix[2] != 0 || matrix[3] != 0 ||
            matrix[5] != 0 || matrix[6] != 0 || matrix[7] != 0 ||
            matrix[0] <= 0 || matrix[4] <= 0 || matrix[8] <= 0) {
            return physics_unsupported(conversion, body, "inertia");
        }
        desc.inertia = (sulfur_vec3d){matrix[0], matrix[4], matrix[8]};
    }
    desc.mass = x3d_internal_document_number(conversion, body, "mass", 1);
    desc.pose.position = x3d_internal_transform_vector(conversion, body, "position", (sulfur_vec3d){0});
    desc.linear_velocity = x3d_internal_transform_vector(conversion, body, "linearVelocity", (sulfur_vec3d){0});
    desc.angular_velocity = sulfur_vec3d_scale(x3d_internal_transform_vector(conversion, body, "angularVelocity",
        (sulfur_vec3d){0}), conversion->angle_unit);
    status = x3d_internal_transform_rotation(conversion, body, "orientation", &desc.pose.rotation);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t shape_count = 0;
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(document, body->first_child); node != NULL;
         node = sulfur_x3d_get_node(document, node->next_sibling)) {
        if (!x3d_internal_metadata_node(node)) {
            ++shape_count;
        }
    }
    if (shape_count == 0 || SIZE_MAX / shape_count < sizeof(sulfur_physics_shape)) {
        return physics_unsupported(conversion, body, "geometry");
    }
    sulfur_physics_shape *shapes = calloc(shape_count, sizeof(*shapes));
    if (shapes == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(document, body->first_child); node != NULL;
         node = sulfur_x3d_get_node(document, node->next_sibling)) {
        if (x3d_internal_metadata_node(node)) {
            continue;
        }
        if (node->container_field == NULL || strcmp(node->container_field, "geometry") != 0) {
            status = physics_unsupported(conversion, body, node->container_field);
            break;
        }
        const sulfur_x3d_node *collidable = node->use == NULL ? node : sulfur_x3d_get_node(document, node->use_target);
        if (collidable == NULL) {
            status = physics_unsupported(conversion, node, "USE");
            break;
        }
        status = physics_shape(conversion, collidable, &shapes[desc.shape_count]);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (x3d_internal_document_boolean(conversion, collidable, "enabled")) {
            ++desc.shape_count;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && desc.shape_count == 0) {
        status = physics_unsupported(conversion, body, "geometry");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        desc.shapes = shapes;
        status = visitor->body(visitor->user, body->def, &desc);
    }
    free(shapes);
    return status;
}

sulfur_status x3d_internal_visit_physics(const sulfur_x3d *model, const sulfur_scene_document_physics_visitor *visitor,
    sulfur_x3d_document_diagnostic *diagnostic)
{
    const sulfur_x3d_document *document = model->expanded_document != NULL ?
        model->expanded_document : model->imported_document;
    const sulfur_x3d_information *info = sulfur_x3d_get_information(document);
    if (info == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    struct conversion conversion = {.document = document, .diagnostic = diagnostic, .angle_unit = 1};
    double length_unit = 1, mass_unit = 1;
    for (size_t i = 0; i < info->metadata_count; ++i) {
        const sulfur_x3d_metadata *metadata = sulfur_x3d_get_metadata(document, i);
        if (metadata->kind == SULFUR_X3D_UNIT) {
            if (strcmp(metadata->category, "length") == 0) {
                length_unit = metadata->conversion_factor;
            } else if (strcmp(metadata->category, "angle") == 0) {
                conversion.angle_unit = metadata->conversion_factor;
            } else if (strcmp(metadata->category, "mass") == 0) {
                mass_unit = metadata->conversion_factor;
            }
        }
    }
    for (uint32_t i = 0; i < info->node_count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(document, i);
        if (strcmp(node->type, "RigidBodyCollection") != 0) {
            continue;
        }
        if (node->parent != SULFUR_X3D_NO_NODE || node->use != NULL) {
            return physics_unsupported(&conversion, node, node->use != NULL ? "USE" : "containerField");
        }
        sulfur_status status = physics_fields(&conversion, node, "enabled gravity iterations");
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (!x3d_internal_document_boolean(&conversion, node, "enabled")) {
            continue;
        }
        const sulfur_x3d_field *iterations = sulfur_x3d_find_field(document, node->id, "iterations");
        const int32_t count = iterations == NULL ? 10 : iterations->value.integers[0];
        if (count < 1) {
            return physics_unsupported(&conversion, node, "iterations");
        }
        const sulfur_scene_document_physics_collection collection = {.name = node->def, .axes = {-1, 2, 3},
            .gravity = x3d_internal_transform_vector(&conversion, node, "gravity", (sulfur_vec3d){0, -9.8 / length_unit, 0}),
            .meters_per_unit = length_unit, .kilograms_per_unit = mass_unit, .solver_iterations = (uint32_t)count};
        status = visitor->collection(visitor->user, &collection);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        for (const sulfur_x3d_node *entry = sulfur_x3d_get_node(document, node->first_child); entry != NULL;
             entry = sulfur_x3d_get_node(document, entry->next_sibling)) {
            if (x3d_internal_metadata_node(entry)) {
                continue;
            }
            const sulfur_x3d_node *body = entry->use == NULL ? entry : sulfur_x3d_get_node(document, entry->use_target);
            if (body == NULL || strcmp(body->type, "RigidBody") != 0 || entry->container_field == NULL ||
                strcmp(entry->container_field, "bodies") != 0) {
                return physics_unsupported(&conversion, entry, NULL);
            }
            status = visit_physics_body(&conversion, body, visitor);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

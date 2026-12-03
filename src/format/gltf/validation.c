#include "gltf_internal.h"
#include <sulfur/math/arithmetic.h>

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static sulfur_status invalid(sulfur_gltf_diagnostic *diagnostic, sulfur_gltf_diagnostic_kind kind,
    size_t index, const char *property, const char *reason)
{
    return gltf_failure(diagnostic, kind, index, property,
        SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, reason);
}

static sulfur_status validate_extensions(const sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    const cgltf_data *data = document->parsed;
    for (size_t i = 0; i < data->extensions_required_count; ++i) {
        const char *name = data->extensions_required[i];
        bool declared = false;
        for (size_t j = 0; j < data->extensions_used_count && !declared; ++j) {
            declared = strcmp(data->extensions_used[j], name) == 0;
            if (j % 1024 == 0 && gltf_checkpoint(document, diagnostic) != SULFUR_STATUS_SUCCESS) {
                return diagnostic->asset.status;
            }
        }
        if (!declared || *name == '\0') {
            return invalid(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i, "extensionsRequired",
                "Required extension must also appear in extensionsUsed");
        }
    }
    for (size_t i = 0; i < data->extensions_used_count; ++i) {
        if (*data->extensions_used[i] == '\0') {
            return invalid(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i, "extensionsUsed",
                "Extension name must be nonempty");
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status validate_graph(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    const cgltf_data *data = document->parsed;
    if (data->nodes_count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    asset_budget *budget = &document->budget;
    const size_t bytes = data->nodes_count * sizeof(uint32_t);
    if (data->nodes_count > GLTF_MAX_NODES || data->scenes_count >= UINT32_MAX ||
        !asset_charge(&budget->temporary, bytes, budget->limits.max_temporary_bytes)) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, SULFUR_GLTF_NO_INDEX, "nodes",
            SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Node validation exceeds hierarchy or byte limit");
    }
    uint32_t *depths = calloc(data->nodes_count, sizeof(*depths));
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (depths == NULL) {
        budget->temporary -= bytes;
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, SULFUR_GLTF_NO_INDEX, "nodes",
            SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate graph validation state");
    }
    for (size_t i = 0; i < data->nodes_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const cgltf_node *node = &data->nodes[i];
        if (node->has_matrix && (node->has_translation || node->has_rotation || node->has_scale)) {
            status = invalid(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, i, "nodes.matrix",
                "Matrix and TRS cannot coexist on the same node");
            break;
        }
        sulfur_scene_node transform = sulfur_scene_node_default();
        status = gltf_node_transform(node, &transform);
        if (status != SULFUR_STATUS_SUCCESS) {
            status = gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, i, "nodes.transform",
                SULFUR_ASSET_FAILURE_NONE, status, "Node transform must be finite affine TRS with a unit quaternion");
            break;
        }
        if (i % 1024 == 0) {
            status = gltf_checkpoint(document, diagnostic);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
        const cgltf_node *at = node;
        uint32_t chain = 0;
        while (at != NULL && depths[at - data->nodes] == 0) {
            depths[at - data->nodes] = UINT32_MAX;
            at = at->parent;
            ++chain;
        }
        if (at != NULL && depths[at - data->nodes] == UINT32_MAX) {
            status = invalid(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, (size_t)(at - data->nodes), "nodes",
                "Node hierarchy contains a cycle");
            break;
        }
        uint32_t depth = chain + (at != NULL ? depths[at - data->nodes] : 0);
        if (depth > GLTF_MAX_DEPTH) {
            status = gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, i, "nodes",
                SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Node hierarchy exceeds 256 levels");
            break;
        }
        for (at = node; at != NULL && depths[at - data->nodes] == UINT32_MAX; at = at->parent) {
            depths[at - data->nodes] = depth--;
        }
    }
    memset(depths, 0, bytes);
    size_t work = 0;
    for (size_t i = 0; i < data->scenes_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const cgltf_scene *scene = &data->scenes[i];
        for (size_t j = 0; j < scene->nodes_count; ++j) {
            const size_t root = (size_t)(scene->nodes[j] - data->nodes);
            if (depths[root] == i + 1) {
                status = invalid(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, i, "scenes.nodes",
                    "Scene lists a root more than once");
                break;
            }
            depths[root] = (uint32_t)(i + 1);
            if (++work % 1024 == 0 && (status = gltf_checkpoint(document, diagnostic)) != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
    }
    free(depths);
    budget->temporary -= bytes;
    return status;
}

sulfur_status gltf_validate_structure(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    sulfur_status status = validate_extensions(document, diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = validate_graph(document, diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const cgltf_data *data = document->parsed;
    for (size_t i = 0; i < data->images_count; ++i) {
        const cgltf_image *image = &data->images[i];
        if ((image->uri == NULL) == (image->buffer_view == NULL) ||
            (image->buffer_view != NULL && image->mime_type == NULL)) {
            return invalid(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, i, "images",
                "Image requires exactly one URI or buffer view and a MIME type for a view");
        }
    }
    for (size_t i = 0; i < data->cameras_count; ++i) {
        const cgltf_camera *camera = &data->cameras[i];
        bool valid = false;
        if (camera->type == cgltf_camera_type_perspective) {
            const cgltf_camera_perspective *p = &camera->data.perspective;
            valid = p->yfov > 0 && p->yfov < SULFUR_MATH_PI_F32 && isfinite(p->znear) && p->znear > 0 &&
                (!p->has_zfar || (isfinite(p->zfar) && p->zfar > p->znear)) &&
                (!p->has_aspect_ratio || (isfinite(p->aspect_ratio) && p->aspect_ratio > 0));
        } else if (camera->type == cgltf_camera_type_orthographic) {
            const cgltf_camera_orthographic *o = &camera->data.orthographic;
            valid = fabsf(o->xmag) <= FLT_MAX * .5f && o->xmag != 0 &&
                fabsf(o->ymag) <= FLT_MAX * .5f && o->ymag != 0 &&
                isfinite(o->znear) && o->znear >= 0 && isfinite(o->zfar) && o->zfar > o->znear;
        }
        if (!valid) {
            return invalid(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, i, "cameras",
                "Camera is missing required projection parameters or has invalid values");
        }
    }
    for (size_t i = 0; i < data->lights_count; ++i) {
        const cgltf_light *light = &data->lights[i];
        const bool directional = light->type == cgltf_light_type_directional;
        const bool spot = light->type == cgltf_light_type_spot;
        if ((!directional && light->type != cgltf_light_type_point && !spot) ||
            !isfinite(light->intensity) || light->intensity < 0 ||
            !isfinite(light->range) || light->range < 0 || (directional && light->range != 0) ||
            !(light->color[0] >= 0 && light->color[0] <= 1 && light->color[1] >= 0 && light->color[1] <= 1 &&
                light->color[2] >= 0 && light->color[2] <= 1) ||
            (spot && !(light->spot_inner_cone_angle >= 0 && light->spot_inner_cone_angle < light->spot_outer_cone_angle &&
                light->spot_outer_cone_angle <= SULFUR_MATH_PI_F32 * .5f))) {
            return invalid(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, i, "KHR_lights_punctual.lights",
                "Punctual light has an invalid type, color, intensity, range or spot cone");
        }
        if (i % 1024 == 0 && gltf_checkpoint(document, diagnostic) != SULFUR_STATUS_SUCCESS) {
            return diagnostic->asset.status;
        }
    }
    return gltf_checkpoint(document, diagnostic);
}

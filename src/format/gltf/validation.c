#include "gltf_internal.h"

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
    if (!asset_charge(&budget->temporary, data->nodes_count, budget->limits.max_temporary_bytes)) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, SULFUR_GLTF_NO_INDEX, "nodes",
            SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Node validation exceeds temporary byte limit");
    }
    uint8_t *visited = calloc(data->nodes_count, 1);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (visited == NULL) {
        budget->temporary -= data->nodes_count;
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, SULFUR_GLTF_NO_INDEX, "nodes",
            SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate graph validation state");
    }
    size_t work = 0;
    for (size_t i = 0; i < data->nodes_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const cgltf_node *node = &data->nodes[i];
        if (node->has_matrix && (node->has_translation || node->has_rotation || node->has_scale)) {
            status = invalid(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, i, "nodes.matrix",
                "Matrix and TRS cannot coexist on the same node");
            break;
        }
        const cgltf_node *at = node;
        while (at != NULL && visited[at - data->nodes] == 0) {
            visited[at - data->nodes] = 1;
            at = at->parent;
            if (++work % 1024 == 0 && gltf_checkpoint(document, diagnostic) != SULFUR_STATUS_SUCCESS) {
                status = diagnostic->asset.status;
                break;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (at != NULL && visited[at - data->nodes] == 1) {
            status = invalid(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, (size_t)(at - data->nodes), "nodes",
                "Node hierarchy contains a cycle");
            break;
        }
        for (at = node; at != NULL && visited[at - data->nodes] == 1; at = at->parent) {
            visited[at - data->nodes] = 2;
        }
    }
    free(visited);
    budget->temporary -= data->nodes_count;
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
            valid = isfinite(p->yfov) && p->yfov > 0 && isfinite(p->znear) && p->znear > 0 &&
                (!p->has_zfar || (isfinite(p->zfar) && p->zfar > p->znear)) &&
                (!p->has_aspect_ratio || (isfinite(p->aspect_ratio) && p->aspect_ratio > 0));
        } else if (camera->type == cgltf_camera_type_orthographic) {
            const cgltf_camera_orthographic *o = &camera->data.orthographic;
            valid = isfinite(o->xmag) && o->xmag != 0 && isfinite(o->ymag) && o->ymag != 0 &&
                isfinite(o->znear) && o->znear >= 0 && isfinite(o->zfar) && o->zfar > o->znear;
        }
        if (!valid) {
            return invalid(diagnostic, SULFUR_GLTF_DIAGNOSTIC_STRUCTURE, i, "cameras",
                "Camera is missing required projection parameters or has invalid values");
        }
    }
    return gltf_checkpoint(document, diagnostic);
}

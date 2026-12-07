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

bool gltf_channel_has_pointer_extension(const cgltf_animation_channel *channel)
{
    if (channel == NULL) return false;
    for (size_t i = 0; i < channel->extensions_count; ++i) {
        if (channel->extensions[i].name != NULL &&
            strcmp(channel->extensions[i].name, "KHR_animation_pointer") == 0) {
            return true;
        }
    }
    return false;
}

static void skip_ws(const char **cursor)
{
    while (**cursor == ' ' || **cursor == '\t' || **cursor == '\r' || **cursor == '\n') {
        ++(*cursor);
    }
}

static int parse_hex4(const char **cursor)
{
    int value = 0;
    for (unsigned i = 0U; i < 4U; ++i) {
        const int digit = asset_hex_digit((unsigned char)(*cursor)[i]);
        if (digit < 0) return -1;
        value = (value << 4) | digit;
    }
    *cursor += 4;
    return value;
}

static bool append_utf8(char *out, size_t capacity, size_t *length, int codepoint)
{
    unsigned char encoded[4];
    size_t width = 0;
    if (codepoint <= 0 || codepoint > 0x10FFFF) {
        return false;
    }
    if (codepoint <= 0x7F) {
        encoded[width++] = (unsigned char)codepoint;
    } else if (codepoint <= 0x7FF) {
        encoded[width++] = (unsigned char)(0xC0 | (codepoint >> 6));
        encoded[width++] = (unsigned char)(0x80 | (codepoint & 0x3F));
    } else if (codepoint <= 0xFFFF) {
        encoded[width++] = (unsigned char)(0xE0 | (codepoint >> 12));
        encoded[width++] = (unsigned char)(0x80 | ((codepoint >> 6) & 0x3F));
        encoded[width++] = (unsigned char)(0x80 | (codepoint & 0x3F));
    } else {
        encoded[width++] = (unsigned char)(0xF0 | (codepoint >> 18));
        encoded[width++] = (unsigned char)(0x80 | ((codepoint >> 12) & 0x3F));
        encoded[width++] = (unsigned char)(0x80 | ((codepoint >> 6) & 0x3F));
        encoded[width++] = (unsigned char)(0x80 | (codepoint & 0x3F));
    }
    if (*length + width >= capacity) return false;
    memcpy(out + *length, encoded, width);
    *length += width;
    return true;
}

static bool parse_json_string(const char **cursor, char *out, size_t capacity)
{
    const char *p = *cursor;
    if (*p != '"') return false;
    ++p;
    size_t length = 0;
    while (*p != '\0') {
        const unsigned char c = (unsigned char)*p++;
        if (c == '"') {
            if (out != NULL) out[length] = '\0';
            *cursor = p;
            return true;
        }
        if (c < 32U) return false;
        if (c != '\\') {
            if (out != NULL) {
                if (length + 1U >= capacity) return false;
                out[length++] = (char)c;
            }
            continue;
        }
        const char esc = *p++;
        char decoded = '\0';
        switch (esc) {
        case '"': case '\\': case '/': decoded = esc; break;
        case 'b': decoded = '\b'; break;
        case 'f': decoded = '\f'; break;
        case 'n': decoded = '\n'; break;
        case 'r': decoded = '\r'; break;
        case 't': decoded = '\t'; break;
        case 'u': {
            int codepoint = parse_hex4(&p);
            if (codepoint < 0 || (codepoint >= 0xDC00 && codepoint <= 0xDFFF)) return false;
            if (codepoint >= 0xD800 && codepoint <= 0xDBFF) {
                if (p[0] != '\\' || p[1] != 'u') return false;
                p += 2;
                const int low = parse_hex4(&p);
                if (low < 0xDC00 || low > 0xDFFF) return false;
                codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (low - 0xDC00);
            }
            if (codepoint == 0) return false;
            if (out != NULL && !append_utf8(out, capacity, &length, codepoint)) return false;
            continue;
        }
        default: return false;
        }
        if (out != NULL) {
            if (length + 1U >= capacity) return false;
            out[length++] = decoded;
        }
    }
    return false;
}

static bool skip_json_value(const char **cursor, unsigned depth)
{
    if (depth > 32U) return false;
    skip_ws(cursor);
    const char *p = *cursor;
    if (*p == '"') {
        return parse_json_string(cursor, NULL, 0);
    }
    if (*p == '{' || *p == '[') {
        const bool object = *p == '{';
        const char close = object ? '}' : ']';
        ++p;
        *cursor = p;
        skip_ws(cursor);
        if (**cursor == close) {
            ++(*cursor);
            return true;
        }
        for (;;) {
            if (object) {
                skip_ws(cursor);
                if (!parse_json_string(cursor, NULL, 0)) return false;
                skip_ws(cursor);
                if (**cursor != ':') return false;
                ++(*cursor);
            }
            if (!skip_json_value(cursor, depth + 1U)) return false;
            skip_ws(cursor);
            if (**cursor == ',') {
                ++(*cursor);
                continue;
            }
            if (**cursor != close) return false;
            ++(*cursor);
            return true;
        }
    }
    if (strncmp(p, "true", 4) == 0) { *cursor = p + 4; return true; }
    if (strncmp(p, "false", 5) == 0) { *cursor = p + 5; return true; }
    if (strncmp(p, "null", 4) == 0) { *cursor = p + 4; return true; }
    if (*p == '-') ++p;
    if (*p == '0') {
        ++p;
    } else if (*p >= '1' && *p <= '9') {
        while (*p >= '0' && *p <= '9') ++p;
    } else {
        return false;
    }
    if (*p == '.') {
        ++p;
        if (*p < '0' || *p > '9') return false;
        while (*p >= '0' && *p <= '9') ++p;
    }
    if (*p == 'e' || *p == 'E') {
        ++p;
        if (*p == '+' || *p == '-') ++p;
        if (*p < '0' || *p > '9') return false;
        while (*p >= '0' && *p <= '9') ++p;
    }
    *cursor = p;
    return true;
}

static bool extract_pointer_string(const cgltf_animation_channel *channel, char *out, size_t capacity)
{
    const char *json = NULL;
    for (size_t i = 0; i < channel->extensions_count; ++i) {
        if (channel->extensions[i].name != NULL &&
            strcmp(channel->extensions[i].name, "KHR_animation_pointer") == 0) {
            if (json != NULL) return false;
            json = channel->extensions[i].data;
        }
    }
    if (json == NULL) return false;
    const char *cursor = json;
    skip_ws(&cursor);
    if (*cursor != '{') return false;
    ++cursor;
    skip_ws(&cursor);
    bool found = false;
    if (*cursor != '}') {
        for (;;) {
            skip_ws(&cursor);
            char key[64];
            if (!parse_json_string(&cursor, key, sizeof(key))) return false;
            skip_ws(&cursor);
            if (*cursor != ':') return false;
            ++cursor;
            skip_ws(&cursor);
            if (strcmp(key, "pointer") == 0) {
                if (found || !parse_json_string(&cursor, out, capacity)) return false;
                found = true;
            } else if (!skip_json_value(&cursor, 0)) {
                return false;
            }
            skip_ws(&cursor);
            if (*cursor == ',') {
                ++cursor;
                continue;
            }
            if (*cursor != '}') return false;
            break;
        }
    }
    ++cursor;
    skip_ws(&cursor);
    return found && *cursor == '\0';
}

static bool parse_pointer_tokens(const char *pointer, char storage[512], const char *tokens[8], size_t *count)
{
    if (pointer[0] != '/') return false;
    size_t written = 0, n = 0;
    const char *p = pointer;
    while (*p == '/') {
        if (n >= 8U) return false;
        ++p;
        tokens[n++] = storage + written;
        while (*p != '\0' && *p != '/') {
            char c = *p++;
            if (c == '~') {
                if (*p == '0') {
                    c = '~';
                } else if (*p == '1') {
                    c = '/';
                } else {
                    return false;
                }
                ++p;
            }
            if (written + 1U >= 512U) return false;
            storage[written++] = c;
        }
        if (written + 1U >= 512U) return false;
        storage[written++] = '\0';
    }
    *count = n;
    return n != 0U;
}

static bool parse_pointer_index(const char *token, size_t *out)
{
    if (token[0] == '\0') return false;
    if (token[0] == '0') {
        if (token[1] != '\0') return false;
        *out = 0;
        return true;
    }
    size_t value = 0;
    for (const char *p = token; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') return false;
        const size_t digit = (size_t)(*p - '0');
        if (value > (SIZE_MAX - digit) / 10U) return false;
        value = value * 10U + digit;
    }
    *out = value;
    return true;
}

static sulfur_status resolve_texture_transform_pointer(const cgltf_texture_view *view,
    sulfur_animation_texture_binding binding, bool has_secondary, sulfur_animation_texture_binding secondary,
    const char *const *tail, size_t tail_count, size_t material_index, gltf_pointer_target *target)
{
    if (tail_count != 3U || strcmp(tail[0], "extensions") != 0 ||
        strcmp(tail[1], "KHR_texture_transform") != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (view == NULL || view->texture == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_animation_texture_property property;
    cgltf_type expected;
    if (strcmp(tail[2], "offset") == 0) {
        property = SULFUR_ANIMATION_TEXTURE_OFFSET;
        expected = cgltf_type_vec2;
    } else if (strcmp(tail[2], "scale") == 0) {
        property = SULFUR_ANIMATION_TEXTURE_SCALE;
        expected = cgltf_type_vec2;
    } else if (strcmp(tail[2], "rotation") == 0) {
        property = SULFUR_ANIMATION_TEXTURE_ROTATION;
        expected = cgltf_type_scalar;
    } else {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *target = (gltf_pointer_target){
        .kind = GLTF_POINTER_TEXTURE_TRANSFORM,
        .index = material_index,
        .expected_type = expected,
        .texture_binding = binding,
        .secondary_texture_binding = secondary,
        .has_secondary_texture = has_secondary,
        .texture_property = property,
    };
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resolve_material_pointer(const cgltf_data *data, const char *const *tokens, size_t count,
    gltf_pointer_target *target)
{
    size_t index;
    if (count < 3U || !parse_pointer_index(tokens[1], &index) || index >= data->materials_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const cgltf_material *material = &data->materials[index];
    const bool pbr = !material->unlit && !material->has_pbr_specular_glossiness;
    if (count == 3U) {
        if (strcmp(tokens[2], "alphaCutoff") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_ALPHA_CUTOFF};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(tokens[2], "emissiveFactor") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_vec3, .appearance_property = SULFUR_ANIMATION_MATERIAL_EMISSIVE_COLOR};
            return SULFUR_STATUS_SUCCESS;
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(tokens[2], "pbrMetallicRoughness") == 0) {
        if (count == 4U) {
            if (strcmp(tokens[3], "baseColorFactor") == 0) {
                *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                    .expected_type = cgltf_type_vec4, .appearance_property = SULFUR_ANIMATION_MATERIAL_BASE_COLOR};
                return SULFUR_STATUS_SUCCESS;
            }
            if (strcmp(tokens[3], "metallicFactor") == 0) {
                if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
                *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                    .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_METALLIC};
                return SULFUR_STATUS_SUCCESS;
            }
            if (strcmp(tokens[3], "roughnessFactor") == 0) {
                if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
                *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                    .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_ROUGHNESS};
                return SULFUR_STATUS_SUCCESS;
            }
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (strcmp(tokens[3], "baseColorTexture") == 0) {
            return resolve_texture_transform_pointer(&material->pbr_metallic_roughness.base_color_texture,
                SULFUR_ANIMATION_TEXTURE_DIFFUSE, false, SULFUR_ANIMATION_TEXTURE_DIFFUSE,
                tokens + 4, count - 4U, index, target);
        }
        if (strcmp(tokens[3], "metallicRoughnessTexture") == 0) {
            if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
            return resolve_texture_transform_pointer(&material->pbr_metallic_roughness.metallic_roughness_texture,
                SULFUR_ANIMATION_TEXTURE_METALLIC, true, SULFUR_ANIMATION_TEXTURE_ROUGHNESS,
                tokens + 4, count - 4U, index, target);
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(tokens[2], "normalTexture") == 0) {
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (count == 4U && strcmp(tokens[3], "scale") == 0) {
            if (material->normal_texture.texture == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_NORMAL_STRENGTH};
            return SULFUR_STATUS_SUCCESS;
        }
        return resolve_texture_transform_pointer(&material->normal_texture,
            SULFUR_ANIMATION_TEXTURE_NORMAL, false, SULFUR_ANIMATION_TEXTURE_NORMAL,
            tokens + 3, count - 3U, index, target);
    }
    if (strcmp(tokens[2], "occlusionTexture") == 0) {
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (count == 4U && strcmp(tokens[3], "strength") == 0) {
            if (material->occlusion_texture.texture == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_OCCLUSION_STRENGTH};
            return SULFUR_STATUS_SUCCESS;
        }
        return resolve_texture_transform_pointer(&material->occlusion_texture,
            SULFUR_ANIMATION_TEXTURE_OCCLUSION, false, SULFUR_ANIMATION_TEXTURE_OCCLUSION,
            tokens + 3, count - 3U, index, target);
    }
    if (strcmp(tokens[2], "emissiveTexture") == 0) {
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        return resolve_texture_transform_pointer(&material->emissive_texture,
            SULFUR_ANIMATION_TEXTURE_EMISSIVE, false, SULFUR_ANIMATION_TEXTURE_EMISSIVE,
            tokens + 3, count - 3U, index, target);
    }
    if (strcmp(tokens[2], "extensions") != 0 || count < 5U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const char *ext = tokens[3], *prop = tokens[4];
    if (strcmp(ext, "KHR_materials_emissive_strength") == 0) {
        if (count == 5U && strcmp(prop, "emissiveStrength") == 0) {
            if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_EMISSIVE_INTENSITY};
            return SULFUR_STATUS_SUCCESS;
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(ext, "KHR_materials_ior") == 0) {
        if (count == 5U && strcmp(prop, "ior") == 0) {
            if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_IOR};
            return SULFUR_STATUS_SUCCESS;
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(ext, "KHR_materials_specular") == 0) {
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (count == 5U && strcmp(prop, "specularFactor") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_SPECULAR_STRENGTH};
            return SULFUR_STATUS_SUCCESS;
        }
        if (count == 5U && strcmp(prop, "specularColorFactor") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_vec3, .appearance_property = SULFUR_ANIMATION_MATERIAL_SPECULAR_COLOR};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(prop, "specularTexture") == 0) {
            return resolve_texture_transform_pointer(&material->specular.specular_texture,
                SULFUR_ANIMATION_TEXTURE_PBR_SPECULAR_STRENGTH, false, SULFUR_ANIMATION_TEXTURE_PBR_SPECULAR_STRENGTH,
                tokens + 5, count - 5U, index, target);
        }
        if (strcmp(prop, "specularColorTexture") == 0) {
            return resolve_texture_transform_pointer(&material->specular.specular_color_texture,
                SULFUR_ANIMATION_TEXTURE_PBR_SPECULAR_COLOR, false, SULFUR_ANIMATION_TEXTURE_PBR_SPECULAR_COLOR,
                tokens + 5, count - 5U, index, target);
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(ext, "KHR_materials_clearcoat") == 0) {
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (count == 5U && strcmp(prop, "clearcoatFactor") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_CLEARCOAT};
            return SULFUR_STATUS_SUCCESS;
        }
        if (count == 5U && strcmp(prop, "clearcoatRoughnessFactor") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_CLEARCOAT_ROUGHNESS};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(prop, "clearcoatTexture") == 0) {
            return resolve_texture_transform_pointer(&material->clearcoat.clearcoat_texture,
                SULFUR_ANIMATION_TEXTURE_CLEARCOAT, false, SULFUR_ANIMATION_TEXTURE_CLEARCOAT,
                tokens + 5, count - 5U, index, target);
        }
        if (strcmp(prop, "clearcoatRoughnessTexture") == 0) {
            return resolve_texture_transform_pointer(&material->clearcoat.clearcoat_roughness_texture,
                SULFUR_ANIMATION_TEXTURE_CLEARCOAT_ROUGHNESS, false, SULFUR_ANIMATION_TEXTURE_CLEARCOAT_ROUGHNESS,
                tokens + 5, count - 5U, index, target);
        }
        if (strcmp(prop, "clearcoatNormalTexture") == 0) {
            if (count == 6U && strcmp(tokens[5], "scale") == 0) {
                if (material->clearcoat.clearcoat_normal_texture.texture == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
                *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                    .expected_type = cgltf_type_scalar,
                    .appearance_property = SULFUR_ANIMATION_MATERIAL_CLEARCOAT_NORMAL_STRENGTH};
                return SULFUR_STATUS_SUCCESS;
            }
            return resolve_texture_transform_pointer(&material->clearcoat.clearcoat_normal_texture,
                SULFUR_ANIMATION_TEXTURE_CLEARCOAT_NORMAL, false, SULFUR_ANIMATION_TEXTURE_CLEARCOAT_NORMAL,
                tokens + 5, count - 5U, index, target);
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(ext, "KHR_materials_sheen") == 0) {
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (count == 5U && strcmp(prop, "sheenColorFactor") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_vec3, .appearance_property = SULFUR_ANIMATION_MATERIAL_SHEEN_COLOR};
            return SULFUR_STATUS_SUCCESS;
        }
        if (count == 5U && strcmp(prop, "sheenRoughnessFactor") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_SHEEN_ROUGHNESS};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(prop, "sheenColorTexture") == 0) {
            return resolve_texture_transform_pointer(&material->sheen.sheen_color_texture,
                SULFUR_ANIMATION_TEXTURE_SHEEN_COLOR, false, SULFUR_ANIMATION_TEXTURE_SHEEN_COLOR,
                tokens + 5, count - 5U, index, target);
        }
        if (strcmp(prop, "sheenRoughnessTexture") == 0) {
            return resolve_texture_transform_pointer(&material->sheen.sheen_roughness_texture,
                SULFUR_ANIMATION_TEXTURE_SHEEN_ROUGHNESS, false, SULFUR_ANIMATION_TEXTURE_SHEEN_ROUGHNESS,
                tokens + 5, count - 5U, index, target);
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(ext, "KHR_materials_anisotropy") == 0) {
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (count == 5U && strcmp(prop, "anisotropyStrength") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_ANISOTROPY};
            return SULFUR_STATUS_SUCCESS;
        }
        if (count == 5U && strcmp(prop, "anisotropyRotation") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_ANISOTROPY_ROTATION};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(prop, "anisotropyTexture") == 0) {
            return resolve_texture_transform_pointer(&material->anisotropy.anisotropy_texture,
                SULFUR_ANIMATION_TEXTURE_ANISOTROPY, false, SULFUR_ANIMATION_TEXTURE_ANISOTROPY,
                tokens + 5, count - 5U, index, target);
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(ext, "KHR_materials_transmission") == 0) {
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (count == 5U && strcmp(prop, "transmissionFactor") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_TRANSMISSION};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(prop, "transmissionTexture") == 0) {
            return resolve_texture_transform_pointer(&material->transmission.transmission_texture,
                SULFUR_ANIMATION_TEXTURE_TRANSMISSION, false, SULFUR_ANIMATION_TEXTURE_TRANSMISSION,
                tokens + 5, count - 5U, index, target);
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(ext, "KHR_materials_volume") == 0) {
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (count == 5U && strcmp(prop, "thicknessFactor") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_THICKNESS};
            return SULFUR_STATUS_SUCCESS;
        }
        if (count == 5U && strcmp(prop, "attenuationDistance") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_ATTENUATION_DISTANCE};
            return SULFUR_STATUS_SUCCESS;
        }
        if (count == 5U && strcmp(prop, "attenuationColor") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_vec3, .appearance_property = SULFUR_ANIMATION_MATERIAL_ATTENUATION_COLOR};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(prop, "thicknessTexture") == 0) {
            return resolve_texture_transform_pointer(&material->volume.thickness_texture,
                SULFUR_ANIMATION_TEXTURE_THICKNESS, false, SULFUR_ANIMATION_TEXTURE_THICKNESS,
                tokens + 5, count - 5U, index, target);
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(ext, "KHR_materials_iridescence") == 0) {
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (count == 5U && strcmp(prop, "iridescenceFactor") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_IRIDESCENCE};
            return SULFUR_STATUS_SUCCESS;
        }
        if (count == 5U && strcmp(prop, "iridescenceIor") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_IOR};
            return SULFUR_STATUS_SUCCESS;
        }
        if (count == 5U && strcmp(prop, "iridescenceThicknessMinimum") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar,
                .appearance_property = SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_THICKNESS_MIN};
            return SULFUR_STATUS_SUCCESS;
        }
        if (count == 5U && strcmp(prop, "iridescenceThicknessMaximum") == 0) {
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar,
                .appearance_property = SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_THICKNESS_MAX};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(prop, "iridescenceTexture") == 0) {
            return resolve_texture_transform_pointer(&material->iridescence.iridescence_texture,
                SULFUR_ANIMATION_TEXTURE_IRIDESCENCE, false, SULFUR_ANIMATION_TEXTURE_IRIDESCENCE,
                tokens + 5, count - 5U, index, target);
        }
        if (strcmp(prop, "iridescenceThicknessTexture") == 0) {
            return resolve_texture_transform_pointer(&material->iridescence.iridescence_thickness_texture,
                SULFUR_ANIMATION_TEXTURE_IRIDESCENCE_THICKNESS, false, SULFUR_ANIMATION_TEXTURE_IRIDESCENCE_THICKNESS,
                tokens + 5, count - 5U, index, target);
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(ext, "KHR_materials_dispersion") == 0) {
        if (count == 5U && strcmp(prop, "dispersion") == 0) {
            if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_MATERIAL_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_MATERIAL_DISPERSION};
            return SULFUR_STATUS_SUCCESS;
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status gltf_resolve_animation_pointer(const cgltf_data *data, const cgltf_animation_channel *channel,
    gltf_pointer_target *target)
{
    if (data == NULL || channel == NULL || target == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *target = (gltf_pointer_target){0};
    if (channel->target_path != cgltf_animation_path_type_pointer || channel->target_node != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    char pointer[512];
    if (!extract_pointer_string(channel, pointer, sizeof(pointer))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    char storage[512];
    const char *tokens[8];
    size_t count = 0;
    if (!parse_pointer_tokens(pointer, storage, tokens, &count)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (strcmp(tokens[0], "nodes") == 0) {
        size_t index;
        if (count != 3U || !parse_pointer_index(tokens[1], &index) || index >= data->nodes_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const cgltf_node *node = &data->nodes[index];
        if (strcmp(tokens[2], "translation") == 0) {
            if (node->has_matrix) return SULFUR_STATUS_INVALID_ARGUMENT;
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_NODE_TRANSLATION, .index = index, .expected_type = cgltf_type_vec3};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(tokens[2], "rotation") == 0) {
            if (node->has_matrix) return SULFUR_STATUS_INVALID_ARGUMENT;
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_NODE_ROTATION, .index = index, .expected_type = cgltf_type_vec4};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(tokens[2], "scale") == 0) {
            if (node->has_matrix) return SULFUR_STATUS_INVALID_ARGUMENT;
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_NODE_SCALE, .index = index, .expected_type = cgltf_type_vec3};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(tokens[2], "weights") == 0) {
            if (node->mesh == NULL || node->mesh->primitives_count == 0 || node->mesh->primitives[0].targets_count == 0) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_NODE_WEIGHTS, .index = index, .expected_type = cgltf_type_scalar};
            return SULFUR_STATUS_SUCCESS;
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(tokens[0], "cameras") == 0) {
        size_t index;
        if (count != 4U || !parse_pointer_index(tokens[1], &index) || index >= data->cameras_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const cgltf_camera *camera = &data->cameras[index];
        if (strcmp(tokens[2], "perspective") == 0) {
            if (camera->type != cgltf_camera_type_perspective) return SULFUR_STATUS_INVALID_ARGUMENT;
            sulfur_animation_appearance_property prop;
            if (strcmp(tokens[3], "yfov") == 0) prop = SULFUR_ANIMATION_CAMERA_FOV;
            else if (strcmp(tokens[3], "znear") == 0) prop = SULFUR_ANIMATION_CAMERA_NEAR_PLANE;
            else if (strcmp(tokens[3], "zfar") == 0) prop = SULFUR_ANIMATION_CAMERA_FAR_PLANE;
            else if (strcmp(tokens[3], "aspectRatio") == 0) prop = SULFUR_ANIMATION_CAMERA_ASPECT;
            else return SULFUR_STATUS_UNSUPPORTED;
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_CAMERA_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = prop};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(tokens[2], "orthographic") == 0) {
            if (camera->type != cgltf_camera_type_orthographic) return SULFUR_STATUS_INVALID_ARGUMENT;
            sulfur_animation_appearance_property prop;
            if (strcmp(tokens[3], "xmag") == 0) prop = SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_X;
            else if (strcmp(tokens[3], "ymag") == 0) prop = SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_Y;
            else if (strcmp(tokens[3], "znear") == 0) prop = SULFUR_ANIMATION_CAMERA_NEAR_PLANE;
            else if (strcmp(tokens[3], "zfar") == 0) prop = SULFUR_ANIMATION_CAMERA_FAR_PLANE;
            else return SULFUR_STATUS_UNSUPPORTED;
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_CAMERA_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = prop};
            return SULFUR_STATUS_SUCCESS;
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(tokens[0], "extensions") == 0 && count >= 5U &&
        strcmp(tokens[1], "KHR_lights_punctual") == 0 && strcmp(tokens[2], "lights") == 0) {
        size_t index;
        if (!parse_pointer_index(tokens[3], &index) || index >= data->lights_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const cgltf_light *light = &data->lights[index];
        if (count == 5U) {
            if (strcmp(tokens[4], "color") == 0) {
                *target = (gltf_pointer_target){.kind = GLTF_POINTER_LIGHT_PROPERTY, .index = index,
                    .expected_type = cgltf_type_vec3, .appearance_property = SULFUR_ANIMATION_LIGHT_COLOR};
                return SULFUR_STATUS_SUCCESS;
            }
            if (strcmp(tokens[4], "intensity") == 0) {
                *target = (gltf_pointer_target){.kind = GLTF_POINTER_LIGHT_PROPERTY, .index = index,
                    .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_LIGHT_INTENSITY};
                return SULFUR_STATUS_SUCCESS;
            }
            if (strcmp(tokens[4], "range") == 0) {
                if (light->type != cgltf_light_type_point && light->type != cgltf_light_type_spot) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                *target = (gltf_pointer_target){.kind = GLTF_POINTER_LIGHT_PROPERTY, .index = index,
                    .expected_type = cgltf_type_scalar, .appearance_property = SULFUR_ANIMATION_LIGHT_RANGE};
                return SULFUR_STATUS_SUCCESS;
            }
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (count == 6U && strcmp(tokens[4], "spot") == 0) {
            if (light->type != cgltf_light_type_spot) return SULFUR_STATUS_INVALID_ARGUMENT;
            sulfur_animation_appearance_property prop;
            if (strcmp(tokens[5], "innerConeAngle") == 0) prop = SULFUR_ANIMATION_LIGHT_INNER_CONE;
            else if (strcmp(tokens[5], "outerConeAngle") == 0) prop = SULFUR_ANIMATION_LIGHT_OUTER_CONE;
            else return SULFUR_STATUS_UNSUPPORTED;
            *target = (gltf_pointer_target){.kind = GLTF_POINTER_LIGHT_PROPERTY, .index = index,
                .expected_type = cgltf_type_scalar, .appearance_property = prop};
            return SULFUR_STATUS_SUCCESS;
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (strcmp(tokens[0], "materials") == 0) {
        return resolve_material_pointer(data, tokens, count, target);
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

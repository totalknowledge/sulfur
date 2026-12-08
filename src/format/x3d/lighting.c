#define _GNU_SOURCE
#include "x3d_internal.h"

sulfur_light_type x3d_internal_authored_light_type(const sulfur_x3d_node *node)
{
    if (strcmp(node->type, "DirectionalLight") == 0) return SULFUR_LIGHT_DIRECTIONAL;
    if (strcmp(node->type, "PointLight") == 0) return SULFUR_LIGHT_POINT;
    if (strcmp(node->type, "SpotLight") == 0) return SULFUR_LIGHT_SPOT;
    return SULFUR_LIGHT_UNSUPPORTED;
}

sulfur_status x3d_internal_light_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_light_type light_type, const char *name, uint32_t *out)
{
    const bool four = x3d_internal_version_four(conversion);
    const bool directional = light_type == SULFUR_LIGHT_DIRECTIONAL;
    const bool spot = light_type == SULFUR_LIGHT_SPOT;
    const sulfur_x3d_field *global = sulfur_x3d_find_field(conversion->document, node->id, "global");
    const sulfur_x3d_field *shadows = sulfur_x3d_find_field(conversion->document, node->id, "shadows");
    const sulfur_x3d_field *shadow_intensity = sulfur_x3d_find_field(conversion->document, node->id, "shadowIntensity");
    if (global != NULL && strcmp(sulfur_x3d_get_info(conversion->document)->version, "3.0") == 0) {
        return x3d_internal_invalid_field(conversion, node, "global", "Light global scope requires X3D 3.1 or newer");
    }
    if (!four && (shadows != NULL || shadow_intensity != NULL)) {
        return x3d_internal_invalid_field(conversion, node, shadows != NULL ? "shadows" : "shadowIntensity",
            "Authored light shadows require X3D 4.0");
    }
    x3d_internal_inspect_fields(conversion, node, directional ?
        "ambientIntensity color global intensity on shadows shadowIntensity direction" : spot ?
        "ambientIntensity color global intensity on shadows shadowIntensity location radius attenuation direction beamWidth cutOffAngle" :
        "ambientIntensity color global intensity on shadows shadowIntensity location radius attenuation");
    x3d_internal_inspect_children(conversion, node);
    sulfur_scene_light light = sulfur_scene_light_default(light_type);
    light.name = name;
    light.color = x3d_internal_document_vector(conversion, node, "color", light.color);
    light.enabled = x3d_internal_document_boolean(conversion, node, "on");
    light.scope = (global != NULL ? global->value.boolean : !directional)
        ? SULFUR_SCENE_LIGHT_GLOBAL : SULFUR_SCENE_LIGHT_PARENT_SUBTREE;
    light.intensity = x3d_internal_document_number(conversion, node, "intensity", 1);
    light.profile.color_encoding = SULFUR_COLOR_LINEAR;
    light.profile.ambient_mode = SULFUR_LIGHT_AMBIENT_INDEPENDENT;
    light.profile.ambient = x3d_internal_document_number(conversion, node, "ambientIntensity", 0);
    if (four) {
        light.profile.physical_material_unit = directional ? SULFUR_LIGHT_INTENSITY_LUX : SULFUR_LIGHT_INTENSITY_CANDELA;
    }
    if (light.intensity < 0 || (!four && light.intensity > 1)) {
        return x3d_internal_invalid_field(conversion, node, "intensity", "Light intensity exceeds the document version's range");
    }
    if (light.profile.ambient < 0 || light.profile.ambient > 1) {
        return x3d_internal_invalid_field(conversion, node, "ambientIntensity", "Ambient intensity must be between zero and one");
    }
    light.shadow.requested = shadows != NULL && shadows->value.boolean;
    light.shadow.intensity = x3d_internal_document_number(conversion, node, "shadowIntensity", 1);
    light.shadow.update = SULFUR_SHADOW_WHEN_INVALIDATED;
    light.shadow.resolution = 256;
    light.shadow.depth_bias = .001f;
    if (light.shadow.intensity < 0 || light.shadow.intensity > 1) {
        return x3d_internal_invalid_field(conversion, node, "shadowIntensity", "Shadow intensity must be between zero and one");
    }
    if (directional || spot) {
        const sulfur_vec3f direction = x3d_internal_document_vector(conversion, node, "direction", light.direction);
        sulfur_vec3d normalized;
        if (sulfur_vec3d_normalize((sulfur_vec3d){direction.x,direction.y,direction.z}, &normalized) != SULFUR_STATUS_SUCCESS) {
            if (!conversion->composition->config->recover_malformed_assets) {
                return x3d_internal_invalid_field(conversion, node, "direction", "Light direction must be nonzero");
            }
            normalized = (sulfur_vec3d){0,0,-1};
            x3d_internal_conversion_warning(conversion,node,"direction", "Used the default direction for a zero-length light direction",
            SULFUR_X3D_DIAGNOSTIC_FIELD, true);
        }
        light.direction = (sulfur_vec3f){(float)normalized.x,(float)normalized.y,(float)normalized.z};
    }
    if (!directional) {
        const sulfur_x3d_field *location = sulfur_x3d_find_field(conversion->document, node->id, "location");
        if (location != NULL) {
            const double *xyz = location->value.numbers;
            light.position = (sulfur_vec3d){xyz[0],xyz[1],xyz[2]};
        }
        light.range = x3d_internal_document_number(conversion, node, "radius", 100);
        light.range_limited = true;
        light.attenuation_unit_meters = conversion->length_unit;
        light.profile.attenuation = SULFUR_LIGHT_POLYNOMIAL;
        light.profile.coefficients = x3d_internal_document_vector(conversion, node, "attenuation", (sulfur_vec3f){1,0,0});
        if (light.range < 0) {
            return x3d_internal_invalid_field(conversion, node, "radius", "Light radius must be nonnegative");
        }
        if (!sulfur_appearance_color_valid(light.profile.coefficients)) {
            return x3d_internal_invalid_field(conversion, node, "attenuation", "Attenuation coefficients must be nonnegative");
        }
    }
    if (spot) {
        const sulfur_x3d_field *beam = sulfur_x3d_find_field(conversion->document, node->id, "beamWidth");
        const sulfur_x3d_field *cutoff = sulfur_x3d_find_field(conversion->document, node->id, "cutOffAngle");
        const double half_pi = SULFUR_MATH_PI_F64 * .5;
        const double inner = beam != NULL ? beam->value.numbers[0] * conversion->angle_unit :
            SULFUR_MATH_PI_F64 * (four ? 3.0 / 16.0 : .25);
        const double outer = cutoff != NULL ? cutoff->value.numbers[0] * conversion->angle_unit : half_pi;
        if ((float)inner <= 0 || inner > (double)(float)half_pi) {
            return x3d_internal_invalid_field(conversion, node, "beamWidth", "Beam width must be greater than zero and at most pi/2 radians");
        }
        if ((float)outer <= 0 || outer > (double)(float)half_pi) {
            return x3d_internal_invalid_field(conversion, node, "cutOffAngle", "Cutoff angle must be greater than zero and at most pi/2 radians");
        }
        light.inner_cone = (float)fmin(inner, outer);
        light.outer_cone = (float)outer;
        light.profile.falloff = SULFUR_SPOT_LINEAR_ANGLE;
    }
    return sulfur_scene_add_light(conversion->model->scene, &light, out);
}

sulfur_status x3d_internal_update_route_light(sulfur_x3d_runtime *runtime,uint32_t index,
    const char *name,const double *value)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    const uint32_t light = node->binding->published.light;
    if (light == UINT32_MAX) return SULFUR_STATUS_SUCCESS;
    const sulfur_scene_light *old = &state->light;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (node->scope == 0 || !state->light_initialized) {
        status = sulfur_scene_instance_get_light(runtime->instance,runtime->mapping.light+light,&old);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    sulfur_scene_light changed = *old;
    const sulfur_vec3f vector = {(float)value[0],(float)value[1],(float)value[2]};
    if (strcmp(name,"color") == 0) changed.color = vector;
    else if (strcmp(name,"intensity") == 0) {
        if (!(value[0] >= 0 && value[0] <= 1)) return SULFUR_STATUS_INVALID_ARGUMENT;
        changed.intensity = (float)value[0];
    } else if (strcmp(name,"on") == 0) changed.enabled = value[0] != 0;
    else if (strcmp(name,"location") == 0) changed.position = (sulfur_vec3d){value[0],value[1],value[2]};
    else {
        status = sulfur_vec3f_normalize(vector,&changed.direction);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    if (runtime->mapped_model == NULL && node->scope == 0) {
        return sulfur_scene_instance_set_light(runtime->instance,light,&changed);
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    for (uint32_t occurrence = state->occurrence; occurrence != UINT32_MAX;
         occurrence = sulfur_scene_next_occurrence(asset,node->definition,occurrence)) {
        status = sulfur_scene_instance_set_occurrence_light(runtime->instance,occurrence,&changed);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    state->light = changed;
    state->light_initialized = true;
    return status;
}

#define _GNU_SOURCE
#include "x3d_internal.h"

struct region_event_target {
    sulfur_x3d_runtime *runtime;
    uint32_t index;
};

void x3d_internal_copy_sensor_text(char *destination,size_t capacity,const char *source)
{
    size_t length = source != NULL ? strnlen(source,capacity-1) : 0;
    while (length != 0 && ((unsigned char)source[length] & 0xc0) == 0x80) --length;
    if (length != 0) memcpy(destination,source,length);
    destination[length] = '\0';
}

enum x3d_sensor_kind x3d_internal_sensor_kind(const char *type)
{
    static const char *const names[] = {NULL,"TouchSensor","PlaneSensor","CylinderSensor","SphereSensor",
        "KeySensor","StringSensor","ProximitySensor","VisibilitySensor","TransformSensor","Collision",
        NULL,"LoadSensor"};
    for (unsigned i = 1; i < sizeof(names)/sizeof(names[0]); ++i) {
        if (names[i] != NULL && strcmp(type,names[i]) == 0) return (enum x3d_sensor_kind)i;
    }
    return SENSOR_NONE;
}

sulfur_status x3d_internal_prepare_sensor_config(struct conversion *conversion,const struct inline_instance *scope,
    const sulfur_x3d_node *node,struct x3d_route_node *record)
{
    const enum x3d_sensor_kind kind = x3d_internal_sensor_kind(node->type);
    struct x3d_sensor_config *config = calloc(1,sizeof(*config));
    if (config == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    record->sensor = config;
    *config = (struct x3d_sensor_config){.kind = kind,.target = UINT32_MAX,.axis = {0,0,0,1},
        .orientation = {0,0,0,1},.enabled = x3d_internal_document_boolean(conversion,node,"enabled"),
        .auto_offset = x3d_internal_document_boolean(conversion,node,"autoOffset"),
        .deletion_allowed = x3d_internal_document_boolean(conversion,node,"deletionAllowed"),
        .center = x3d_internal_transform_vector(conversion,node,"center",(sulfur_vec3d){0}),
        .size = x3d_internal_transform_vector(conversion,node,"size",(sulfur_vec3d){0})};
    const sulfur_x3d_field *description = sulfur_x3d_find_field(conversion->document,node->id,"description");
    if (description != NULL) x3d_internal_copy_sensor_text(config->description,sizeof(config->description),description->value.strings[0]);
    if (config->size.x < 0 || config->size.y < 0 || config->size.z < 0) {
        return x3d_internal_invalid_field(conversion,node,"size","Sensor size components must be nonnegative");
    }
    if (kind == SENSOR_PLANE) {
        config->offset = x3d_internal_transform_vector(conversion,node,"offset",(sulfur_vec3d){0});
        const sulfur_x3d_field *minimum = sulfur_x3d_find_field(conversion->document,node->id,"minPosition");
        const sulfur_x3d_field *maximum = sulfur_x3d_find_field(conversion->document,node->id,"maxPosition");
        if (minimum != NULL) config->minimum = (sulfur_vec2d){minimum->value.numbers[0],minimum->value.numbers[1]};
        config->maximum = maximum != NULL ? (sulfur_vec2d){maximum->value.numbers[0],maximum->value.numbers[1]} :
            (sulfur_vec2d){-1,-1};
    } else if (kind == SENSOR_CYLINDER) {
        config->disk_angle = x3d_internal_document_number(conversion,node,"diskAngle",.2617994f)*record->angle_unit;
        if (sulfur_x3d_find_field(conversion->document,node->id,"diskAngle") == NULL) config->disk_angle = .2617993877991494;
        config->minimum_angle = x3d_internal_document_number(conversion,node,"minAngle",0)*record->angle_unit;
        config->maximum_angle = x3d_internal_document_number(conversion,node,"maxAngle",-1)*record->angle_unit;
        config->angle = x3d_internal_document_number(conversion,node,"offset",0)*record->angle_unit;
        if (config->disk_angle < 0 || config->disk_angle > .5*acos(-1.0)+1e-7) {
            return x3d_internal_invalid_field(conversion,node,"diskAngle","Disk angle must be between zero and pi/2");
        }
    } else if (kind == SENSOR_TRANSFORM) {
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child); child != NULL;
            child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
            if (child->container_field == NULL || strcmp(child->container_field,"targetObject") != 0) continue;
            const uint32_t id = child->use != NULL ? child->use_target : child->id;
            const sulfur_x3d_node *target = sulfur_x3d_get_node(conversion->document,id);
            if (target != NULL && x3d_internal_token_in("Shape Group Transform Switch Collision LOD Billboard",target->type) &&
                id < scope->model->binding_count && scope->model->bindings[id].published.definition != UINT32_MAX) {
                config->target = scope->definitions[scope->model->bindings[id].published.definition];
            } else {
                x3d_internal_conversion_warning(conversion,child,"containerField", "TransformSensor target must reference a placed grouping or shape node",
                SULFUR_X3D_DIAGNOSTIC_REFERENCE, false);
            }
            break;
        }
    }
    if (kind == SENSOR_LOAD) {
        config->timeout = x3d_internal_document_number(conversion,node,"timeOut",0);
        if (config->timeout < 0) return x3d_internal_invalid_field(conversion,node,"timeOut","LoadSensor timeout must be nonnegative");
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child); child != NULL;
            child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
            if (strncmp(child->type,"Metadata",8) == 0) continue;
            if (child->container_field != NULL && strcmp(child->container_field,"watchList") != 0) continue;
            if (config->watch_count == sizeof(config->watch_nodes)/sizeof(config->watch_nodes[0])) {
                return x3d_internal_geometry_limit(conversion,node,"watchList","LoadSensor watch list exceeds the supported count");
            }
            config->watch_nodes[config->watch_count++] = child->use != NULL ? child->use_target : child->id;
        }
    }
    if (kind == SENSOR_PLANE || kind == SENSOR_CYLINDER) {
        return x3d_internal_transform_rotation(conversion,node,"axisRotation",&config->axis);
    }
    return kind == SENSOR_SPHERE ? x3d_internal_transform_rotation(conversion,node,"offset",&config->orientation) : SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_prepare_anchor_config(struct conversion *conversion,const sulfur_x3d_node *node,
    struct x3d_route_node *record)
{
    const sulfur_x3d_field *url = sulfur_x3d_find_field(conversion->document,node->id,"url");
    const sulfur_x3d_field *parameter = sulfur_x3d_find_field(conversion->document,node->id,"parameter");
    const sulfur_x3d_field *description = sulfur_x3d_find_field(conversion->document,node->id,"description");
    const char *source = x3d_document_url_source(conversion->document,node->id,"url",NULL);
    const size_t url_count = url != NULL ? url->count : 0, parameter_count = parameter != NULL ? parameter->count : 0;
    size_t bytes = sizeof(struct x3d_sensor_config)+(url_count+parameter_count)*sizeof(char *)+
        (source != NULL ? strlen(source)+1 : 0);
    for (size_t i = 0; i < url_count; ++i) bytes += strlen(url->value.strings[i])+1;
    for (size_t i = 0; i < parameter_count; ++i) bytes += strlen(parameter->value.strings[i])+1;
    struct x3d_sensor_config *config = calloc(1,bytes);
    if (config == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    record->sensor = config;
    *config = (struct x3d_sensor_config){.kind = SENSOR_ANCHOR,.target = UINT32_MAX,.axis = {0,0,0,1},
        .orientation = {0,0,0,1},.enabled = true,.anchor_url_count = url_count,.anchor_parameter_count = parameter_count};
    if (description != NULL) x3d_internal_copy_sensor_text(config->description,sizeof(config->description),description->value.strings[0]);
    const char **strings = (const char **)(config+1);
    char *text = (char *)(strings+url_count+parameter_count);
    for (size_t i = 0; i < url_count+parameter_count; ++i) {
        const char *value = i < url_count ? url->value.strings[i] : parameter->value.strings[i-url_count];
        const size_t length = strlen(value)+1;
        strings[i] = memcpy(text,value,length);
        text += length;
    }
    if (source != NULL) config->anchor_source = memcpy(text,source,strlen(source)+1);
    config->anchor_urls = strings;
    config->anchor_parameters = strings+url_count;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status sensor_emit(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,double timestamp,
    const struct x3d_event_value *value)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    if (sensor == NULL) return SULFUR_STATUS_SUCCESS;
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    const sulfur_x3d_field_definition *field = sulfur_x3d_find_field_definition(node->node_type,name,node->major);
    if (field == NULL) return sensor->config.kind == SENSOR_ANCHOR ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_x3d_sensor_information *info = &sensor->info;
    info->field = field->name;
    info->type = field->type;
    info->timestamp = timestamp;
    info->components = value->count;
    memcpy(info->value,value->scalar,sizeof(info->value));
    x3d_internal_copy_sensor_text(info->text,sizeof(info->text),value->text);
    ++info->outputs;
    sulfur_x3d_sensor_output *output = &runtime->recent[runtime->recent_count++ % X3D_SENSOR_OUTPUT_LIMIT];
    *output = (sulfur_x3d_sensor_output){.field = field->name,.sensor = sensor->index,.type = field->type,
        .timestamp = timestamp,.components = value->count};
    memcpy(output->value,value->scalar,sizeof(output->value));
    x3d_internal_copy_sensor_text(output->text,sizeof(output->text),value->text);
    return x3d_internal_emit_route_field(runtime,index,name,timestamp,value);
}

static sulfur_status sensor_number(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,double time,double value)
{
    return sensor_emit(runtime,index,field,time,&(const struct x3d_event_value){.count = 1,.scalar = {value}});
}

static sulfur_status sensor_vector(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,double time,sulfur_vec3d value)
{
    return sensor_emit(runtime,index,field,time,&(const struct x3d_event_value){.count = 3,.scalar = {value.x,value.y,value.z}});
}

static sulfur_status sensor_rotation(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,double time,sulfur_quatd value)
{
    sulfur_vec3d axis = {0,1,0};
    double angle = 0;
    if (sulfur_quatd_to_axis_angle(value,&axis,&angle) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    angle /= runtime->model->route_nodes[index].angle_unit;
    return sensor_emit(runtime,index,field,time,&(const struct x3d_event_value){.count = 4,.scalar = {axis.x,axis.y,axis.z,angle}});
}

static sulfur_status sensor_active(sulfur_x3d_runtime *runtime,uint32_t index,double time,bool active)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    if (sensor->info.active == active) return SULFUR_STATUS_SUCCESS;
    sensor->info.active = active;
    return sensor_number(runtime,index,"isActive",time,active);
}

static struct x3d_runtime_inline *watched_inline(const sulfur_x3d_runtime *runtime, uint32_t document_node)
{
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        if (node->kind == ROUTE_INLINE && node->document_node == document_node) return runtime->nodes[i].inline_state;
    }
    return NULL;
}

sulfur_status x3d_internal_advance_load_sensors(sulfur_x3d_runtime *runtime, double time)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t s = 0; status == SULFUR_STATUS_SUCCESS && s < runtime->interactive_count; ++s) {
        const uint32_t index = runtime->interactive_nodes[s];
        struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
        if (sensor == NULL || sensor->config.kind != SENSOR_LOAD || sensor->load_settled || !sensor->config.enabled) continue;
        if (sensor->load_began == 0) sensor->load_began = time == 0 ? -1 : time;
        uint32_t loaded = 0;
        bool waiting = false;
        const uint32_t total = sensor->config.watch_count;
        for (uint32_t w = 0; w < total; ++w) {
            const struct x3d_runtime_inline *inline_state = watched_inline(runtime, sensor->config.watch_nodes[w]);
            if (inline_state == NULL) {
                waiting = true;
                continue;
            }
            if (inline_state->loaded) ++loaded;
            else if (inline_state->load && (inline_state->pending || inline_state->job != NULL || inline_state->url_count != 0))
                waiting = true;
        }
        const bool done = total == 0 || (loaded == total && !waiting);
        const double began = sensor->load_began < 0 ? 0 : sensor->load_began;
        const bool timed_out = !done && sensor->config.timeout > 0 && time >= began + sensor->config.timeout;
        const double progress = total == 0 || done ? 1 : (double)loaded / (double)total;
        if (!done && !timed_out && !sensor->load_active) {
            status = sensor_number(runtime, index, "isActive", time, 1);
            sensor->load_active = true;
        }
        if (status == SULFUR_STATUS_SUCCESS && progress != sensor->load_progress) {
            status = sensor_number(runtime, index, "progress", time, progress);
            sensor->load_progress = progress;
        }
        if (status != SULFUR_STATUS_SUCCESS || (!done && !timed_out)) continue;
        if (done) {
            status = sensor_number(runtime, index, "isLoaded", time, 1);
            if (status == SULFUR_STATUS_SUCCESS) status = sensor_number(runtime, index, "loadTime", time, time);
        }
        if (status == SULFUR_STATUS_SUCCESS && sensor->load_active)
            status = sensor_number(runtime, index, "isActive", time, 0);
        if (status == SULFUR_STATUS_SUCCESS) sensor->load_settled = true;
    }
    return status;
}

sulfur_status x3d_internal_sensor_over(sulfur_x3d_runtime *runtime,uint32_t index,double time,bool over)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    if (sensor->info.over == over) return SULFUR_STATUS_SUCCESS;
    sensor->info.over = over;
    return sensor_number(runtime,index,"isOver",time,over);
}

bool x3d_internal_is_keyboard_sensor(enum x3d_sensor_kind kind)
{
    return kind == SENSOR_KEY || kind == SENSOR_STRING;
}

bool x3d_internal_is_pointing_sensor(enum x3d_sensor_kind kind)
{
    return (kind >= SENSOR_TOUCH && kind <= SENSOR_SPHERE) || kind == SENSOR_ANCHOR;
}

bool x3d_internal_is_region_sensor(enum x3d_sensor_kind kind)
{
    return kind >= SENSOR_PROXIMITY && kind <= SENSOR_TRANSFORM;
}

sulfur_status x3d_internal_clear_keyboard_sensor(sulfur_x3d_runtime *runtime,uint32_t index,double time)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    if (sensor->entered != NULL) sensor->entered[0] = '\0';
    sensor->entered_size = 0;
    const unsigned masks[] = {SULFUR_INPUT_MOD_SHIFT,SULFUR_INPUT_MOD_CONTROL,SULFUR_INPUT_MOD_ALT};
    const char *const names[] = {"shiftKey","controlKey","altKey"};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (sensor->config.kind == SENSOR_KEY) {
        for (unsigned i = 0; status == SULFUR_STATUS_SUCCESS && i < 3; ++i) {
            if (runtime->modifiers & masks[i]) status = sensor_number(runtime,index,names[i],time,0);
        }
    }
    memset(runtime->held,0,sizeof(runtime->held));
    runtime->modifiers = 0;
    if (status == SULFUR_STATUS_SUCCESS) status = sensor_active(runtime,index,time,false);
    return status;
}

sulfur_status x3d_internal_update_sensor_input(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,
    double time,const struct x3d_event_value *value)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    if (sensor == NULL) return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_sensor_config *config = &sensor->config;
    const double *v = value->scalar;
    const sulfur_vec3d vector = {v[0],v[1],v[2]};
    const double unit = runtime->model->route_nodes[index].angle_unit;
    if (strcmp(name,"targetObject") == 0) {
        if (value->count == 0) {
            config->target = UINT32_MAX;
        } else {
            const uint32_t target = value->nodes[0];
            const struct x3d_route_node *node = &runtime->model->route_nodes[index];
            if (!x3d_internal_definition_reference(runtime,target,node->scope)) return SULFUR_STATUS_INVALID_ARGUMENT;
            const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
            const sulfur_scene_node *definition = sulfur_scene_get_definition(asset->native_scene,target);
            if (definition->collision_proxy || !runtime->model->definition_refs[target-runtime->mapping.definition].transform_target) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            config->target = target;
        }
    } else if (strcmp(name,"enabled") == 0) {
        const bool enabled = v[0] != 0;
        if (config->kind == SENSOR_COLLISION) {
            const sulfur_status status = sulfur_scene_instance_set_collision_enabled(runtime->instance,
                runtime->model->route_nodes[index].definition,enabled);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        config->enabled = sensor->info.enabled = enabled;
        if (x3d_internal_is_keyboard_sensor(config->kind) && enabled) {
            if (runtime->keyboard != UINT32_MAX && runtime->keyboard != index) {
                const uint32_t previous = runtime->keyboard;
                struct x3d_runtime_sensor *other = runtime->nodes[previous].interactive;
                other->config.enabled = other->info.enabled = false;
                sulfur_status status = x3d_internal_clear_keyboard_sensor(runtime,previous,time);
                if (status == SULFUR_STATUS_SUCCESS) status = sensor_number(runtime,previous,"enabled",time,0);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
            runtime->keyboard = index;
        } else if (x3d_internal_is_keyboard_sensor(config->kind) && runtime->keyboard == index) {
            runtime->keyboard = UINT32_MAX;
            return x3d_internal_clear_keyboard_sensor(runtime,index,time);
        } else if (!enabled && x3d_internal_is_pointing_sensor(config->kind)) {
            sulfur_scene_drag_end(&sensor->drag);
            sulfur_status status = sensor_active(runtime,index,time,false);
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_sensor_over(runtime,index,time,false);
            return status;
        } else if (!enabled && !x3d_internal_is_region_sensor(config->kind)) {
            return sensor_active(runtime,index,time,false);
        }
    } else if (strcmp(name,"description") == 0) {
        if (value->text == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        x3d_internal_copy_sensor_text(sensor->info.description,sizeof(sensor->info.description),value->text);
    } else if (strcmp(name,"autoOffset") == 0) config->auto_offset = v[0] != 0;
    else if (strcmp(name,"deletionAllowed") == 0) config->deletion_allowed = v[0] != 0;
    else if (strcmp(name,"center") == 0) config->center = vector;
    else if (strcmp(name,"size") == 0) {
        if (v[0] < 0 || v[1] < 0 || v[2] < 0) return SULFUR_STATUS_INVALID_RANGE;
        config->size = vector;
    } else if (strcmp(name,"minPosition") == 0) config->minimum = (sulfur_vec2d){v[0],v[1]};
    else if (strcmp(name,"maxPosition") == 0) config->maximum = (sulfur_vec2d){v[0],v[1]};
    else if (strcmp(name,"minAngle") == 0) config->minimum_angle = v[0]*unit;
    else if (strcmp(name,"maxAngle") == 0) config->maximum_angle = v[0]*unit;
    else if (strcmp(name,"diskAngle") == 0) {
        if (v[0]*unit < 0 || v[0]*unit > .5*acos(-1.0)+1e-7) return SULFUR_STATUS_INVALID_RANGE;
        config->disk_angle = v[0]*unit;
    } else if (strcmp(name,"offset") == 0 && config->kind == SENSOR_PLANE) config->offset = vector;
    else if (strcmp(name,"offset") == 0 && config->kind == SENSOR_CYLINDER) config->angle = v[0]*unit;
    else {
        sulfur_quatd *rotation = strcmp(name,"axisRotation") == 0 ? &config->axis : &config->orientation;
        if (v[3] == 0) *rotation = (sulfur_quatd){0,0,0,1};
        else return sulfur_quatd_from_axis_angle(vector,v[3]*unit,rotation);
    }
    return SULFUR_STATUS_SUCCESS;
}

uint32_t sulfur_x3d_runtime_sensor_count(const sulfur_x3d_runtime *runtime)
{
    return runtime == NULL ? 0 : runtime->interactive_count;
}

const sulfur_x3d_sensor_information *sulfur_x3d_runtime_sensor(const sulfur_x3d_runtime *runtime,uint32_t index)
{
    return index < sulfur_x3d_runtime_sensor_count(runtime) ?
        &runtime->nodes[runtime->interactive_nodes[index]].interactive->info : NULL;
}

const sulfur_x3d_sensor_output *sulfur_x3d_runtime_sensor_output(const sulfur_x3d_runtime *runtime,uint32_t newest_offset)
{
    if (runtime == NULL || newest_offset >= X3D_SENSOR_OUTPUT_LIMIT || newest_offset >= runtime->recent_count) return NULL;
    return &runtime->recent[(runtime->recent_count-1-newest_offset) % X3D_SENSOR_OUTPUT_LIMIT];
}

bool sulfur_x3d_runtime_has_pointer_sensors(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL) return false;
    if (runtime->has_pointer) return true;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        if (sulfur_x3d_runtime_has_pointer_sensors(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted)) return true;
    }
    return false;
}

static sulfur_x3d_runtime *keyboard_owner(sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL) return NULL;
    if (runtime->keyboard != UINT32_MAX &&
        runtime->nodes[runtime->keyboard].interactive->count != 0) return runtime;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *owner = keyboard_owner(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted);
        if (owner != NULL) return owner;
    }
    return NULL;
}

bool sulfur_x3d_runtime_has_text_sensor(const sulfur_x3d_runtime *runtime)
{
    const sulfur_x3d_runtime *owner = keyboard_owner((sulfur_x3d_runtime *)runtime);
    return owner != NULL && owner->nodes[owner->keyboard].interactive->config.kind == SENSOR_STRING;
}

sulfur_status x3d_internal_evaluated_sensor_camera(sulfur_x3d_runtime *runtime,double time,float aspect,
    sulfur_scene_camera_pose *pose)
{
    const uint32_t viewpoint = x3d_internal_runtime_viewpoint(runtime);
    sulfur_status status = sulfur_scene_instance_camera_pose(runtime->instance,viewpoint,aspect,pose);
    const uint64_t revision = sulfur_scene_instance_revision(runtime->instance);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_evaluate_camera_at(runtime->instance,pose,time);
    if (status == SULFUR_STATUS_SUCCESS && revision != sulfur_scene_instance_revision(runtime->instance)) {
        status = sulfur_scene_instance_camera_pose(runtime->instance,viewpoint,aspect,pose);
    }
    return status;
}

sulfur_status x3d_internal_interactive_finish(sulfur_x3d_runtime *runtime,double time,sulfur_status status)
{
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_dispatch_routes(runtime);
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_advance_motion_frames(runtime,time);
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_dispatch_routes(runtime);
    return x3d_internal_settle_regions(runtime,time,time,status);
}

static bool occurrence_visible(const sulfur_x3d_runtime *runtime,uint32_t occurrence)
{
    bool visible;
    return sulfur_scene_instance_get_visible(runtime->instance,occurrence,&visible) == SULFUR_STATUS_SUCCESS && visible;
}

static uint32_t sensor_group(const sulfur_x3d_runtime *runtime,const struct x3d_runtime_sensor *sensor,uint32_t occurrence)
{
    return sensor->config.kind == SENSOR_ANCHOR ? occurrence : sulfur_scene_instance_parent(runtime->instance,occurrence);
}

static uint32_t pointing_in_group(const sulfur_x3d_runtime *runtime,const struct x3d_runtime_sensor *sensor,uint32_t group)
{
    for (uint32_t o = sensor->first; o < sensor->first+sensor->count; ++o) {
        const uint32_t occurrence = runtime->sensor_occurrences[o].occurrence;
        if (sensor_group(runtime,sensor,occurrence) == group && occurrence_visible(runtime,occurrence)) {
            return occurrence;
        }
    }
    return UINT32_MAX;
}

static sulfur_status touch_hit(sulfur_x3d_runtime *runtime,uint32_t index,uint32_t occurrence,double time,
    const sulfur_scene_pick_hit *hit)
{
    sulfur_vec3d point, normal;
    if (sulfur_scene_instance_local_hit(runtime->instance,occurrence,hit,&point,&normal) != SULFUR_STATUS_SUCCESS)
        return SULFUR_STATUS_SUCCESS;
    sulfur_status status = sensor_vector(runtime,index,"hitPoint_changed",time,point);
    if (status == SULFUR_STATUS_SUCCESS) status = sensor_vector(runtime,index,"hitNormal_changed",time,normal);
    if (status == SULFUR_STATUS_SUCCESS && hit->has_texcoord) {
        status = sensor_emit(runtime,index,"hitTexCoord_changed",time,
            &(const struct x3d_event_value){.count = 2,.scalar = {hit->texcoord.x,hit->texcoord.y}});
    }
    return status;
}

static sulfur_status begin_pointing(sulfur_x3d_runtime *runtime,uint32_t index,uint32_t occurrence,double time,
    sulfur_rayd ray,const sulfur_scene_pick_hit *hit)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    const struct x3d_sensor_config *config = &sensor->config;
    if (config->kind != SENSOR_TOUCH && config->kind != SENSOR_ANCHOR) {
        sulfur_mat4d world;
        if (sulfur_scene_instance_get_world_f64(runtime->instance,occurrence,&world,NULL) != SULFUR_STATUS_SUCCESS)
            return SULFUR_STATUS_SUCCESS;
        const sulfur_scene_drag_mode mode = config->kind == SENSOR_PLANE ? SULFUR_SCENE_DRAG_PLANE :
            config->kind == SENSOR_CYLINDER ? SULFUR_SCENE_DRAG_CYLINDER : SULFUR_SCENE_DRAG_SPHERE;
        const sulfur_status status = sulfur_scene_drag_begin_oriented(&sensor->drag,mode,world,config->axis,ray,
            hit->position,config->disk_angle);
        if (status == SULFUR_STATUS_INVALID_ARGUMENT || status == SULFUR_STATUS_INVALID_RANGE)
            return SULFUR_STATUS_SUCCESS;
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sensor->drag_axis = config->axis;
        sensor->translation = config->offset;
        sensor->angle = config->angle;
        sensor->rotation = config->orientation;
    }
    sensor->selected = occurrence;
    sensor->info.occurrence = occurrence;
    return sensor_active(runtime,index,time,true);
}

static sulfur_status move_pointing(sulfur_x3d_runtime *runtime,uint32_t index,double time,sulfur_rayd ray)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    const struct x3d_sensor_config *config = &sensor->config;
    const sulfur_scene_drag_constraints constraints = {.offset = config->offset,.minimum = config->minimum,
        .maximum = config->maximum,.angle = config->angle,.minimum_angle = config->minimum_angle,
        .maximum_angle = config->maximum_angle,.orientation = config->orientation};
    sulfur_scene_drag_result result;
    if (!sulfur_scene_drag_move_constrained(&sensor->drag,ray,sensor->drag_axis,&constraints,&result))
        return SULFUR_STATUS_SUCCESS;
    const sulfur_status status = sensor_vector(runtime,index,"trackPoint_changed",time,result.track);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (config->kind == SENSOR_PLANE) {
        sensor->translation = result.translation;
        return sensor_vector(runtime,index,"translation_changed",time,sensor->translation);
    }
    if (config->kind == SENSOR_CYLINDER) {
        sensor->angle = result.angle;
        const double angle = result.angle/runtime->model->route_nodes[index].angle_unit;
        return sensor_emit(runtime,index,"rotation_changed",time,
            &(const struct x3d_event_value){.count = 4,.scalar = {result.axis.x,result.axis.y,result.axis.z,angle}});
    }
    sensor->rotation = result.rotation;
    return sensor_rotation(runtime,index,"rotation_changed",time,sensor->rotation);
}

sulfur_status x3d_internal_end_pointing(sulfur_x3d_runtime *runtime,uint32_t index,double time,bool release)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    struct x3d_sensor_config *config = &sensor->config;
    sulfur_scene_drag_end(&sensor->drag);
    sensor->selected = UINT32_MAX;
    sulfur_status status = sensor_active(runtime,index,time,false);
    if (status != SULFUR_STATUS_SUCCESS || !release) return status;
    if (config->kind == SENSOR_ANCHOR) {
        if (sensor->info.over)
            runtime->root->pending_anchor = (struct x3d_pending_anchor){.runtime = runtime,.node = index,.timestamp = time,
                .pending = true};
        return SULFUR_STATUS_SUCCESS;
    }
    if (config->kind == SENSOR_TOUCH) {
        return sensor->info.over ? sensor_number(runtime,index,"touchTime",time,time) : SULFUR_STATUS_SUCCESS;
    }
    if (!config->auto_offset) return status;
    if (config->kind == SENSOR_PLANE) {
        config->offset = sensor->translation;
        return sensor_vector(runtime,index,"offset",time,config->offset);
    }
    if (config->kind == SENSOR_CYLINDER) {
        config->angle = sensor->angle;
        return sensor_number(runtime,index,"offset",time,config->angle/runtime->model->route_nodes[index].angle_unit);
    }
    config->orientation = sensor->rotation;
    return sensor_rotation(runtime,index,"offset",time,config->orientation);
}

static sulfur_status deform_pick(const sulfur_scene_instance *instance,uint32_t occurrence,sulfur_vec3f *positions,
    sulfur_vec3f *normals,uint32_t count,void *user)
{
    (void)user;
    return sulfur_scene_deform_cpu(instance,occurrence,positions,normals,NULL,count);
}

static bool has_pointing_group(const sulfur_x3d_runtime *runtime,uint32_t group)
{
    for (uint32_t i = 0; i < runtime->interactive_count; ++i) {
        const struct x3d_runtime_sensor *sensor = runtime->nodes[runtime->interactive_nodes[i]].interactive;
        if (x3d_internal_is_pointing_sensor(sensor->config.kind) && sensor->config.enabled &&
            pointing_in_group(runtime,sensor,group) != UINT32_MAX) return true;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL && has_pointing_group(mounted,group)) return true;
    }
    return false;
}

static sulfur_status update_pointing(sulfur_x3d_runtime *runtime,double time,sulfur_x3d_pointer_phase phase,
    sulfur_rayd ray,const sulfur_scene_pick_hit *hit,bool scoped,uint32_t group,bool *captured)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const bool press = phase == SULFUR_X3D_POINTER_PRESS && !runtime->root->pointer_down;
    const bool release = phase == SULFUR_X3D_POINTER_RELEASE && runtime->root->pointer_down;
    for (uint32_t i = 0; i < runtime->interactive_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t index = runtime->interactive_nodes[i];
        struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
        if (!x3d_internal_is_pointing_sensor(sensor->config.kind) || !sensor->config.enabled) continue;
        const uint32_t occurrence = sensor->info.active ? sensor->selected :
            scoped ? pointing_in_group(runtime,sensor,group) : UINT32_MAX;
        const bool live = occurrence != UINT32_MAX && occurrence_visible(runtime,occurrence);
        const bool over = live && hit != NULL && sulfur_scene_instance_within(runtime->instance,hit->occurrence,
            sensor_group(runtime,sensor,occurrence));
        if (over) sensor->info.occurrence = occurrence;
        status = x3d_internal_sensor_over(runtime,index,time,over);
        if (status == SULFUR_STATUS_SUCCESS && over && sensor->config.kind == SENSOR_TOUCH) {
            status = touch_hit(runtime,index,occurrence,time,hit);
        }
        if (status != SULFUR_STATUS_SUCCESS) break;
        if (sensor->info.active) {
            if (!live || release) status = x3d_internal_end_pointing(runtime,index,time,release && live);
            else if (phase == SULFUR_X3D_POINTER_MOVE) status = move_pointing(runtime,index,time,ray);
            *captured |= sensor->info.active;
        } else if (press && over) {
            status = begin_pointing(runtime,index,occurrence,time,ray,hit);
            *captured |= sensor->info.active;
        }
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = update_pointing(mounted,time,phase,ray,hit,scoped,group,captured);
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_pointer(sulfur_x3d_runtime *runtime,double time,sulfur_scene_viewport viewport,
    sulfur_vec2d position,sulfur_x3d_pointer_phase phase,bool *captured)
{
    if (runtime == NULL || captured == NULL || (unsigned)phase > SULFUR_X3D_POINTER_LEAVE ||
        !(viewport.width > 0 && viewport.height > 0)) return SULFUR_STATUS_INVALID_ARGUMENT;
    *captured = false;
    if (!sulfur_x3d_runtime_has_pointer_sensors(runtime)) return SULFUR_STATUS_SUCCESS;
    const float aspect = (float)(viewport.width/viewport.height);
    sulfur_status status = sulfur_x3d_runtime_step(runtime,time,aspect);
    if (status == SULFUR_STATUS_SUCCESS && !runtime->initialized) return status;
    if (status == SULFUR_STATUS_SUCCESS) time = runtime->time;
    sulfur_scene_camera_pose pose;
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_evaluated_sensor_camera(runtime,time,aspect,&pose);
    sulfur_rayd ray;
    sulfur_scene_pick_hit hit;
    bool found;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_pick_viewport(runtime->instance,&pose,viewport,
        position,phase != SULFUR_X3D_POINTER_LEAVE,runtime->pick_deformation ? deform_pick : NULL,NULL,&ray,&hit,&found);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    uint32_t group = UINT32_MAX;
    bool scoped = false;
    if (found && !runtime->pointer_down) {
        group = sulfur_scene_instance_parent(runtime->instance,hit.occurrence);
        for (;;) {
            scoped = has_pointing_group(runtime,group);
            if (scoped || group == UINT32_MAX) break;
            group = sulfur_scene_instance_parent(runtime->instance,group);
        }
    }
    status = update_pointing(runtime,time,phase,ray,found ? &hit : NULL,scoped,group,captured);
    if (phase == SULFUR_X3D_POINTER_PRESS) runtime->pointer_down |= *captured;
    if (phase == SULFUR_X3D_POINTER_RELEASE) runtime->pointer_down = false;
    return x3d_internal_interactive_finish(runtime,time,status);
}

static sulfur_status key_sensor_input(sulfur_x3d_runtime *runtime,uint32_t index,double time,
    const sulfur_input_event *event,sulfur_x3d_key_action action)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const unsigned masks[] = {SULFUR_INPUT_MOD_SHIFT,SULFUR_INPUT_MOD_CONTROL,SULFUR_INPUT_MOD_ALT};
    const char *const names[] = {"shiftKey","controlKey","altKey"};
    for (unsigned i = 0; status == SULFUR_STATUS_SUCCESS && i < 3; ++i) {
        if ((event->modifiers ^ runtime->modifiers) & masks[i]) {
            status = sensor_number(runtime,index,names[i],time,(event->modifiers & masks[i]) != 0);
        }
    }
    runtime->modifiers = event->modifiers;
    if (status != SULFUR_STATUS_SUCCESS || event->kind == SULFUR_INPUT_MODIFIERS_CHANGED) return status;
    const bool release = event->kind == SULFUR_INPUT_KEY_RELEASED;
    const bool press = event->kind == SULFUR_INPUT_KEY_PRESSED;
    const bool committed = event->kind == SULFUR_INPUT_TEXT_COMMITTED;
    char text[5];
    bool held;
    const bool character = sulfur_input_key_text_event(runtime->held,sizeof(runtime->held)/sizeof(*runtime->held),
        event,text,&held);
    if (press) status = sensor_active(runtime,index,time,true);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (action > SULFUR_X3D_KEY_CHARACTER && action <= SULFUR_X3D_KEY_RIGHT && !committed) {
        status = sensor_number(runtime,index,release ? "actionKeyRelease" : "actionKeyPress",time,(double)action);
    } else if (character) {
        status = sensor_emit(runtime,index,release ? "keyRelease" : "keyPress",time,
            &(const struct x3d_event_value){.text = text});
    }
    if (release && status == SULFUR_STATUS_SUCCESS) status = sensor_active(runtime,index,time,held);
    return status;
}

static sulfur_status string_sensor_input(sulfur_x3d_runtime *runtime,uint32_t index,double time,
    const sulfur_input_event *event,sulfur_x3d_key_action action)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    const bool key = event->kind == SULFUR_INPUT_KEY_PRESSED || event->kind == SULFUR_INPUT_KEY_REPEATED;
    if (key && action == SULFUR_X3D_KEY_ESCAPE) return x3d_internal_clear_keyboard_sensor(runtime,index,time);
    if (key && action == SULFUR_X3D_KEY_ENTER) {
        sulfur_status status = sensor_emit(runtime,index,"finalText",time,
            &(const struct x3d_event_value){.text = sensor->entered});
        if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_clear_keyboard_sensor(runtime,index,time);
        return status;
    }
    const bool commit = event->kind == SULFUR_INPUT_TEXT_COMMITTED;
    const size_t remove = !sensor->config.deletion_allowed ? 0 :
        key && action == SULFUR_X3D_KEY_BACKSPACE ? 1 : commit ? event->delete_before : 0;
    const char *insert = commit && action != SULFUR_X3D_KEY_BACKSPACE ? event->text : NULL;
    bool changed;
    sulfur_status status = sulfur_input_edit_text(sensor->entered,X3D_SENSOR_TEXT_LIMIT+1U,
        &sensor->entered_size,remove,insert,&changed);
    if (status != SULFUR_STATUS_SUCCESS || !changed) return status;
    status = sensor_active(runtime,index,time,true);
    if (status == SULFUR_STATUS_SUCCESS) status = sensor_emit(runtime,index,"enteredText",time,
        &(const struct x3d_event_value){.text = sensor->entered});
    return status;
}

sulfur_status sulfur_x3d_runtime_key_input(sulfur_x3d_runtime *runtime,double time,const sulfur_input_event *event,
    sulfur_x3d_key_action action,bool *consumed)
{
    if (runtime == NULL || event == NULL || consumed == NULL || (unsigned)action > SULFUR_X3D_KEY_ESCAPE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *consumed = false;
    if (keyboard_owner(runtime) == NULL) return SULFUR_STATUS_SUCCESS;
    if (event->kind != SULFUR_INPUT_KEY_PRESSED && event->kind != SULFUR_INPUT_KEY_RELEASED &&
        event->kind != SULFUR_INPUT_KEY_REPEATED && event->kind != SULFUR_INPUT_TEXT_COMMITTED &&
        event->kind != SULFUR_INPUT_MODIFIERS_CHANGED) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = sulfur_x3d_runtime_step(runtime,time,runtime->aspect > 0 ? runtime->aspect : 1);
    sulfur_x3d_runtime *owner = keyboard_owner(runtime);
    if (status != SULFUR_STATUS_SUCCESS || owner == NULL || !runtime->initialized) return status;
    time = runtime->time;
    const uint32_t index = owner->keyboard;
    const bool string = owner->nodes[index].interactive->config.kind == SENSOR_STRING;
    *consumed = true;
    status = string ? string_sensor_input(owner,index,time,event,action) :
        key_sensor_input(owner,index,time,event,action);
    return x3d_internal_interactive_finish(runtime,time,status);
}

static sulfur_status cancel_runtime_input(sulfur_x3d_runtime *runtime,double time)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->interactive_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t index = runtime->interactive_nodes[i];
        struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
        if (!x3d_internal_is_pointing_sensor(sensor->config.kind)) continue;
        if (sensor->info.active) status = x3d_internal_end_pointing(runtime,index,time,false);
        if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_sensor_over(runtime,index,time,false);
    }
    if (status == SULFUR_STATUS_SUCCESS && runtime->keyboard != UINT32_MAX) {
        status = x3d_internal_clear_keyboard_sensor(runtime,runtime->keyboard,time);
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = cancel_runtime_input(mounted,time);
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_cancel_input(sulfur_x3d_runtime *runtime,double time)
{
    if (runtime == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (!sulfur_x3d_runtime_has_pointer_sensors(runtime) && keyboard_owner(runtime) == NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = sulfur_x3d_runtime_step(runtime,time,runtime->aspect > 0 ? runtime->aspect : 1);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    runtime->pointer_down = false;
    if (!runtime->initialized) return SULFUR_STATUS_SUCCESS;
    time = runtime->time;
    return x3d_internal_interactive_finish(runtime,time,cancel_runtime_input(runtime,time));
}

static sulfur_status collide_runtime(sulfur_x3d_runtime *runtime,double time,uint32_t hit)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->interactive_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t index = runtime->interactive_nodes[i];
        struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
        if (sensor->config.kind != SENSOR_COLLISION || !sensor->config.enabled) continue;
        uint32_t occurrence = UINT32_MAX;
        for (uint32_t o = sensor->first; hit != UINT32_MAX && o < sensor->first+sensor->count; ++o) {
            const uint32_t candidate = runtime->sensor_occurrences[o].occurrence;
            if (sulfur_scene_instance_within(runtime->instance,hit,candidate)) {
                occurrence = candidate;
                break;
            }
        }
        const bool active = occurrence != UINT32_MAX;
        const bool entered = active && (!sensor->info.active || occurrence != sensor->info.occurrence);
        if (active) sensor->info.occurrence = occurrence;
        status = sensor_active(runtime,index,time,active);
        if (status == SULFUR_STATUS_SUCCESS && entered) status = sensor_number(runtime,index,"collideTime",time,time);
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = collide_runtime(mounted,time,hit);
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_collision(sulfur_x3d_runtime *runtime,double time,uint32_t hit)
{
    if (runtime == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_status status = sulfur_x3d_runtime_step(runtime,time,runtime->aspect > 0 ? runtime->aspect : 1);
    if (status == SULFUR_STATUS_SUCCESS && !runtime->initialized) return status;
    if (status == SULFUR_STATUS_SUCCESS) time = runtime->time;
    if (status == SULFUR_STATUS_SUCCESS) status = collide_runtime(runtime,time,hit);
    return x3d_internal_interactive_finish(runtime,time,status);
}

static int compare_region_events(const void *a,const void *b)
{
    const struct x3d_region_event *left = a, *right = b;
    if (left->time != right->time) return left->time < right->time ? -1 : 1;
    return left->order < right->order ? -1 : left->order > right->order ? 1 : 0;
}

static bool sample_region(sulfur_x3d_runtime *runtime,const struct x3d_sensor_config *config,
    struct x3d_sensor_occurrence *state,const sulfur_scene_camera_pose *camera,bool interpolate,
    sulfur_scene_region_span *span)
{
    const uint32_t occurrence = state->occurrence;
    *span = (sulfur_scene_region_span){.occurrence = occurrence};
    const bool sampled = state->region.sampled;
    state->region.sampled = false;
    sulfur_mat4d world;
    if (!config->enabled || !occurrence_visible(runtime,occurrence) ||
        !(config->size.x > 0 && config->size.y > 0 && config->size.z > 0) ||
        sulfur_scene_instance_get_world_f64(runtime->instance,occurrence,&world,NULL) != SULFUR_STATUS_SUCCESS) return false;
    if (config->kind == SENSOR_VISIBILITY) {
        if (!sulfur_scene_region_visible(config->center,config->size,world,camera,runtime->root->aspect)) return false;
        span->enter = span->exit = 1;
        return true;
    }
    sulfur_mat4d tracked;
    const sulfur_vec3d *pivot = NULL;
    if (config->kind == SENSOR_TRANSFORM) {
        const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
        uint32_t target = sulfur_scene_next_occurrence(asset,config->target,UINT32_MAX);
        if (target == UINT32_MAX) return false;
        const uint32_t group = sulfur_scene_instance_parent(runtime->instance,occurrence);
        for (uint32_t o = target; o != UINT32_MAX; o = sulfur_scene_next_occurrence(asset,config->target,o)) {
            if (sulfur_scene_instance_within(runtime->instance,o,group)) {
                target = o;
                break;
            }
        }
        if (sulfur_scene_instance_get_world_f64(runtime->instance,target,&tracked,NULL) != SULFUR_STATUS_SUCCESS) return false;
    } else {
        if (sulfur_quatd_to_mat4(camera->orientation,&tracked) != SULFUR_STATUS_SUCCESS) return false;
        tracked.m[3] = camera->origin.x;
        tracked.m[7] = camera->origin.y;
        tracked.m[11] = camera->origin.z;
        pivot = &camera->pivot;
    }
    state->region.sampled = sampled;
    return sulfur_scene_region_track(config->center,config->size,world,tracked,pivot,interpolate,&state->region,span);
}

static void queue_region_event(uint32_t occurrence,double time,
    sulfur_scene_region_change change,sulfur_scene_region_pose pose,void *user)
{
    const struct region_event_target *target = user;
    sulfur_x3d_runtime *runtime = target->runtime;
    const uint32_t order = runtime->region_event_count++;
    runtime->region_events[order] = (struct x3d_region_event){.index = target->index,.occurrence = occurrence,
        .order = order,.time = time,.change = change,.pose = pose};
}

static void collect_region_events(sulfur_x3d_runtime *runtime,uint32_t index,double previous,double now,
    const sulfur_scene_camera_pose *camera)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    sulfur_scene_region_span *spans = runtime->region_spans;
    uint32_t count = 0;
    for (uint32_t j = sensor->first; j < sensor->first+sensor->count; ++j) {
        if (sample_region(runtime,&sensor->config,&runtime->sensor_occurrences[j],camera,now > previous,&spans[count])) ++count;
    }
    const sulfur_scene_region_pose old = {sensor->position,sensor->pivot,sensor->orientation};
    struct region_event_target target = {runtime,index};
    sulfur_scene_region_transitions(spans,count,previous,now,sensor->info.active,sensor->info.occurrence,
        old,sensor->config.kind != SENSOR_VISIBILITY,queue_region_event,&target);
}

static sulfur_status emit_region_pose(sulfur_x3d_runtime *runtime,const struct x3d_region_event *event,
    bool force)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[event->index].interactive;
    if (!sensor->config.enabled || sensor->config.kind == SENSOR_VISIBILITY) return SULFUR_STATUS_SUCCESS;
    const sulfur_scene_region_pose *pose = &event->pose;
    force |= sensor->info.occurrence != event->occurrence;
    const sulfur_vec3d dp = sulfur_vec3d_sub(pose->position,sensor->position);
    const sulfur_vec3d dc = sulfur_vec3d_sub(pose->pivot,sensor->pivot);
    const sulfur_quatd a = pose->orientation, b = sensor->orientation;
    const double similarity = fabs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (force || sulfur_vec3d_dot(dp,dp) > 1e-20) {
        status = sensor_vector(runtime,event->index,"position_changed",event->time,pose->position);
    }
    if (status == SULFUR_STATUS_SUCCESS && (force || similarity < 1-1e-12)) {
        status = sensor_rotation(runtime,event->index,"orientation_changed",event->time,pose->orientation);
    }
    if (status == SULFUR_STATUS_SUCCESS && sensor->config.kind == SENSOR_PROXIMITY &&
        (force || sulfur_vec3d_dot(dc,dc) > 1e-20)) {
        const sulfur_scene_navigation nav = sulfur_scene_instance_navigation(runtime->instance,x3d_internal_runtime_viewpoint(runtime));
        if (sulfur_scene_navigation_allows(&nav,SULFUR_SCENE_NAV_LOOKAT)) {
            status = sensor_vector(runtime,event->index,"centerOfRotation_changed",event->time,pose->pivot);
        }
    }
    sensor->position = pose->position;
    sensor->orientation = pose->orientation;
    sensor->pivot = pose->pivot;
    return status;
}

static sulfur_status evaluate_regions(sulfur_x3d_runtime *runtime,double previous,double now)
{
    if (!runtime->has_environment) return SULFUR_STATUS_SUCCESS;
    sulfur_scene_camera_pose camera;
    sulfur_status status = x3d_internal_evaluated_sensor_camera(runtime,now,runtime->root->aspect,&camera);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    runtime->region_event_count = 0;
    for (uint32_t i = 0; i < runtime->interactive_count; ++i) {
        const uint32_t index = runtime->interactive_nodes[i];
        if (x3d_internal_is_region_sensor(runtime->nodes[index].interactive->config.kind)) {
            collect_region_events(runtime,index,previous,now,&camera);
        }
    }
    if (runtime->region_event_count > 1) {
        qsort(runtime->region_events,runtime->region_event_count,sizeof(*runtime->region_events),compare_region_events);
    }
    for (uint32_t i = 0; i < runtime->region_event_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_region_event *event = &runtime->region_events[i];
        const uint32_t index = event->index;
        struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
        if (i == 0 || event->time != runtime->region_events[i-1].time) {
            status = x3d_internal_advance_runtime_timers(runtime,event->time);
        }
        if (status != SULFUR_STATUS_SUCCESS) break;
        if (event->change == SULFUR_SCENE_REGION_ENTER) {
            status = sensor_active(runtime,index,event->time,true);
            if (status == SULFUR_STATUS_SUCCESS) status = sensor_number(runtime,index,"enterTime",event->time,event->time);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = emit_region_pose(runtime,event,event->change != SULFUR_SCENE_REGION_MOVE);
        sensor->info.occurrence = event->occurrence;
        if (status == SULFUR_STATUS_SUCCESS && event->change == SULFUR_SCENE_REGION_EXIT) {
            status = sensor_active(runtime,index,event->time,false);
            if (status == SULFUR_STATUS_SUCCESS) status = sensor_number(runtime,index,"exitTime",event->time,event->time);
        }
        if (status == SULFUR_STATUS_SUCCESS && (i+1 == runtime->region_event_count ||
            event->time != runtime->region_events[i+1].time)) status = x3d_internal_dispatch_routes(runtime);
    }
    return status;
}

static sulfur_status evaluate_runtime_regions(sulfur_x3d_runtime *runtime,double previous,double time,bool *changed)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (runtime->has_environment) {
        status = evaluate_regions(runtime,previous,time);
        *changed |= runtime->region_event_count != 0;
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = evaluate_runtime_regions(mounted,previous,time,changed);
    }
    return status;
}

static bool has_pointer_capture(const sulfur_x3d_runtime *runtime)
{
    for (uint32_t i = 0; i < runtime->interactive_count; ++i) {
        const struct x3d_runtime_sensor *sensor = runtime->nodes[runtime->interactive_nodes[i]].interactive;
        if (sensor->info.active && x3d_internal_is_pointing_sensor(sensor->config.kind)) return true;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL && has_pointer_capture(mounted)) return true;
    }
    return false;
}

sulfur_status x3d_internal_settle_regions(sulfur_x3d_runtime *runtime,double previous,double time,sulfur_status status)
{
    for (unsigned pass = 0; pass < 8 && status == SULFUR_STATUS_SUCCESS; ++pass) {
        const bool topology_changed = runtime->structure_revision != sulfur_scene_instance_structure_revision(runtime->instance);
        status = x3d_internal_refresh_runtime_tree(runtime,time);
        if (status == SULFUR_STATUS_SUCCESS && topology_changed) status = x3d_internal_refresh_import_routes(runtime);
        if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_dispatch_routes(runtime);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_update_at(runtime->instance,time);
        if (status != SULFUR_STATUS_SUCCESS) break;
        if (runtime->structure_revision != sulfur_scene_instance_structure_revision(runtime->instance)) continue;
        bool changed = false;
        status = evaluate_runtime_regions(runtime,previous,time,&changed);
        if (!changed) break;
        previous = time;
    }
    if (status == SULFUR_STATUS_SUCCESS && !sulfur_scene_instance_is_evaluated(runtime->instance)) {
        status = sulfur_scene_instance_update_at(runtime->instance,time);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        runtime->structure_revision != sulfur_scene_instance_structure_revision(runtime->instance)) {
        status = SULFUR_STATUS_INVALID_RANGE;
    }
    if (runtime->pointer_down && !has_pointer_capture(runtime)) runtime->pointer_down = false;
    return status;
}

bool sulfur_x3d_runtime_take_anchor(sulfur_x3d_runtime *runtime,sulfur_x3d_anchor_activation *activation)
{
    if (runtime == NULL || activation == NULL || !runtime->root->pending_anchor.pending) return false;
    const struct x3d_pending_anchor pending = runtime->root->pending_anchor;
    runtime->root->pending_anchor.pending = false;
    const struct x3d_route_node *node = &pending.runtime->model->route_nodes[pending.node];
    const struct x3d_sensor_config *config = node->sensor;
    *activation = (sulfur_x3d_anchor_activation){.anchor = {node->scope+pending.runtime->scope_base,node->source},
        .description = config->description,.source = config->anchor_source,.urls = config->anchor_urls,
        .url_count = config->anchor_url_count,.parameters = config->anchor_parameters,
        .parameter_count = config->anchor_parameter_count,.timestamp = pending.timestamp};
    return true;
}

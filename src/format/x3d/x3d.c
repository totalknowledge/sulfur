#define _GNU_SOURCE
#include "x3d_internal.h"

bool x3d_internal_token_in(const char *list, const char *name)
{
    const size_t length = strlen(name);
    for (const char *word = list; *word != '\0';) {
        const size_t size = strcspn(word," ");
        if (size == length && memcmp(word,name,length) == 0) return true;
        word += size;
        if (*word == ' ') ++word;
    }
    return false;
}

void *x3d_internal_grow(void *data, uint32_t size, uint32_t *capacity, size_t width)
{
    if (size < *capacity) return data;
    const uint64_t count = *capacity == 0U ? 16U : (uint64_t)*capacity*2U;
    if (count > UINT32_MAX || count > SIZE_MAX/width) return NULL;
    void *next = realloc(data,(size_t)count*width);
    if (next != NULL) *capacity = (uint32_t)count;
    return next;
}

void sulfur_x3d_destroy(sulfur_x3d *document)
{
    if (document == NULL || atomic_fetch_sub_explicit(&document->references, 1, memory_order_acq_rel) != 1) return;
    free((void *)document->info.diagnostics);
    for (uint32_t i = 0; i < document->audio_clip_count; ++i) {
        sulfur_audio_resource_destroy(document->audio_clips[i].resource);
        free(document->audio_clips[i].encoded);
        free(document->audio_clips[i].device);
        x3d_internal_destroy_stream_identifiers(&document->audio_clips[i].identifiers);
        sulfur_audio_periodic_wave_destroy(document->audio_clips[i].wave);
    }
    free(document->audio_clips);
    for (uint32_t i = 0; i < document->sound_count; ++i) {
        free(document->sounds[i].device);
        x3d_internal_destroy_stream_identifiers(&document->sounds[i].identifiers);
        free(document->sounds[i].processor.outputs);
        free(document->sounds[i].processor.feedback_inputs);
        free(document->sounds[i].processor.samples);
    }
    free(document->sounds);
    sulfur_scene_destroy(document->scene);
    sulfur_scene_document_destroy(document->external_model);
    while (document->next_document != NULL) {
        sulfur_x3d *imported = document->next_document;
        document->next_document = imported->next_document;
        imported->next_document = NULL;
        sulfur_x3d_destroy(imported);
    }
    sulfur_x3d_document_destroy(document->expanded_document);
    sulfur_x3d_document_destroy(document->imported_document);
    while (document->meshes != NULL) {
        struct x3d_mesh *mesh = document->meshes;
        document->meshes = mesh->next;
        sulfur_primitive_mesh_destroy(mesh->primitive);
        x3d_internal_destroy_extrusion(mesh->extrusion);
        x3d_internal_destroy_nurbs_geometry(mesh->nurbs);
        if (mesh->is_text) sulfur_spatial_text_destroy(&mesh->text);
        else sulfur_mesh_destroy(mesh->explicit_mesh);
        free(mesh->local_materials);
        free(mesh->shared_materials);
        free(mesh);
    }
    for (uint32_t i = 0; i < document->description_count; ++i) {
        free(document->viewpoints[i].description);
    }
    free(document->viewpoints);
    free(document->viewpoint_occurrences);
    for (uint32_t i = 0; i < document->binding_count; ++i) {
        struct x3d_binding *binding = &document->bindings[i];
        if (binding->background != NULL) {
            free(binding->background->stops);
            free(binding->background);
        }
        for (uint32_t t = 0; t < binding->texture_count; ++t) {
            free((void *)binding->textures[t].mapping);
        }
        free(binding->textures);
        free(binding->language);
        struct x3d_deformation *deform = binding->deformation;
        if (deform != NULL) {
            for (uint32_t j = 0; j < deform->morph_count; ++j) {
                free((void *)deform->shapes[j].positions);
                free((void *)deform->morphs[j].name);
            }
            free(deform->morphs);
            free(deform->shapes);
            free(deform->sources);
            free(deform->positions);
            free(deform->normals);
            free(deform->joints);
            free(deform->first_influence);
            free(deform->influences);
            free(deform);
        }
        x3d_internal_interpolator_destroy(binding->interpolator);
    }
    free(document->bindings);
    x3d_internal_routes_destroy(document);
    for (uint32_t i = document->authored_interpolator_count;
         document->interpolators != NULL && i < document->interpolator_count; ++i) {
        free(document->interpolators[i]);
    }
    free(document->interpolators);
    for (uint32_t i = 0; i < document->image_count; ++i) {
        free((void *)document->images[i].path);
        sulfur_image_destroy((sulfur_image *)document->images[i].image);
    }
    free(document->images);
    sulfur_font_cache_destroy(document->font_cache);
    free((void *)document->info.title);
    free(document->source);
    free(document);
}

const sulfur_scene_asset *sulfur_x3d_get_scene(const sulfur_x3d *document)
{
    return document != NULL ? document->asset : NULL;
}

const sulfur_x3d *x3d_internal_document_model(const sulfur_x3d *model, uint32_t document_index)
{
    while (model != NULL && model->document_index < document_index) {
        model = model->next_document;
    }
    return model != NULL && model->document_index == document_index ? model : NULL;
}

sulfur_status sulfur_x3d_get_document_binding(const sulfur_x3d *model, uint32_t document_index,
    uint32_t source_node, sulfur_x3d_binding *binding)
{
    const sulfur_x3d *source = x3d_internal_document_model(model, document_index);
    if (source == NULL || binding == NULL || source_node >= source->binding_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t canonical = source->bindings[source_node].published.source_node;
    *binding = source->bindings[canonical].published;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_x3d_get_binding(const sulfur_x3d *model, uint32_t source_node, sulfur_x3d_binding *binding)
{
    return sulfur_x3d_get_document_binding(model, 0, source_node, binding);
}

const sulfur_mesh *sulfur_x3d_get_explicit_mesh(const sulfur_x3d *model, uint32_t source_node)
{
    if (model == NULL || source_node >= model->binding_count) {
        return NULL;
    }
    const uint32_t canonical = model->bindings[source_node].published.source_node;
    const struct x3d_mesh *mesh = model->bindings[canonical].geometry;
    return mesh == NULL ? NULL : mesh->explicit_mesh;
}

const sulfur_spatial_text *sulfur_x3d_get_text(const sulfur_x3d *model, uint32_t source_node)
{
    if (model == NULL || source_node >= model->binding_count) return NULL;
    const uint32_t canonical = model->bindings[source_node].published.source_node;
    const struct x3d_mesh *mesh = model->bindings[canonical].geometry;
    return mesh != NULL && mesh->is_text ? &mesh->text : NULL;
}

const char *sulfur_x3d_get_font_language(const sulfur_x3d *model, uint32_t source_node)
{
    if (model == NULL || source_node >= model->binding_count) return NULL;
    const uint32_t canonical = model->bindings[source_node].published.source_node;
    const struct x3d_binding *style = &model->bindings[canonical];
    return style->published.font_style == canonical ? (style->language != NULL ? style->language : "") : NULL;
}

const sulfur_x3d_scene_information *sulfur_x3d_get_scene_information(const sulfur_x3d *model)
{
    return model == NULL ? NULL : &model->info;
}

const sulfur_x3d_document *sulfur_x3d_get_source_document(const sulfur_x3d *model)
{
    return model != NULL ? model->imported_document : NULL;
}

const char *sulfur_x3d_get_document_source(const sulfur_x3d *model, uint32_t document_index)
{
    const sulfur_x3d *source = x3d_internal_document_model(model, document_index);
    return source != NULL ? source->source : NULL;
}

const sulfur_x3d_scene_document_api *sulfur_x3d_scene_document_adapter(void)
{
    static const sulfur_x3d_scene_document_api adapter = {
        .config_default = sulfur_x3d_configuration_default,
        .destroy = sulfur_x3d_destroy,
        .document_convert = sulfur_x3d_document_convert,
        .document_destroy = sulfur_x3d_document_destroy,
        .document_load_file = sulfur_x3d_document_load_file,
        .document_load_memory = sulfur_x3d_document_load_memory,
        .get_config = sulfur_x3d_get_configuration,
        .get_scene = sulfur_x3d_get_scene,
        .get_scene_info = sulfur_x3d_get_scene_information,
        .inline_job_cancel = sulfur_x3d_inline_job_cancel,
        .inline_job_destroy = sulfur_x3d_inline_job_destroy,
        .inline_job_load = sulfur_x3d_inline_job_load,
        .route_count = sulfur_x3d_route_count,
        .runtime_cancel_input = sulfur_x3d_runtime_cancel_input,
        .runtime_complete_inline = sulfur_x3d_runtime_complete_inline,
        .runtime_create = sulfur_x3d_runtime_create,
        .runtime_destroy = sulfur_x3d_runtime_destroy,
        .runtime_diagnostics = sulfur_x3d_runtime_diagnostics,
        .runtime_enable_audio = sulfur_x3d_runtime_enable_audio,
        .runtime_disable_audio = x3d_internal_runtime_disable_audio,
        .runtime_services = x3d_internal_runtime_services,
        .runtime_evaluated_at = x3d_internal_runtime_evaluated_at,
        .runtime_capture_state = x3d_internal_runtime_capture_state,
        .runtime_restore_state = x3d_internal_runtime_restore_state,
        .runtime_enable_scripts_with_permission = sulfur_x3d_runtime_enable_scripts_with_permission,
        .runtime_inline_deadline = sulfur_x3d_runtime_inline_deadline,
        .runtime_key_input = sulfur_x3d_runtime_key_input,
        .runtime_pointer = sulfur_x3d_runtime_pointer,
        .runtime_shutdown_scripts = sulfur_x3d_runtime_shutdown_scripts,
        .runtime_step = sulfur_x3d_runtime_step,
        .runtime_take_inline = sulfur_x3d_runtime_take_inline,
        .select_viewpoint_at = sulfur_x3d_select_viewpoint_at,
        .visit_physics = x3d_internal_visit_physics,
    };
    return &adapter;
}

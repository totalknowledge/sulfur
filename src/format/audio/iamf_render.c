#include "iamf_internal.h"
#include "codec_internal.h"

#include <sulfur/audio/ambisonics.h>
#include <sulfur/audio/binaural.h>
#include <sulfur/audio/hrtf.h>
#include <sulfur/audio/post.h>
#include <sulfur/math/arithmetic.h>
#include <sulfur/math/coordinate.h>

#include <math.h>

#include <stdlib.h>
#include <string.h>

enum { RENDER_BLOCK = 1024 };

typedef struct presentation_position {
    uint64_t start, end;
    iamf_animation axes[3];
    sulfur_vec3d direction;
    sulfur_quatd arc;
} presentation_position;

typedef struct presentation_item {
    sulfur_audio_sound *sound;
    sulfur_audio_element *element;
    uint64_t frames, origin, trim;
    sulfur_audio_polar default_position;
    bool polar;
    presentation_position *positions;
    size_t position_count;
} presentation_item;

struct sulfur_iamf_presentation {
    presentation_item *items;
    size_t count;
    sulfur_iamf_loudness *loudness;
    size_t loudness_count;
    uint64_t frames;
    uint32_t sample_rate;
};

sulfur_status sulfur_iamf_layout_for_loudness(const sulfur_iamf_loudness *loudness, sulfur_audio_layout *layout)
{
    if (loudness == NULL || layout == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (loudness->layout_type == SULFUR_IAMF_LAYOUT_BINAURAL) {
        return sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO, layout);
    }
    static const sulfur_audio_standard_layout systems[15] = {
        SULFUR_AUDIO_LAYOUT_STEREO, SULFUR_AUDIO_LAYOUT_5_1,   SULFUR_AUDIO_LAYOUT_5_1_2,   SULFUR_AUDIO_LAYOUT_5_1_4,
        0,                          0,                         0,                           SULFUR_AUDIO_LAYOUT_22_2,
        SULFUR_AUDIO_LAYOUT_7_1,    SULFUR_AUDIO_LAYOUT_7_1_4, SULFUR_AUDIO_LAYOUT_7_1_2,   SULFUR_AUDIO_LAYOUT_3_1_2,
        SULFUR_AUDIO_LAYOUT_MONO,   SULFUR_AUDIO_LAYOUT_9_1_6, SULFUR_AUDIO_LAYOUT_7_1_5_4,
    };
    if (loudness->layout_type != SULFUR_IAMF_LAYOUT_LOUDSPEAKERS || loudness->sound_system >= 15U ||
        systems[loudness->sound_system] == 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return sulfur_audio_layout_get_standard(systems[loudness->sound_system], layout);
}

static bool same_layout(const sulfur_audio_layout *first, const sulfur_audio_layout *second)
{
    if (first->speaker_count != second->speaker_count) {
        return false;
    }
    for (uint32_t index = 0U; index < first->speaker_count; index++) {
        bool found = false;
        for (uint32_t other = 0U; other < second->speaker_count && !found; other++) {
            found = first->speakers[index].channel == second->speakers[other].channel;
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

sulfur_status sulfur_iamf_select_mix(const sulfur_iamf_document *document, const sulfur_audio_layout *layout,
                                     bool binaural, size_t *mix_index, size_t *loudness_index)
{
    if (document == NULL || mix_index == NULL || loudness_index == NULL || (layout == NULL && !binaural)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *mix_index = 0U;
    *loudness_index = 0U;
    for (size_t mix = 0U; mix < document->mix_count; mix++) {
        const sulfur_iamf_sub_mix *sub_mix = &document->mixes[mix].sub_mixes[0];
        for (size_t index = 0U; index < sub_mix->loudness_count; index++) {
            const sulfur_iamf_loudness *loudness = &sub_mix->loudness[index];
            sulfur_audio_layout candidate;
            bool match = binaural ? loudness->layout_type == SULFUR_IAMF_LAYOUT_BINAURAL
                                  : loudness->layout_type == SULFUR_IAMF_LAYOUT_LOUDSPEAKERS &&
                                        sulfur_iamf_layout_for_loudness(loudness, &candidate) ==
                                            SULFUR_STATUS_SUCCESS &&
                                        same_layout(&candidate, layout);
            if (match) {
                *mix_index = mix;
                *loudness_index = index;
                return SULFUR_STATUS_SUCCESS;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static const iamf_element_entry *find_element(const sulfur_iamf_document *document, uint32_t id, size_t *index)
{
    for (size_t probe = 0U; probe < document->element_count; probe++) {
        if (document->elements[probe].element.id == id) {
            *index = probe;
            return &document->elements[probe];
        }
    }
    return NULL;
}

static sulfur_status apply_mix_gains(const sulfur_iamf_document *document, const sulfur_iamf_mix_element *mix_element,
                                     const sulfur_iamf_sub_mix *sub_mix, uint64_t trim,
                                     sulfur_audio_resource **resource)
{
    sulfur_audio_buffer_view source;
    sulfur_status status = sulfur_audio_resource_get_view(*resource, &source);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_audio_buffer *buffer = NULL;
    status = sulfur_audio_buffer_create(&source.format, source.frames, &buffer);
    sulfur_audio_buffer_view target;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_get_view(buffer, &target);
    }
    float *element_gain = malloc((source.frames > 0U ? source.frames : 1U) * sizeof(float));
    float *output_gain = malloc((source.frames > 0U ? source.frames : 1U) * sizeof(float));
    if (status == SULFUR_STATUS_SUCCESS && (element_gain == NULL || output_gain == NULL)) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        uint32_t rate = source.format.sample_rate;
        iamf_fill_gains(document, mix_element->mix_gain_parameter_id, mix_element->mix_gain_db, trim, source.frames,
                        rate, element_gain);
        iamf_fill_gains(document, sub_mix->output_mix_gain_parameter_id, sub_mix->output_mix_gain_db, trim,
                        source.frames, rate, output_gain);
        for (uint32_t channel = 0U; channel < source.format.channel_count; channel++) {
            const float *input = source.planes[channel];
            float *output = (float *)target.planes[channel];
            for (size_t frame = 0U; frame < source.frames; frame++) {
                output[frame] = input[frame] * element_gain[frame] * output_gain[frame];
            }
        }
        sulfur_audio_resource *gained = NULL;
        status = sulfur_audio_resource_create(&target, &gained);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_audio_resource_destroy(*resource);
            *resource = gained;
        }
    }
    free(element_gain);
    free(output_gain);
    sulfur_audio_buffer_destroy(buffer);
    return status;
}

static sulfur_audio_polar object_polar(bool polar, const float values[3])
{
    if (polar) {
        return (sulfur_audio_polar){values[0], values[1], values[2]};
    }
    const double xyz[] = {values[0], values[1], values[2]};
    double position[3] = {0};
    sulfur_coordinate_adm_to_polar_f64(xyz, position);
    return (sulfur_audio_polar){position[0], position[1], position[2]};
}

static sulfur_vec3d object_direction(float azimuth, float elevation)
{
    const sulfur_coordinate_system spherical = {.kind = SULFUR_COORDINATE_SPHERICAL};
    const sulfur_coordinate_system cartesian = {.kind = SULFUR_COORDINATE_CARTESIAN_3D};
    const double polar[] = {1.0, sulfur_math_deg_to_rad_f64(90.0 - elevation), sulfur_math_deg_to_rad_f64(azimuth)};
    double front_left_up[3] = {1.0, 0.0, 0.0};
    sulfur_coordinate_convert_f64(&spherical, &cartesian, polar, front_left_up);
    return sulfur_vec3d_make(-front_left_up[1], front_left_up[2], -front_left_up[0]);
}

static size_t position_at(void *user, uint64_t frame, size_t frames, sulfur_audio_polar *position)
{
    const presentation_item *item = user;
    *position = item->default_position;
    if (frame < item->origin) {
        const uint64_t available = item->origin - frame;
        return available < frames ? (size_t)available : frames;
    }
    const uint64_t elapsed = frame - item->origin;
    if (elapsed >= item->frames) {
        return frames;
    }
    const uint64_t sample = elapsed + item->trim;
    size_t first = 0U, end = item->position_count;
    while (first < end) {
        const size_t middle = first + (end - first) / 2U;
        if (item->positions[middle].end <= sample) {
            first = middle + 1U;
        } else {
            end = middle;
        }
    }
    if (first == item->position_count) {
        return frames;
    }
    const presentation_position *segment = &item->positions[first];
    if (sample < segment->start) {
        const uint64_t available = segment->start - sample;
        return available < frames ? (size_t)available : frames;
    }
    const double fraction = (double)(sample - segment->start) / (double)(segment->end - segment->start);
    if (segment->axes[0].type == IAMF_ANIMATION_STEP) {
        const float values[] = {segment->axes[0].start, segment->axes[1].start, segment->axes[2].start};
        *position = object_polar(item->polar, values);
        const uint64_t available = segment->end - sample;
        return available < frames ? (size_t)available : frames;
    }
    if (item->polar) {
        sulfur_quatd rotation;
        sulfur_vec3d direction = segment->direction;
        const sulfur_audio_listener listener = sulfur_audio_listener_default();
        sulfur_quatd_slerp(sulfur_quatd_identity(), segment->arc, fraction, &rotation);
        sulfur_quatd_rotate_vec3(rotation, direction, &direction);
        sulfur_audio_listener_locate(&listener, direction, position);
        position->distance = (1.0 - fraction) * segment->axes[2].start + fraction * segment->axes[2].end;
    } else {
        float values[3];
        iamf_evaluate_position_axes(segment->axes, fraction, values);
        *position = object_polar(false, values);
    }
    return 1U;
}

static sulfur_status prepare_position(const sulfur_iamf_document *document, const iamf_rendering_config *config,
                                      unsigned object, presentation_item *item)
{
    if (!config->has_position) {
        return SULFUR_STATUS_SUCCESS;
    }
    const iamf_parameter_definition *definition = iamf_find_parameter(document, config->position_id);
    item->polar = iamf_polar_parameter(definition->type);
    item->default_position = object_polar(item->polar, definition->default_position[object]);
    sulfur_status status = sulfur_audio_element_set_position(item->element, &item->default_position);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t count = 0U;
    for (size_t index = 0U; index < document->segment_count; ++index) {
        if (document->segments[index].parameter_id == config->position_id &&
            document->segments[index].position.end > document->segments[index].position.start) {
            ++count;
        }
    }
    if (count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    item->positions = calloc(count, sizeof(*item->positions));
    if (item->positions == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t index = 0U; index < document->segment_count; ++index) {
        const iamf_parameter_segment *entry = &document->segments[index];
        if (entry->parameter_id != config->position_id || entry->position.end <= entry->position.start) {
            continue;
        }
        const iamf_position_segment *source = &entry->position;
        presentation_position *target = &item->positions[item->position_count++];
        target->start = source->start;
        target->end = source->end;
        memcpy(target->axes, source->axes[object], sizeof(target->axes));
        if (item->polar && target->axes[0].type == IAMF_ANIMATION_LINEAR) {
            target->direction = object_direction(target->axes[0].start, target->axes[1].start);
            const sulfur_vec3d end_direction = object_direction(target->axes[0].end, target->axes[1].end);
            status = sulfur_quatd_from_directions(target->direction, end_direction, &target->arc);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    return sulfur_audio_element_set_position_provider(item->element, position_at, item);
}

static sulfur_status create_item(const sulfur_iamf_document *document, const sulfur_iamf_mix_element *mix_element,
    const sulfur_iamf_sub_mix *sub_mix, const iamf_rendering_config *rendering, sulfur_iamf_presentation *presentation)
{
    size_t index = 0U;
    const iamf_element_entry *entry = find_element(document, mix_element->audio_element_id, &index);
    if (entry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_iamf_audio_element *element = &entry->element;
    const iamf_substream *stream = iamf_find_substream(document, element->substream_ids[0]);
    const iamf_codec_entry *codec = iamf_find_codec(document, element->codec_config_id);
    uint64_t trim = 0U;
    for (size_t unit = 0U; stream != NULL && unit < stream->count; ++unit) {
        const uint32_t leading = stream->frames[unit].trim_start;
        trim += leading < codec->config.samples_per_frame ? leading : codec->config.samples_per_frame;
        if (leading < codec->config.samples_per_frame) {
            break;
        }
    }
    sulfur_audio_resource *resource = NULL;
    sulfur_status status = sulfur_iamf_decode_audio_element(document, index, &resource);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = apply_mix_gains(document, mix_element, sub_mix, trim, &resource);
    }
    sulfur_audio_buffer_view view;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_resource_get_view(resource, &view);
    }
    const unsigned voices = element->object_count == 2U ? 2U : 1U;
    const float gain = powf(10.0f, rendering->gain_offset_db / 20.0f);
    for (unsigned object = 0; object < voices && status == SULFUR_STATUS_SUCCESS; ++object) {
        presentation_item *item = &presentation->items[presentation->count++];
        item->frames = view.frames;
        item->trim = trim;
        sulfur_audio_resource *mono = NULL;
        if (voices == 2U) {
            sulfur_audio_buffer_view channel = view;
            channel.format.channel_count = 1U;
            channel.format.channels[0] = SULFUR_AUDIO_CHANNEL_UNPOSITIONED;
            channel.planes[0] = view.planes[object];
            status = sulfur_audio_resource_create(&channel, &mono);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_sound_create(mono != NULL ? mono : resource, &item->sound);
        }
        sulfur_audio_resource_destroy(mono);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (element->type == SULFUR_IAMF_ELEMENT_SCENE_BASED) {
            status = sulfur_audio_element_create_scene_based(item->sound, SULFUR_AUDIO_AMBISONICS_SN3D, &item->element);
        } else if (element->type == SULFUR_IAMF_ELEMENT_OBJECT_BASED) {
            status = sulfur_audio_element_create_object_based(item->sound, &item->element);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = prepare_position(document, rendering, object, item);
            }
        } else {
            status = sulfur_audio_element_create_channel_based(item->sound, &item->element);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_element_set_gain(item->element, gain);
        }
        if (item->frames > presentation->frames) {
            presentation->frames = item->frames;
        }
        presentation->sample_rate = view.format.sample_rate;
    }
    sulfur_audio_resource_destroy(resource);
    return status;
}

void sulfur_iamf_presentation_destroy(sulfur_iamf_presentation *presentation)
{
    if (presentation == NULL) {
        return;
    }
    for (size_t index = 0U; index < presentation->count; index++) {
        sulfur_audio_element_destroy(presentation->items[index].element);
        sulfur_audio_sound_destroy(presentation->items[index].sound);
        free(presentation->items[index].positions);
    }
    free(presentation->items);
    free(presentation->loudness);
    free(presentation);
}

sulfur_status sulfur_iamf_presentation_create(const sulfur_iamf_document *document, size_t mix_index,
                                              sulfur_iamf_presentation **presentation)
{
    if (presentation != NULL) {
        *presentation = NULL;
    }
    if (document == NULL || presentation == NULL || mix_index >= document->mix_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const iamf_mix_entry *entry = &document->mixes[mix_index];
    const sulfur_iamf_mix_presentation *mix = &entry->presentation;
    size_t total = 0U;
    for (size_t sub = 0U; sub < mix->sub_mix_count; ++sub) {
        const sulfur_iamf_sub_mix *sub_mix = &mix->sub_mixes[sub];
        for (size_t index = 0U; index < sub_mix->element_count; ++index) {
            size_t element_index;
            const iamf_element_entry *element = find_element(document, sub_mix->elements[index].audio_element_id,
                &element_index);
            if (element == NULL) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            total += element->element.object_count == 2U ? 2U : 1U;
        }
    }
    sulfur_iamf_presentation *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->items = calloc(total, sizeof(*created->items));
    created->loudness_count = mix->sub_mixes[0].loudness_count;
    created->loudness = malloc(created->loudness_count * sizeof(*created->loudness));
    sulfur_status status = created->items == NULL || created->loudness == NULL ?
        SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        memcpy(created->loudness, mix->sub_mixes[0].loudness,
            created->loudness_count * sizeof(*created->loudness));
    }
    for (size_t sub = 0U; sub < mix->sub_mix_count && status == SULFUR_STATUS_SUCCESS; sub++) {
        const sulfur_iamf_sub_mix *sub_mix = &mix->sub_mixes[sub];
        for (size_t index = 0U; index < sub_mix->element_count && status == SULFUR_STATUS_SUCCESS; index++) {
            status = create_item(document, &sub_mix->elements[index], sub_mix, &entry->rendering[sub][index], created);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_iamf_presentation_destroy(created);
        return status;
    }
    *presentation = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_iamf_presentation_element_count(const sulfur_iamf_presentation *presentation, size_t *count)
{
    if (presentation == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = presentation->count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_iamf_presentation_get_element(const sulfur_iamf_presentation *presentation, size_t index,
                                                   sulfur_audio_element **element)
{
    if (presentation == NULL || element == NULL || index >= presentation->count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *element = presentation->items[index].element;
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_iamf_loudness *matching_loudness(const sulfur_iamf_presentation *presentation,
                                                     const sulfur_audio_renderer *renderer)
{
    bool binaural = false;
    sulfur_audio_renderer_is_binaural(renderer, &binaural);
    sulfur_audio_layout layout;
    sulfur_audio_renderer_get_layout(renderer, &layout);
    for (size_t index = 0U; index < presentation->loudness_count; index++) {
        const sulfur_iamf_loudness *loudness = &presentation->loudness[index];
        sulfur_audio_layout candidate;
        if (binaural ? loudness->layout_type == SULFUR_IAMF_LAYOUT_BINAURAL
                     : sulfur_iamf_layout_for_loudness(loudness, &candidate) == SULFUR_STATUS_SUCCESS &&
                           same_layout(&candidate, &layout)) {
            return loudness;
        }
    }
    return &presentation->loudness[0];
}

sulfur_status sulfur_iamf_presentation_attach(sulfur_iamf_presentation *presentation,
                                              sulfur_audio_renderer *renderer, uint64_t start_frame)
{
    if (presentation == NULL || renderer == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    size_t added = 0U;
    while (added < presentation->count && status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_renderer_add(renderer, presentation->items[added].element);
        if (status == SULFUR_STATUS_SUCCESS) {
            ++added;
        }
    }
    for (size_t index = 0U; index < presentation->count && status == SULFUR_STATUS_SUCCESS; index++) {
        status = sulfur_audio_sound_start(presentation->items[index].sound, start_frame);
    }
    sulfur_audio_post_processing post;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_renderer_get_post_processing(renderer, &post);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        post.program_loudness_lufs = matching_loudness(presentation, renderer)->integrated_lufs;
        status = sulfur_audio_renderer_set_post_processing(renderer, &post);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (size_t index = 0U; index < added; ++index) {
            presentation->items[index].origin = start_frame;
        }
    } else {
        for (size_t index = 0U; index < added; index++) {
            sulfur_audio_renderer_remove(renderer, presentation->items[index].element);
        }
    }
    return status;
}

sulfur_status sulfur_iamf_presentation_detach(sulfur_iamf_presentation *presentation,
                                              sulfur_audio_renderer *renderer)
{
    if (presentation == NULL || renderer == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t index = 0U; index < presentation->count; index++) {
        sulfur_status removed = sulfur_audio_renderer_remove(renderer, presentation->items[index].element);
        status = status == SULFUR_STATUS_SUCCESS ? removed : status;
        sulfur_audio_sound_stop(presentation->items[index].sound, 0U);
    }
    return status;
}

static sulfur_status render_all(sulfur_iamf_presentation *presentation, sulfur_audio_renderer *renderer,
                                const sulfur_audio_format *format, sulfur_audio_resource **resource)
{
    sulfur_audio_buffer *buffer = NULL;
    sulfur_status status = sulfur_audio_buffer_create(format, (size_t)presentation->frames, &buffer);
    sulfur_audio_buffer_view view;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_get_view(buffer, &view);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_iamf_presentation_attach(presentation, renderer, 0U);
    }
    for (size_t done = 0U; status == SULFUR_STATUS_SUCCESS && done < view.frames;) {
        size_t frames = view.frames - done < RENDER_BLOCK ? view.frames - done : RENDER_BLOCK;
        sulfur_audio_buffer_view part;
        status = sulfur_audio_buffer_view_slice(&view, done, frames, &part);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_renderer_render(renderer, done, &part);
        }
        done += frames;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_resource_create(&view, resource);
    }
    sulfur_audio_buffer_destroy(buffer);
    return status;
}

sulfur_status sulfur_iamf_render(const sulfur_iamf_document *document, size_t mix_index,
                                 const sulfur_audio_layout *layout, bool normalize_loudness,
                                 sulfur_audio_resource **resource)
{
    if (resource != NULL) {
        *resource = NULL;
    }
    if (document == NULL || resource == NULL || mix_index >= document->mix_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_iamf_loudness *first = &document->mixes[mix_index].sub_mixes[0].loudness[0];
    bool binaural = layout == NULL && first->layout_type == SULFUR_IAMF_LAYOUT_BINAURAL;
    sulfur_audio_layout chosen;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (layout != NULL) {
        chosen = *layout;
    } else {
        status = sulfur_iamf_layout_for_loudness(first, &chosen);
    }
    sulfur_iamf_presentation *presentation = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_iamf_presentation_create(document, mix_index, &presentation);
    }
    sulfur_audio_hrtf *hrtf = NULL;
    sulfur_audio_renderer *renderer = NULL;
    if (status == SULFUR_STATUS_SUCCESS && binaural) {
        sulfur_audio_spherical_head head = sulfur_audio_spherical_head_default();
        status = sulfur_audio_hrtf_create_spherical_head(&head, presentation->sample_rate, &hrtf);
        sulfur_audio_binaural_description desc = {.hrtf = hrtf, .order = SULFUR_AUDIO_BINAURAL_DEFAULT_ORDER};
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_renderer_create_binaural(&desc, presentation->sample_rate, presentation->count,
                                                           &renderer);
        }
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_renderer_create(&chosen, presentation->sample_rate, presentation->count, &renderer);
    }
    sulfur_audio_post_processing post = sulfur_audio_post_processing_default();
    post.normalize_loudness = normalize_loudness;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_renderer_set_post_processing(renderer, &post);
    }
    sulfur_audio_format format = {
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_PLANAR,
        .sample_rate = presentation != NULL ? presentation->sample_rate : 0U,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_layout_fill_format(&chosen, &format);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_all(presentation, renderer, &format, resource);
    }
    if (renderer != NULL && presentation != NULL) {
        sulfur_iamf_presentation_detach(presentation, renderer);
    }
    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_hrtf_destroy(hrtf);
    sulfur_iamf_presentation_destroy(presentation);
    return status;
}

typedef struct iamf_codec_state {
    sulfur_audio_resource *resource;
    sulfur_audio_buffer_view view;
    uint64_t position;
} iamf_codec_state;

static bool iamf_codec_recognize(const unsigned char *data, size_t size)
{
    return sulfur_iamf_recognize(data, size);
}

static sulfur_status iamf_codec_open(const unsigned char *data, size_t size, sulfur_audio_format *format,
                                     uint64_t *frame_count, void **state)
{
    sulfur_iamf_document *document = NULL;
    sulfur_status status = sulfur_iamf_document_parse(data, size, &document);
    iamf_codec_state *created = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        created = calloc(1, sizeof(*created));
        status = created == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_iamf_render(document, 0U, NULL, false, &created->resource);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_resource_get_view(created->resource, &created->view);
    }
    sulfur_iamf_document_destroy(document);
    if (status != SULFUR_STATUS_SUCCESS) {
        if (created != NULL) {
            sulfur_audio_resource_destroy(created->resource);
        }
        free(created);
        return status;
    }
    *format = created->view.format;
    *frame_count = created->view.frames;
    *state = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status iamf_codec_decode(void *state, size_t frames, sulfur_audio_buffer_view *decoded)
{
    iamf_codec_state *codec = state;
    size_t remaining = codec->view.frames - (size_t)codec->position;
    size_t count = frames < remaining ? frames : remaining;
    sulfur_status status = sulfur_audio_buffer_view_slice(&codec->view, (size_t)codec->position, count, decoded);
    codec->position += count;
    return status;
}

static sulfur_status iamf_codec_seek(void *state, uint64_t frame)
{
    iamf_codec_state *codec = state;
    if (frame > codec->view.frames) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    codec->position = frame;
    return SULFUR_STATUS_SUCCESS;
}

static void iamf_codec_close(void *state)
{
    iamf_codec_state *codec = state;
    sulfur_audio_resource_destroy(codec->resource);
    free(codec);
}

static const sulfur_audio_codec iamf_codec = {
    .recognize = iamf_codec_recognize,
    .open = iamf_codec_open,
    .decode = iamf_codec_decode,
    .seek = iamf_codec_seek,
    .close = iamf_codec_close,
};

const sulfur_audio_codec *sulfur_audio_iamf_codec(void)
{
    return &iamf_codec;
}

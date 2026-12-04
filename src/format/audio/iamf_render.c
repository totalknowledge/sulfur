#include "iamf_internal.h"
#include "codec_internal.h"

#include <sulfur/audio/ambisonics.h>
#include <sulfur/audio/binaural.h>
#include <sulfur/audio/hrtf.h>
#include <sulfur/audio/post.h>

#include <stdlib.h>
#include <string.h>

enum { RENDER_BLOCK = 1024 };

typedef struct presentation_item {
    sulfur_audio_sound *sound;
    sulfur_audio_element *element;
    uint64_t frames;
} presentation_item;

struct sulfur_iamf_presentation {
    presentation_item *items;
    size_t count;
    const sulfur_iamf_sub_mix *sub_mixes;
    size_t sub_mix_count;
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
                                     const sulfur_iamf_sub_mix *sub_mix, sulfur_audio_resource **resource)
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
        iamf_fill_gains(document, mix_element->mix_gain_parameter_id, mix_element->mix_gain_db, 0U, source.frames,
                        rate, element_gain);
        iamf_fill_gains(document, sub_mix->output_mix_gain_parameter_id, sub_mix->output_mix_gain_db, 0U,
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

static sulfur_status create_item(const sulfur_iamf_document *document, const sulfur_iamf_mix_element *mix_element,
                                 const sulfur_iamf_sub_mix *sub_mix, presentation_item *item)
{
    size_t index = 0U;
    const iamf_element_entry *entry = find_element(document, mix_element->audio_element_id, &index);
    if (entry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_resource *resource = NULL;
    sulfur_status status = sulfur_iamf_decode_audio_element(document, index, &resource);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = apply_mix_gains(document, mix_element, sub_mix, &resource);
    }
    sulfur_audio_buffer_view view;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_resource_get_view(resource, &view);
        item->frames = view.frames;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_sound_create(resource, &item->sound);
    }
    sulfur_audio_resource_destroy(resource);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_iamf_audio_element *element = &entry->element;
    if (element->type == SULFUR_IAMF_ELEMENT_SCENE_BASED) {
        status = sulfur_audio_element_create_scene_based(item->sound, SULFUR_AUDIO_AMBISONICS_SN3D, &item->element);
    } else if (element->type == SULFUR_IAMF_ELEMENT_OBJECT_BASED && element->object_count == 1U) {
        status = sulfur_audio_element_create_object_based(item->sound, &item->element);
    } else {
        status = sulfur_audio_element_create_channel_based(item->sound, &item->element);
    }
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
    }
    free(presentation->items);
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
    const sulfur_iamf_mix_presentation *mix = &document->mixes[mix_index].presentation;
    size_t total = 0U;
    for (size_t index = 0U; index < mix->sub_mix_count; index++) {
        total += mix->sub_mixes[index].element_count;
    }
    sulfur_iamf_presentation *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->items = calloc(total, sizeof(*created->items));
    created->sub_mixes = mix->sub_mixes;
    created->sub_mix_count = mix->sub_mix_count;
    sulfur_status status = created->items == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
    for (size_t sub = 0U; sub < mix->sub_mix_count && status == SULFUR_STATUS_SUCCESS; sub++) {
        const sulfur_iamf_sub_mix *sub_mix = &mix->sub_mixes[sub];
        for (size_t index = 0U; index < sub_mix->element_count && status == SULFUR_STATUS_SUCCESS; index++) {
            presentation_item *item = &created->items[created->count++];
            status = create_item(document, &sub_mix->elements[index], sub_mix, item);
            if (item->frames > created->frames) {
                created->frames = item->frames;
            }
            if (item->sound != NULL) {
                sulfur_audio_format format;
                sulfur_audio_sound_get_format(item->sound, &format);
                created->sample_rate = format.sample_rate;
            }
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
    const sulfur_iamf_sub_mix *sub_mix = &presentation->sub_mixes[0];
    bool binaural = false;
    sulfur_audio_renderer_is_binaural(renderer, &binaural);
    sulfur_audio_layout layout;
    sulfur_audio_renderer_get_layout(renderer, &layout);
    for (size_t index = 0U; index < sub_mix->loudness_count; index++) {
        const sulfur_iamf_loudness *loudness = &sub_mix->loudness[index];
        sulfur_audio_layout candidate;
        if (binaural ? loudness->layout_type == SULFUR_IAMF_LAYOUT_BINAURAL
                     : sulfur_iamf_layout_for_loudness(loudness, &candidate) == SULFUR_STATUS_SUCCESS &&
                           same_layout(&candidate, &layout)) {
            return loudness;
        }
    }
    return &sub_mix->loudness[0];
}

sulfur_status sulfur_iamf_presentation_attach(sulfur_iamf_presentation *presentation,
                                              sulfur_audio_renderer *renderer, uint64_t start_frame)
{
    if (presentation == NULL || renderer == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    size_t added = 0U;
    for (; added < presentation->count && status == SULFUR_STATUS_SUCCESS; added++) {
        status = sulfur_audio_renderer_add(renderer, presentation->items[added].element);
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
    if (status != SULFUR_STATUS_SUCCESS) {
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
        sulfur_audio_binaural_desc desc = {.hrtf = hrtf, .order = SULFUR_AUDIO_BINAURAL_DEFAULT_ORDER};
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

#define _GNU_SOURCE
#include <sulfur/format/video/av1.h>

#include <aom/aom_decoder.h>
#include <aom/aom_encoder.h>
#include <aom/aomcx.h>
#include <aom/aomdx.h>
#include <av1/common/obu_util.h>
#include <av1/common/resize.h>
#include <av1/decoder/decoder.h>
#include <common/av1_config.h>
#include "device/device_internal.h"

#include <limits.h>
#ifndef _WIN32
#include <dlfcn.h>
#include <link.h>
#endif
#include <stdlib.h>
#include <string.h>

aom_codec_err_t aom_sulfur_set_picture_parser(aom_codec_ctx_t *codec,
    aom_codec_err_t (*picture)(AV1Decoder *, const uint8_t *, const uint8_t *, void *), void *user);

extern const sulfur_vulkan_av1_operations *sulfur_vulkan_av1_backend(void) __attribute__((weak));

#define VIDEO_STRINGIFY_VALUE(value) #value
#define VIDEO_STRINGIFY(value) VIDEO_STRINGIFY_VALUE(value)

static const sulfur_vulkan_av1_operations *available_vulkan(void)
{
    if (sulfur_vulkan_av1_backend != NULL) {
        return sulfur_vulkan_av1_backend();
    }
#ifdef _WIN32
    return NULL;
#else
    Dl_info info;
    struct link_map *library = NULL;
    if (!dladdr1((const void *)(uintptr_t)available_vulkan, &info, (void **)&library, RTLD_DL_LINKMAP) ||
        !library || !library->l_name[0]) {
        return NULL;
    }
    void *module = dlopen("libsulfur-video-vulkan.so." VIDEO_STRINGIFY(SULFUR_VIDEO_SDK_ABI),
        RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    if (!module) {
        return NULL;
    }
    void *symbol = dlsym(module, "sulfur_vulkan_av1_backend");
    const sulfur_vulkan_av1_operations *(*factory)(void);
    static_assert(sizeof(factory) == sizeof(symbol));
    memcpy(&factory, &symbol, sizeof(factory));
    const sulfur_vulkan_av1_operations *operations = symbol ? factory() : NULL;
    dlclose(module);
    return operations;
#endif
}

typedef struct av1_state {
    aom_codec_ctx_t codec;
    sulfur_video_codec_configuration config;
    aom_image_t *input;
    const aom_codec_cx_pkt_t *output;
    aom_image_t *decoded;
    aom_codec_iter_t iterator;
    uint64_t timestamp, duration, last_timestamp, last_tick;
    size_t decoder_bytes;
    bool encoding, initialized, submitted, draining, failed;
} av1_state;

static sulfur_status aom_status(aom_codec_err_t error)
{
    switch (error) {
        case AOM_CODEC_OK: return SULFUR_STATUS_SUCCESS;
        case AOM_CODEC_MEM_ERROR: return SULFUR_STATUS_ALLOCATION_FAILED;
        case AOM_CODEC_UNSUP_BITSTREAM:
        case AOM_CODEC_UNSUP_FEATURE: return SULFUR_STATUS_UNSUPPORTED;
        case AOM_CODEC_INVALID_PARAM: return SULFUR_STATUS_INVALID_ARGUMENT;
        default: return SULFUR_STATUS_INVALID_PROGRAM;
    }
}

static aom_img_fmt_t aom_format(sulfur_video_pixel_format format)
{
    switch (format) {
        case SULFUR_VIDEO_I420: case SULFUR_VIDEO_NV12: return AOM_IMG_FMT_I420;
        case SULFUR_VIDEO_I422: return AOM_IMG_FMT_I422;
        case SULFUR_VIDEO_I444: return AOM_IMG_FMT_I444;
        case SULFUR_VIDEO_I010: case SULFUR_VIDEO_P010: return AOM_IMG_FMT_I42016;
        case SULFUR_VIDEO_I210: return AOM_IMG_FMT_I42216;
        case SULFUR_VIDEO_I410: return AOM_IMG_FMT_I44416;
        default: return AOM_IMG_FMT_NONE;
    }
}

static int allocate_decode_buffer(void *user, size_t size, aom_codec_frame_buffer_t *buffer)
{
    av1_state *state = user;
    const size_t limit = state->config.max_frame_bytes > SIZE_MAX / 12 ? SIZE_MAX :
        state->config.max_frame_bytes * 12;
    if (size > limit - state->decoder_bytes) {
        return -1;
    }
    buffer->data = calloc(1, size);
    if (!buffer->data) {
        return -1;
    }
    buffer->size = size;
    buffer->priv = NULL;
    state->decoder_bytes += size;
    return 0;
}

static int release_decode_buffer(void *user, aom_codec_frame_buffer_t *buffer)
{
    av1_state *state = user;
    state->decoder_bytes -= buffer->size;
    free(buffer->data);
    *buffer = (aom_codec_frame_buffer_t){0};
    return 0;
}

static sulfur_status open_decoder(av1_state *state)
{
    aom_codec_dec_cfg_t config = {
        .threads = state->config.threads,
        .w = state->config.max_width,
        .h = state->config.max_height,
        .allow_lowbitdepth = 1,
    };
    aom_codec_err_t error = aom_codec_dec_init(&state->codec, aom_codec_av1_dx(), &config, 0);
    state->initialized = error == AOM_CODEC_OK;
    if (state->initialized) {
        error = aom_codec_set_frame_buffer_functions(&state->codec, allocate_decode_buffer, release_decode_buffer, state);
    }
    if (error == AOM_CODEC_OK) {
        error = aom_codec_control(&state->codec, AV1D_SET_ROW_MT, 1U);
    }
    return aom_status(error);
}

static sulfur_status open_encoder(av1_state *state)
{
    const sulfur_video_codec_configuration *requested = &state->config;
    const sulfur_video_frame_description *desc = &requested->frame;
    aom_img_fmt_t format = aom_format(desc->format);
    if (format == AOM_IMG_FMT_NONE) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (!requested->fps_numerator || !requested->fps_denominator || !requested->bitrate_kbps ||
        requested->rate_control < SULFUR_VIDEO_RATE_QUALITY || requested->rate_control > SULFUR_VIDEO_RATE_LOSSLESS ||
        requested->quality > 63 || requested->speed > 9 ||
        desc->width > requested->max_width || desc->height > requested->max_height) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_video_plane layout[3];
    size_t planes, bytes;
    sulfur_status status = sulfur_video_frame_layout(desc, layout, &planes, &bytes);
    if (status != SULFUR_STATUS_SUCCESS || bytes > requested->max_frame_bytes) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INVALID_RANGE : status;
    }
    aom_codec_enc_cfg_t config;
    aom_codec_err_t error = aom_codec_enc_config_default(aom_codec_av1_cx(), &config, AOM_USAGE_GOOD_QUALITY);
    if (error != AOM_CODEC_OK) {
        return aom_status(error);
    }
    const bool high = (format & AOM_IMG_FMT_HIGHBITDEPTH) != 0;
    config.g_profile = format == AOM_IMG_FMT_I422 || format == AOM_IMG_FMT_I42216 ? 2 :
        (format == AOM_IMG_FMT_I444 || format == AOM_IMG_FMT_I44416 ? 1 : 0);
    config.g_w = desc->width;
    config.g_h = desc->height;
    config.g_threads = requested->threads;
    config.g_bit_depth = high ? AOM_BITS_10 : AOM_BITS_8;
    config.g_input_bit_depth = config.g_bit_depth;
    config.g_timebase = (aom_rational_t){1, 1000000};
    config.g_lag_in_frames = 0;
    config.kf_mode = AOM_KF_AUTO;
    config.kf_max_dist = requested->keyframe_interval;
    config.rc_target_bitrate = requested->bitrate_kbps;
    config.rc_end_usage = requested->rate_control == SULFUR_VIDEO_RATE_CBR ? AOM_CBR :
        (requested->rate_control == SULFUR_VIDEO_RATE_VBR ? AOM_VBR : AOM_Q);
    error = aom_codec_enc_init(&state->codec, aom_codec_av1_cx(), &config, high ? AOM_CODEC_USE_HIGHBITDEPTH : 0);
    state->initialized = error == AOM_CODEC_OK;
    if (!state->initialized) {
        return aom_status(error);
    }
    state->input = aom_img_alloc(NULL, format, desc->width, desc->height, 32);
    if (!state->input) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    state->input->bit_depth = config.g_input_bit_depth;
    if ((error = aom_codec_control(&state->codec, AOME_SET_CPUUSED, (int)requested->speed)) != AOM_CODEC_OK ||
        (error = aom_codec_control(&state->codec, AOME_SET_CQ_LEVEL, requested->quality)) != AOM_CODEC_OK ||
        (error = aom_codec_control(&state->codec, AV1E_SET_LOSSLESS,
            (unsigned)(requested->rate_control == SULFUR_VIDEO_RATE_LOSSLESS))) != AOM_CODEC_OK ||
        (error = aom_codec_control(&state->codec, AV1E_SET_ROW_MT, 1U)) != AOM_CODEC_OK ||
        (error = aom_codec_control(&state->codec, AV1E_SET_COLOR_PRIMARIES, desc->color.primaries)) != AOM_CODEC_OK ||
        (error = aom_codec_control(&state->codec, AV1E_SET_TRANSFER_CHARACTERISTICS, desc->color.transfer)) != AOM_CODEC_OK ||
        (error = aom_codec_control(&state->codec, AV1E_SET_MATRIX_COEFFICIENTS, desc->color.matrix)) != AOM_CODEC_OK ||
        (error = aom_codec_control(&state->codec, AV1E_SET_CHROMA_SAMPLE_POSITION, desc->color.chroma_position)) != AOM_CODEC_OK ||
        (error = aom_codec_control(&state->codec, AV1E_SET_COLOR_RANGE, (int)desc->color.full_range)) != AOM_CODEC_OK) {
        return aom_status(error);
    }
    return SULFUR_STATUS_SUCCESS;
}

static void close_codec(void *opaque)
{
    av1_state *state = opaque;
    if (state->initialized) {
        aom_codec_destroy(&state->codec);
    }
    aom_img_free(state->input);
    free(state);
}

static sulfur_status open_codec(void *user, bool encode, const sulfur_video_codec_configuration *config, void **output)
{
    (void)user;
    if (config->codec != SULFUR_VIDEO_CODEC_AV1 || config->max_width > 8192 || config->max_height > 8192 ||
        config->threads > 64) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    av1_state *state = calloc(1, sizeof(*state));
    if (!state) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    state->config = *config;
    state->encoding = encode;
    sulfur_status status = encode ? open_encoder(state) : open_decoder(state);
    if (status != SULFUR_STATUS_SUCCESS) {
        close_codec(state);
        return status;
    }
    *output = state;
    return SULFUR_STATUS_SUCCESS;
}

static void next_packet(av1_state *state)
{
    while ((state->output = aom_codec_get_cx_data(&state->codec, &state->iterator))) {
        if (state->output->kind == AOM_CODEC_CX_FRAME_PKT) {
            break;
        }
    }
}

static void copy_encoder_planes(av1_state *state, sulfur_video_plane planes[3], size_t plane_count)
{
    aom_image_t *image = state->input;
    for (size_t i = 0; i < plane_count; ++i) {
        if (i == 1 && plane_count == 2) {
            break;
        }
        for (size_t row = 0; row < planes[i].rows; ++row) {
            memcpy(image->planes[i] + row * (size_t)image->stride[i],
                (const uint8_t *)planes[i].data + row * planes[i].stride, planes[i].stride);
        }
    }
    if (plane_count == 2) {
        for (size_t row = 0; row < planes[1].rows; ++row) {
            const uint8_t *source = (const uint8_t *)planes[1].data + row * planes[1].stride;
            uint8_t *u = image->planes[1] + row * (size_t)image->stride[1];
            uint8_t *v = image->planes[2] + row * (size_t)image->stride[2];
            if (image->bit_depth == 8) {
                for (size_t i = 0; i < planes[1].stride / 2; ++i) {
                    u[i] = source[2 * i];
                    v[i] = source[2 * i + 1];
                }
            } else {
                const uint16_t *samples = (const uint16_t *)source;
                uint16_t *u10 = (uint16_t *)u, *v10 = (uint16_t *)v;
                for (size_t i = 0; i < planes[1].stride / 4; ++i) {
                    u10[i] = samples[2 * i] >> 6;
                    v10[i] = samples[2 * i + 1] >> 6;
                }
            }
        }
    }
}

static sulfur_status submit_frame(void *opaque, const sulfur_video_frame *frame)
{
    av1_state *state = opaque;
    if (state->output) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (state->failed || state->draining) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_video_frame_description *desc = sulfur_video_frame_get_description(frame);
    const sulfur_video_frame_description *expected = &state->config.frame;
    sulfur_video_plane planes[3];
    const size_t count = sulfur_video_frame_planes(frame, planes);
    if (!count || desc->width != expected->width || desc->height != expected->height ||
        desc->format != expected->format || desc->color.primaries != expected->color.primaries ||
        desc->color.transfer != expected->color.transfer || desc->color.matrix != expected->color.matrix ||
        desc->color.full_range != expected->color.full_range || desc->color.chroma_position != expected->color.chroma_position ||
        (state->submitted && desc->timestamp_ns <= state->last_timestamp)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t duration = desc->duration_ns ? desc->duration_ns :
        1000000000ULL * state->config.fps_denominator / state->config.fps_numerator;
    uint64_t tick = desc->timestamp_ns / 1000;
    if (state->submitted && tick <= state->last_tick) {
        tick = state->last_tick + 1;
    }
    if (!duration || duration > UINT64_MAX - desc->timestamp_ns || tick > INT64_MAX / 10) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    copy_encoder_planes(state, planes, count);
    if (desc->format == SULFUR_VIDEO_P010) {
        for (size_t row = 0; row < planes[0].rows; ++row) {
            uint16_t *samples = (uint16_t *)(state->input->planes[0] + row * (size_t)state->input->stride[0]);
            for (size_t i = 0; i < desc->width; ++i) {
                samples[i] >>= 6;
            }
        }
    }
    const uint64_t ticks = duration / 1000 + (duration % 1000 != 0);
    if (ticks > ULONG_MAX || ticks > (uint64_t)INT64_MAX / 10 - tick) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    aom_codec_err_t error = aom_codec_encode(&state->codec, state->input, (aom_codec_pts_t)tick, (unsigned long)ticks, 0);
    if (error != AOM_CODEC_OK) {
        state->failed = true;
        return aom_status(error);
    }
    state->timestamp = state->last_timestamp = desc->timestamp_ns;
    state->duration = duration;
    state->last_tick = tick;
    state->submitted = true;
    state->iterator = NULL;
    next_packet(state);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status receive_packet(void *opaque, sulfur_video_packet *packet)
{
    av1_state *state = opaque;
    if (!state->output) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const aom_codec_cx_pkt_t *output = state->output;
    if (output->data.frame.sz > state->config.max_packet_bytes) {
        state->failed = true;
        state->output = NULL;
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *packet = (sulfur_video_packet){
        .data = output->data.frame.buf, .size = output->data.frame.sz,
        .timestamp_ns = state->timestamp, .duration_ns = state->duration,
        .keyframe = (output->data.frame.flags & AOM_FRAME_IS_KEY) != 0,
    };
    next_packet(state);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status submit_packet(void *opaque, const sulfur_video_packet *packet)
{
    av1_state *state = opaque;
    if (state->decoded) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (state->failed || state->draining) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (packet->size > state->config.max_packet_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    aom_codec_stream_info_t info = {0};
    if (aom_codec_peek_stream_info(aom_codec_av1_dx(), packet->data, packet->size, &info) == AOM_CODEC_OK &&
        (info.w > state->config.max_width || info.h > state->config.max_height)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    aom_codec_err_t error = aom_codec_decode(&state->codec, packet->data, packet->size, NULL);
    if (error != AOM_CODEC_OK) {
        state->failed = true;
        return aom_status(error);
    }
    state->timestamp = packet->timestamp_ns;
    state->duration = packet->duration_ns;
    state->iterator = NULL;
    state->decoded = aom_codec_get_frame(&state->codec, &state->iterator);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status receive_frame(void *opaque, sulfur_video_frame **frame)
{
    av1_state *state = opaque;
    const aom_image_t *image = state->decoded;
    if (!image) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_video_pixel_format format;
    switch (image->fmt) {
        case AOM_IMG_FMT_I420: format = SULFUR_VIDEO_I420; break;
        case AOM_IMG_FMT_I422: format = SULFUR_VIDEO_I422; break;
        case AOM_IMG_FMT_I444: format = SULFUR_VIDEO_I444; break;
        case AOM_IMG_FMT_I42016: format = SULFUR_VIDEO_I010; break;
        case AOM_IMG_FMT_I42216: format = SULFUR_VIDEO_I210; break;
        case AOM_IMG_FMT_I44416: format = SULFUR_VIDEO_I410; break;
        default: return SULFUR_STATUS_UNSUPPORTED;
    }
    if (image->bit_depth != 8 && image->bit_depth != 10) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (image->d_w > state->config.max_width || image->d_h > state->config.max_height) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_video_frame_description desc = {
        .width = image->d_w, .height = image->d_h, .format = format,
        .color = {image->cp, image->tc, image->mc, image->csp, image->range == AOM_CR_FULL_RANGE},
        .timestamp_ns = state->timestamp, .duration_ns = state->duration,
    };
    sulfur_status status = sulfur_video_frame_create(&desc, state->config.max_frame_bytes, frame);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_video_plane planes[3];
    const size_t count = sulfur_video_frame_planes(*frame, planes);
    for (size_t i = 0; i < count; ++i) {
        for (size_t row = 0; row < planes[i].rows; ++row) {
            uint8_t *target = (uint8_t *)planes[i].data + row * planes[i].stride;
            if (i != 0 && image->monochrome) {
                if (image->bit_depth == 8) {
                    memset(target, 128, planes[i].stride);
                } else {
                    for (size_t sample = 0; sample < planes[i].stride / 2; ++sample) {
                        ((uint16_t *)target)[sample] = 512;
                    }
                }
            } else {
                memcpy(target, image->planes[i] + (ptrdiff_t)row * image->stride[i], planes[i].stride);
            }
        }
    }
    state->decoded = aom_codec_get_frame(&state->codec, &state->iterator);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status drain_codec(void *opaque)
{
    av1_state *state = opaque;
    if (state->failed || !state->initialized) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    if (state->output || state->decoded) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (state->draining) {
        return SULFUR_STATUS_SUCCESS;
    }
    state->draining = true;
    state->iterator = NULL;
    aom_codec_err_t error;
    if (state->encoding) {
        error = aom_codec_encode(&state->codec, NULL, 0, 0, 0);
        if (error == AOM_CODEC_OK) {
            next_packet(state);
        }
    } else {
        error = aom_codec_decode(&state->codec, NULL, 0, NULL);
        if (error == AOM_CODEC_OK) {
            state->decoded = aom_codec_get_frame(&state->codec, &state->iterator);
        }
    }
    state->failed = error != AOM_CODEC_OK;
    return aom_status(error);
}

static sulfur_status reset_decoder(void *opaque)
{
    av1_state *state = opaque;
    if (state->initialized) {
        aom_codec_destroy(&state->codec);
    }
    state->codec = (aom_codec_ctx_t){0};
    state->decoded = NULL;
    state->iterator = NULL;
    state->draining = false;
    sulfur_status status = open_decoder(state);
    state->failed = status != SULFUR_STATUS_SUCCESS;
    return status;
}

static sulfur_status av1_configuration(const void *obu, size_t bytes, void *data, size_t capacity, size_t *size)
{
    *size = 4;
    if (!data) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (capacity < *size) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    Av1Config config;
    if (get_av1config_from_obu(obu, bytes, 0, &config) || write_av1config(&config, capacity, size, data)) {
        *size = 0;
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_video_av1_prepend_configuration(sulfur_video_packet *packet, const void *configuration,
    size_t configuration_size, size_t maximum, void **owned);

sulfur_status sulfur_video_av1_prepend_configuration(sulfur_video_packet *packet, const void *configuration,
    size_t configuration_size, size_t maximum, void **owned)
{
    *owned = NULL;
    if (packet->size > maximum) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint8_t *data = packet->data;
    size_t delimiter_size = 0;
    for (size_t offset = 0; offset < packet->size;) {
        const size_t remaining = packet->size - offset;
        ObuHeader obu;
        size_t payload, header;
        if (aom_read_obu_header_and_size(data + offset, remaining, 0, &obu, &payload, &header) != AOM_CODEC_OK ||
            !header || header > remaining || payload > remaining - header) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        if (obu.type == OBU_SEQUENCE_HEADER) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (offset == 0 && obu.type == OBU_TEMPORAL_DELIMITER) {
            delimiter_size = header + payload;
        }
        offset += header + payload;
    }
    if (configuration_size > maximum - packet->size) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint8_t *combined = malloc(configuration_size + packet->size);
    if (combined == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(combined, data, delimiter_size);
    memcpy(combined + delimiter_size, configuration, configuration_size);
    memcpy(combined + delimiter_size + configuration_size, data + delimiter_size, packet->size - delimiter_size);
    packet->data = combined;
    packet->size += configuration_size;
    *owned = combined;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status encoder_configuration(void *opaque, void *data, size_t capacity, size_t *size)
{
    av1_state *state = opaque;
    if (data == NULL || capacity < 4) {
        return av1_configuration(NULL, 0, data, capacity, size);
    }
    aom_fixed_buf_t *headers = aom_codec_get_global_headers(&state->codec);
    if (headers == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = av1_configuration(headers->buf, headers->sz, data, capacity, size);
    free(headers->buf);
    free(headers);
    return status;
}

const sulfur_video_backend *sulfur_video_av1_software_backend(void)
{
    static const sulfur_video_backend backend = {
        .name = "libaom", .open = open_codec, .close = close_codec,
        .configuration = encoder_configuration, .submit_frame = submit_frame, .receive_packet = receive_packet, .drain = drain_codec,
        .submit_packet = submit_packet, .receive_frame = receive_frame, .reset = reset_decoder,
    };
    return &backend;
}

typedef struct av1_vulkan_decoder {
    av1_state parser;
    const sulfur_vulkan_av1_operations *backend;
    sulfur_device_context *devices;
    sulfur_vulkan_av1_session *session;
    SequenceHeader sequence;
    sulfur_video_packet packet;
    sulfur_video_frame *frames[MAX_NUM_SPATIAL_LAYERS];
    size_t first, count;
    sulfur_status status;
    bool draining, failed;
} av1_vulkan_decoder;

static void translate_sequence(const SequenceHeader *source, StdVideoAV1SequenceHeader *sequence,
    StdVideoAV1ColorConfig *color, StdVideoAV1TimingInfo *timing)
{
    *color = (StdVideoAV1ColorConfig){
        .flags = {.mono_chrome = source->monochrome, .color_range = source->color_range,
            .separate_uv_delta_q = source->separate_uv_delta_q,
            .color_description_present_flag = source->color_primaries != AOM_CICP_CP_UNSPECIFIED ||
                source->transfer_characteristics != AOM_CICP_TC_UNSPECIFIED ||
                source->matrix_coefficients != AOM_CICP_MC_UNSPECIFIED},
        .BitDepth = source->bit_depth, .subsampling_x = source->subsampling_x, .subsampling_y = source->subsampling_y,
        .color_primaries = (StdVideoAV1ColorPrimaries)source->color_primaries,
        .transfer_characteristics = (StdVideoAV1TransferCharacteristics)source->transfer_characteristics,
        .matrix_coefficients = (StdVideoAV1MatrixCoefficients)source->matrix_coefficients,
        .chroma_sample_position = (StdVideoAV1ChromaSamplePosition)source->chroma_sample_position,
    };
    *timing = (StdVideoAV1TimingInfo){
        .flags.equal_picture_interval = source->timing_info.equal_picture_interval,
        .num_units_in_display_tick = source->timing_info.num_units_in_display_tick,
        .time_scale = source->timing_info.time_scale,
        .num_ticks_per_picture_minus_1 = source->timing_info.num_ticks_per_picture ?
            source->timing_info.num_ticks_per_picture - 1 : 0,
    };
    *sequence = (StdVideoAV1SequenceHeader){
        .flags = {
            .still_picture = source->still_picture, .reduced_still_picture_header = source->reduced_still_picture_hdr,
            .use_128x128_superblock = source->sb_size == BLOCK_128X128,
            .enable_filter_intra = source->enable_filter_intra, .enable_intra_edge_filter = source->enable_intra_edge_filter,
            .enable_interintra_compound = source->enable_interintra_compound,
            .enable_masked_compound = source->enable_masked_compound, .enable_warped_motion = source->enable_warped_motion,
            .enable_dual_filter = source->enable_dual_filter, .enable_order_hint = source->order_hint_info.enable_order_hint,
            .enable_jnt_comp = source->order_hint_info.enable_dist_wtd_comp,
            .enable_ref_frame_mvs = source->order_hint_info.enable_ref_frame_mvs,
            .frame_id_numbers_present_flag = source->frame_id_numbers_present_flag,
            .enable_superres = source->enable_superres, .enable_cdef = source->enable_cdef,
            .enable_restoration = source->enable_restoration, .film_grain_params_present = source->film_grain_params_present,
            .timing_info_present_flag = source->timing_info_present,
            .initial_display_delay_present_flag = source->display_model_info_present_flag,
        },
        .seq_profile = (StdVideoAV1Profile)source->profile,
        .frame_width_bits_minus_1 = source->num_bits_width - 1,
        .frame_height_bits_minus_1 = source->num_bits_height - 1,
        .max_frame_width_minus_1 = source->max_frame_width - 1,
        .max_frame_height_minus_1 = source->max_frame_height - 1,
        .delta_frame_id_length_minus_2 = source->frame_id_numbers_present_flag ? source->delta_frame_id_length - 2 : 0,
        .additional_frame_id_length_minus_1 = source->frame_id_numbers_present_flag ?
            source->frame_id_length - source->delta_frame_id_length - 1 : 0,
        .order_hint_bits_minus_1 = source->order_hint_info.enable_order_hint ?
            source->order_hint_info.order_hint_bits_minus_1 : 0,
        .seq_force_integer_mv = source->force_integer_mv, .seq_force_screen_content_tools = source->force_screen_content_tools,
        .pColorConfig = color, .pTimingInfo = source->timing_info_present ? timing : NULL,
    };
}

static aom_codec_err_t submit_vulkan_picture(AV1Decoder *parser, const uint8_t *first, const uint8_t *last, void *user)
{
    av1_vulkan_decoder *state = user;
    const AV1_COMMON *cm = &parser->common;
    const SequenceHeader *header = cm->seq_params;
    const CurrentFrame *current = &cm->current_frame;
    const FeatureFlags *features = &cm->features;
    const CommonQuantParams *quant = &cm->quant_params;
    const CommonTileParams *tile = &cm->tiles;
    const bool existing = cm->show_existing_frame != 0;
    const bool show = cm->show_frame != 0 || existing;
    if (show && state->count == MAX_NUM_SPATIAL_LAYERS) {
        state->status = SULFUR_STATUS_INVALID_RANGE;
        return AOM_CODEC_MEM_ERROR;
    }
    if (state->session && memcmp(header, &state->sequence, offsetof(SequenceHeader, op_params))) {
        state->backend->destroy(state->session);
        state->session = NULL;
    }
    state->sequence = *header;
    StdVideoAV1SequenceHeader sequence;
    StdVideoAV1ColorConfig color;
    StdVideoAV1TimingInfo timing;
    translate_sequence(header, &sequence, &color, &timing);

    uint16_t columns[MAX_TILE_COLS + 1], rows[MAX_TILE_ROWS + 1];
    uint16_t widths[MAX_TILE_COLS], heights[MAX_TILE_ROWS];
    for (int i = 0; i <= tile->cols; ++i) {
        columns[i] = tile->col_start_sb[i] * header->mib_size;
        if (i < tile->cols) {
            widths[i] = tile->col_start_sb[i + 1] - tile->col_start_sb[i] - 1;
        }
    }
    for (int i = 0; i <= tile->rows; ++i) {
        rows[i] = tile->row_start_sb[i] * header->mib_size;
        if (i < tile->rows) {
            heights[i] = tile->row_start_sb[i + 1] - tile->row_start_sb[i] - 1;
        }
    }
    const StdVideoAV1TileInfo tiles = {.flags.uniform_tile_spacing_flag = tile->uniform_spacing,
        .TileCols = tile->cols, .TileRows = tile->rows, .context_update_tile_id = parser->context_update_tile_id,
        .tile_size_bytes_minus_1 = parser->tile_size_bytes != 0 ? parser->tile_size_bytes - 1 : 0,
        .pMiColStarts = columns, .pMiRowStarts = rows, .pWidthInSbsMinus1 = widths, .pHeightInSbsMinus1 = heights};
    const StdVideoAV1Quantization quantization = {
        .flags = {.using_qmatrix = quant->using_qmatrix,
            .diff_uv_delta = quant->u_dc_delta_q != quant->v_dc_delta_q || quant->u_ac_delta_q != quant->v_ac_delta_q},
        .base_q_idx = quant->base_qindex,
        .DeltaQYDc = quant->y_dc_delta_q, .DeltaQUDc = quant->u_dc_delta_q, .DeltaQUAc = quant->u_ac_delta_q,
        .DeltaQVDc = quant->v_dc_delta_q, .DeltaQVAc = quant->v_ac_delta_q,
        .qm_y = quant->qmatrix_level_y, .qm_u = quant->qmatrix_level_u, .qm_v = quant->qmatrix_level_v};
    StdVideoAV1Segmentation segmentation = {0};
    if (cm->seg.enabled) {
        for (size_t i = 0; i < STD_VIDEO_AV1_MAX_SEGMENTS; ++i) {
            segmentation.FeatureEnabled[i] = cm->seg.feature_mask[i];
            for (size_t j = 0; j < STD_VIDEO_AV1_SEG_LVL_MAX; ++j) {
                segmentation.FeatureData[i][j] = cm->seg.feature_data[i][j];
            }
        }
    }
    StdVideoAV1LoopFilter filter = {
        .flags = {.loop_filter_delta_enabled = cm->lf.mode_ref_delta_enabled,
            .loop_filter_delta_update = cm->lf.mode_ref_delta_update},
        .loop_filter_level = {cm->lf.filter_level[0], cm->lf.filter_level[1],
            cm->lf.filter_level_u, cm->lf.filter_level_v},
        .loop_filter_sharpness = cm->lf.sharpness_level};
    memcpy(filter.loop_filter_ref_deltas, cm->lf.ref_deltas, sizeof(filter.loop_filter_ref_deltas));
    memcpy(filter.loop_filter_mode_deltas, cm->lf.mode_deltas, sizeof(filter.loop_filter_mode_deltas));
    StdVideoAV1CDEF cdef = {.cdef_bits = cm->cdef_info.cdef_bits,
        .cdef_damping_minus_3 = cm->cdef_info.cdef_damping >= 3 ? cm->cdef_info.cdef_damping - 3 : 0};
    for (size_t i = 0; i < STD_VIDEO_AV1_MAX_CDEF_FILTER_STRENGTHS; ++i) {
        cdef.cdef_y_pri_strength[i] = cm->cdef_info.cdef_strengths[i] / 4;
        cdef.cdef_y_sec_strength[i] = cm->cdef_info.cdef_strengths[i] % 4;
        cdef.cdef_uv_pri_strength[i] = cm->cdef_info.cdef_uv_strengths[i] / 4;
        cdef.cdef_uv_sec_strength[i] = cm->cdef_info.cdef_uv_strengths[i] % 4;
    }
    StdVideoAV1LoopRestoration restoration = {0};
    for (size_t i = 0; i < STD_VIDEO_AV1_MAX_NUM_PLANES; ++i) {
        restoration.FrameRestorationType[i] = (StdVideoAV1FrameRestorationType)cm->rst_info[i].frame_restoration_type;
        restoration.LoopRestorationSize[i] = cm->rst_info[i].restoration_unit_size;
    }
    StdVideoAV1GlobalMotion motion = {0};
    for (int i = LAST_FRAME; i <= ALTREF_FRAME; ++i) {
        motion.GmType[i] = cm->global_motion[i].wmtype;
        memcpy(motion.gm_params[i], cm->global_motion[i].wmmat, sizeof(motion.gm_params[i]));
    }
    StdVideoDecodeAV1PictureInfo picture = {
        .flags = {
            .error_resilient_mode = features->error_resilient_mode, .disable_cdf_update = features->disable_cdf_update,
            .use_superres = av1_superres_scaled(cm),
            .render_and_frame_size_different = cm->render_width != cm->superres_upscaled_width ||
                cm->render_height != cm->superres_upscaled_height,
            .allow_screen_content_tools = features->allow_screen_content_tools,
            .is_filter_switchable = features->interp_filter == SWITCHABLE,
            .force_integer_mv = features->cur_frame_force_integer_mv,
            .frame_size_override_flag = parser->sulfur_size_override,
            .buffer_removal_time_present_flag = parser->buffer_removal_time_present,
            .allow_intrabc = features->allow_intrabc, .frame_refs_short_signaling = parser->sulfur_short_signaling,
            .allow_high_precision_mv = features->allow_high_precision_mv,
            .is_motion_mode_switchable = features->switchable_motion_mode, .use_ref_frame_mvs = features->allow_ref_frame_mvs,
            .disable_frame_end_update_cdf = features->refresh_frame_context == REFRESH_FRAME_CONTEXT_DISABLED,
            .allow_warped_motion = features->allow_warped_motion, .reduced_tx_set = features->reduced_tx_set_used,
            .reference_select = current->reference_mode == REFERENCE_MODE_SELECT,
            .skip_mode_present = current->skip_mode_info.skip_mode_flag,
            .delta_q_present = cm->delta_q_info.delta_q_present_flag,
            .delta_lf_present = cm->delta_q_info.delta_lf_present_flag, .delta_lf_multi = cm->delta_q_info.delta_lf_multi,
            .segmentation_enabled = cm->seg.enabled, .segmentation_update_map = cm->seg.update_map,
            .segmentation_temporal_update = cm->seg.temporal_update, .segmentation_update_data = cm->seg.update_data,
            .UsesLr = restoration.FrameRestorationType[0] || restoration.FrameRestorationType[1] ||
                restoration.FrameRestorationType[2],
            .usesChromaLr = restoration.FrameRestorationType[1] || restoration.FrameRestorationType[2],
            .apply_grain = cm->cur_frame->film_grain_params.apply_grain,
        },
        .frame_type = (StdVideoAV1FrameType)current->frame_type, .current_frame_id = cm->current_frame_id,
        .OrderHint = current->order_hint, .primary_ref_frame = features->primary_ref_frame,
        .refresh_frame_flags = current->refresh_frame_flags,
        .interpolation_filter = features->interp_filter == SWITCHABLE ? STD_VIDEO_AV1_INTERPOLATION_FILTER_SWITCHABLE :
            (StdVideoAV1InterpolationFilter)features->interp_filter,
        .TxMode = (StdVideoAV1TxMode)features->tx_mode,
        .delta_q_res = cm->delta_q_info.delta_q_res ? get_msb(cm->delta_q_info.delta_q_res) : 0,
        .delta_lf_res = cm->delta_q_info.delta_lf_res ? get_msb(cm->delta_q_info.delta_lf_res) : 0,
        .SkipModeFrame = {current->skip_mode_info.ref_frame_idx_0 + LAST_FRAME,
            current->skip_mode_info.ref_frame_idx_1 + LAST_FRAME},
        .coded_denom = av1_superres_scaled(cm) ? cm->superres_scale_denominator - SUPERRES_SCALE_DENOMINATOR_MIN : 0,
        .pTileInfo = &tiles, .pQuantization = &quantization, .pSegmentation = &segmentation,
        .pLoopFilter = &filter, .pCDEF = &cdef, .pLoopRestoration = &restoration, .pGlobalMotion = &motion};
    uint32_t offsets[MAX_TILES], sizes[MAX_TILES];
    const uint32_t tile_count = existing ? 0 : (uint32_t)(tile->rows * tile->cols);
    for (uint32_t i = 0; i < tile_count; ++i) {
        offsets[i] = (uint32_t)(parser->sulfur_tile_data[i] - first);
        sizes[i] = (uint32_t)parser->sulfur_tile_size[i];
    }
    const VkExtent2D extent = {cm->cur_frame->buf.y_crop_width, cm->cur_frame->buf.y_crop_height};
    sulfur_vulkan_av1_decode_picture input = {
        .sequence = &sequence, .picture = &picture, .bitstream = first, .bytes = (size_t)(last - first),
        .header_offset = (uint32_t)(parser->sulfur_header - first), .tile_count = tile_count,
        .tile_offsets = offsets, .tile_sizes = sizes, .coded = extent, .visible = extent,
        .show = show, .existing = existing, .existing_index = parser->sulfur_existing_index};
    memset(input.reference_indices, -1, sizeof(input.reference_indices));
    if (!existing && !frame_is_intra_only(cm)) {
        for (int i = LAST_FRAME; i <= ALTREF_FRAME; ++i) {
            const int map_index = cm->remapped_ref_idx[i - LAST_FRAME];
            input.reference_indices[i - LAST_FRAME] = map_index;
            const RefCntBuffer *reference = cm->ref_frame_map[map_index];
            picture.OrderHints[i] = reference ? reference->order_hint : 0;
            picture.expectedFrameId[i] = header->frame_id_numbers_present_flag ? cm->ref_frame_id[map_index] : 0;
        }
    }
    sulfur_video_frame *output = NULL;
    state->status = state->backend->decode(&state->session, state->devices, &state->parser.config, &input,
        &state->packet, &output);
    if (output) {
        state->frames[state->count++] = output;
    }
    return state->status == SULFUR_STATUS_SUCCESS ? AOM_CODEC_OK : AOM_CODEC_UNSUP_BITSTREAM;
}

static sulfur_status reset_vulkan_decoder(void *opaque)
{
    av1_vulkan_decoder *state = opaque;
    for (size_t i = state->first; i < state->count; ++i) {
        sulfur_video_frame_release(state->frames[i]);
    }
    state->first = state->count = 0;
    state->draining = false;
    state->backend->destroy(state->session);
    state->session = NULL;
    if (state->parser.initialized) {
        aom_codec_destroy(&state->parser.codec);
        state->parser.initialized = false;
    }
    state->parser.codec = (aom_codec_ctx_t){0};
    sulfur_status status = open_decoder(&state->parser);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = aom_status(aom_sulfur_set_picture_parser(&state->parser.codec, submit_vulkan_picture, state));
    }
    state->failed = status != SULFUR_STATUS_SUCCESS;
    return status;
}

static void close_vulkan_decoder(void *opaque)
{
    av1_vulkan_decoder *state = opaque;
    for (size_t i = state->first; i < state->count; ++i) {
        sulfur_video_frame_release(state->frames[i]);
    }
    state->backend->destroy(state->session);
    state->backend->release_devices(state->devices);
    if (state->parser.initialized) {
        aom_codec_destroy(&state->parser.codec);
    }
    free(state);
}

static sulfur_status open_vulkan_decoder(void *user, bool encode, const sulfur_video_codec_configuration *config, void **output)
{
    const sulfur_vulkan_av1_operations *backend = user;
    sulfur_device_context *devices = NULL;
    if (encode || config->codec != SULFUR_VIDEO_CODEC_AV1 || !backend->decode_available(&devices)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    av1_vulkan_decoder *state = calloc(1, sizeof(*state));
    if (!state) {
        backend->release_devices(devices);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    state->backend = backend;
    state->devices = devices;
    state->parser.config = *config;
    state->parser.config.threads = 1;
    const sulfur_status status = reset_vulkan_decoder(state);
    if (status != SULFUR_STATUS_SUCCESS) {
        close_vulkan_decoder(state);
        return status;
    }
    *output = state;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status submit_vulkan_packet(void *opaque, const sulfur_video_packet *packet)
{
    av1_vulkan_decoder *state = opaque;
    if (state->first != state->count) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (state->failed || state->draining) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (packet->size > state->parser.config.max_packet_bytes || packet->size > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    state->first = state->count = 0;
    state->packet = *packet;
    state->status = SULFUR_STATUS_SUCCESS;
    const aom_codec_err_t error = aom_codec_decode(&state->parser.codec, packet->data, packet->size, NULL);
    state->packet = (sulfur_video_packet){0};
    if (error != AOM_CODEC_OK) {
        for (size_t i = 0; i < state->count; ++i) {
            sulfur_video_frame_release(state->frames[i]);
        }
        state->count = 0;
        state->failed = true;
    }
    return state->status == SULFUR_STATUS_SUCCESS ? aom_status(error) : state->status;
}

static sulfur_status receive_vulkan_frame(void *opaque, sulfur_video_frame **frame)
{
    av1_vulkan_decoder *state = opaque;
    if (state->first == state->count) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *frame = state->frames[state->first++];
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status drain_vulkan_decoder(void *opaque)
{
    av1_vulkan_decoder *state = opaque;
    if (state->failed || !state->parser.initialized) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    if (state->first != state->count) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    state->draining = true;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status vulkan_encoder_configuration(void *state, void *data, size_t capacity, size_t *size)
{
    const sulfur_video_backend *backend = available_vulkan()->encoder;
    size_t sequence_size;
    sulfur_status status = backend->configuration(state, NULL, 0, &sequence_size);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (sequence_size > SIZE_MAX - 4 || (data && capacity < sequence_size + 4)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *size = sequence_size + 4;
    if (data) {
        uint8_t *bytes = data;
        status = backend->configuration(state, bytes + 4, capacity - 4, &sequence_size);
        if (status == SULFUR_STATUS_SUCCESS) {
            size_t prefix;
            status = av1_configuration(bytes + 4, sequence_size, bytes, 4, &prefix);
        }
    }
    return status;
}

sulfur_status sulfur_video_av1_context_create(sulfur_video_context **context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = NULL;
    sulfur_video_context *created = NULL;
    const sulfur_vulkan_av1_operations *vulkan = available_vulkan();
    const sulfur_video_backend decoder = {.name = "vulkan-av1-decode", .hardware = true, .user = (void *)vulkan,
        .open = open_vulkan_decoder, .close = close_vulkan_decoder, .submit_packet = submit_vulkan_packet,
        .receive_frame = receive_vulkan_frame, .drain = drain_vulkan_decoder, .reset = reset_vulkan_decoder};
    sulfur_status status = sulfur_video_context_create(3, &created);
    if (status == SULFUR_STATUS_SUCCESS && vulkan) {
        status = sulfur_video_context_register(created, &decoder);
    }
    if (status == SULFUR_STATUS_SUCCESS && vulkan) {
        sulfur_video_backend encoder = *vulkan->encoder;
        encoder.configuration = vulkan_encoder_configuration;
        status = sulfur_video_context_register(created, &encoder);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_video_context_register(created, sulfur_video_av1_software_backend());
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *context = created;
    } else {
        sulfur_video_context_destroy(created);
    }
    return status;
}

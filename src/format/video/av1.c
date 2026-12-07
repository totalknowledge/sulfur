#include <sulfur/format/video/av1.h>

#include <aom/aom_decoder.h>
#include <aom/aom_encoder.h>
#include <aom/aomcx.h>
#include <aom/aomdx.h>
#include <av1/common/obu_util.h>
#include <common/av1_config.h>

#include <limits.h>
#include <stdlib.h>
#include <string.h>

typedef struct av1_state {
    aom_codec_ctx_t codec;
    sulfur_video_codec_config config;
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
    const sulfur_video_codec_config *requested = &state->config;
    const sulfur_video_frame_desc *desc = &requested->frame;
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

static sulfur_status open_codec(void *user, bool encode, const sulfur_video_codec_config *config, void **output)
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
    const sulfur_video_frame_desc *desc = sulfur_video_frame_description(frame);
    const sulfur_video_frame_desc *expected = &state->config.frame;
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
    sulfur_video_frame_desc desc = {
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

sulfur_status sulfur_video_av1_context_create(sulfur_video_context **context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = NULL;
    sulfur_video_context *created = NULL;
    sulfur_status status = sulfur_video_context_create(1, &created);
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

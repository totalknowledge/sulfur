#include <sulfur/graphics_video.h>
#include <sulfur/compute.h>
#include "compute/compute_internal.h"

#include <stdlib.h>
#include <string.h>

#include "graphics_internal.h"
#include "graphics/video_spirv.h"

sulfur_status sulfur_video_frame_transfer_storage(const sulfur_video_frame *frame, void *destination);

typedef struct video_conversion {
    uint32_t width, height, chroma_width, chroma_height;
    uint32_t step_x, step_y, depth, full_range;
    uint32_t transfer, to_video, premultiplied, packed_input;
    float kr, kb;
} video_conversion;

struct sulfur_graphics_video {
    sulfur_graphics_context *context;
    sulfur_graphics_texture *texture;
    sulfur_compute_program *program;
    sulfur_compute_pipeline *pipeline;
    sulfur_buffer *input, *output;
    uint8_t *rgba;
    uint32_t width, height;
    size_t pixels;
};

static sulfur_status conversion_for(const sulfur_video_frame_description *desc, bool to_video, video_conversion *conversion)
{
    uint32_t depth = 8, step_x = 2, step_y = 2;
    switch (desc->format) {
        case SULFUR_VIDEO_I010: case SULFUR_VIDEO_P010: depth = 10; break;
        case SULFUR_VIDEO_I210: depth = 10; step_y = 1; break;
        case SULFUR_VIDEO_I410: depth = 10; step_x = 1; step_y = 1; break;
        case SULFUR_VIDEO_I422: step_y = 1; break;
        case SULFUR_VIDEO_I444: step_x = 1; step_y = 1; break;
        case SULFUR_VIDEO_I420: case SULFUR_VIDEO_NV12: break;
        default: return SULFUR_STATUS_UNSUPPORTED;
    }
    if (desc->color.primaries > 2 || desc->color.chroma_position != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    float kr, kb;
    switch (desc->color.matrix) {
        case 1: kr = 0.2126f; kb = 0.0722f; break;
        case 2: case 5: case 6: kr = 0.299f; kb = 0.114f; break;
        default: return SULFUR_STATUS_UNSUPPORTED;
    }
    switch (desc->color.transfer) {
        case 1: case 2: case 6: case 8: case 13: break;
        default: return SULFUR_STATUS_UNSUPPORTED;
    }
    *conversion = (video_conversion){
        .width = desc->width, .height = desc->height,
        .chroma_width = (desc->width + step_x - 1) / step_x, .chroma_height = (desc->height + step_y - 1) / step_y,
        .step_x = step_x, .step_y = step_y, .depth = depth, .full_range = desc->color.full_range,
        .transfer = desc->color.transfer, .to_video = to_video, .kr = kr, .kb = kb,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_video_create(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, sulfur_graphics_video **video)
{
    if (!context || !video || !width || !height || width > 8192 || height > 8192) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *video = NULL;
    sulfur_graphics_video *created = calloc(1, sizeof(*created));
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->width = width;
    created->height = height;
    created->pixels = (size_t)width * height;
    sulfur_device *device = NULL;
    sulfur_status status = sulfur_graphics_get_device(context, &device);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_video_destroy(created);
        return status;
    }
    const size_t buffer_bytes = created->pixels * 3 * sizeof(uint32_t);
    if (buffer_bytes > device->info->limits.max_storage_buffer_range) {
        sulfur_graphics_video_destroy(created);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    static const sulfur_compute_binding_description bindings[] = {
        {0, SULFUR_COMPUTE_STORAGE_BUFFER, SULFUR_COMPUTE_READ},
        {1, SULFUR_COMPUTE_STORAGE_BUFFER, SULFUR_COMPUTE_WRITE},
    };
    const sulfur_compute_program_description program = {
        .spirv = sulfur_graphics_video_spirv, .spirv_size = sizeof(sulfur_graphics_video_spirv),
        .entry_point = "main", .bindings = bindings, .binding_count = 2,
        .push_constant_size = sizeof(video_conversion), .local_size = {8, 8, 1},
    };
    const sulfur_buffer_description buffer = {
        .size = buffer_bytes, .usage = SULFUR_BUFFER_STORAGE,
        .preference = SULFUR_MEMORY_SHARED, .required.host_visible = true,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_compute_program_create(&program, &created->program);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_compute_prepare_on_device(created->program, device, &created->pipeline);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_buffer_create_on_device(device, &buffer, &created->input);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_buffer_create_on_device(device, &buffer, &created->output);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_video_destroy(created);
        return status;
    }
    *video = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_graphics_video_destroy(sulfur_graphics_video *video)
{
    if (video) {
        if (video->texture) {
            sulfur_graphics_texture_release(video->texture);
        }
        sulfur_buffer_destroy(video->output);
        sulfur_buffer_destroy(video->input);
        if (video->pipeline) {
            sulfur_compute_pipeline_destroy(video->pipeline);
        }
        if (video->program) {
            sulfur_compute_program_destroy(video->program);
        }
        free(video->rgba);
        free(video);
    }
}

static sulfur_status convert(sulfur_graphics_video *video, const video_conversion *conversion)
{
    const uint64_t packed = video->pixels * sizeof(uint32_t);
    const uint64_t planar = packed + 2ULL * conversion->chroma_width * conversion->chroma_height * sizeof(uint32_t);
    const sulfur_compute_buffer_binding bindings[] = {
        {.binding = 0, .buffer = video->input, .size = conversion->to_video ? packed : planar},
        {.binding = 1, .buffer = video->output, .size = conversion->to_video ? planar : packed},
    };
    const sulfur_compute_dispatch dispatch = {
        .bindings = bindings, .binding_count = 2, .push_constants = conversion, .push_constant_size = sizeof(*conversion),
        .workgroups = {(video->width + 7) / 8, (video->height + 7) / 8, 1},
    };
    return sulfur_compute_execute(video->pipeline, &dispatch, NULL);
}

static void transfer_planes(uint32_t *data, sulfur_video_plane planes[3], size_t count,
    const video_conversion *conversion, bool to_buffer)
{
    for (size_t i = 0; i < 3; ++i) {
        const bool interleaved = i && count == 2;
        const sulfur_video_plane *plane = &planes[interleaved ? 1 : i];
        const size_t width = i ? conversion->chroma_width : conversion->width;
        for (size_t y = 0; y < plane->rows; ++y) {
            uint8_t *row = (uint8_t *)plane->data + y * plane->stride;
            for (size_t x = 0; x < width; ++x) {
                const size_t sample = interleaved ? 2 * x + i - 1 : x;
                const unsigned shift = count == 2 ? 6 : 0;
                if (conversion->depth == 8) {
                    if (to_buffer) {
                        *data = row[sample];
                    } else {
                        row[sample] = (uint8_t)*data;
                    }
                } else if (to_buffer) {
                    *data = ((uint16_t *)row)[sample] >> shift;
                } else {
                    ((uint16_t *)row)[sample] = (uint16_t)(*data << shift);
                }
                ++data;
            }
        }
    }
}

sulfur_status sulfur_graphics_video_update(sulfur_graphics_video *video, const sulfur_video_frame *frame)
{
    const sulfur_video_frame_description *desc = sulfur_video_frame_get_description(frame);
    if (!video || !desc || desc->width != video->width || desc->height != video->height) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sulfur_video_frame_native(frame) && (desc->format == SULFUR_VIDEO_NV12 || desc->format == SULFUR_VIDEO_P010)) {
        video_conversion conversion;
        sulfur_status status = conversion_for(desc, false, &conversion);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_video_frame_transfer_storage(frame, video->input);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            conversion.packed_input = 1;
            status = convert(video, &conversion);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = graphics_texture_upload_rgba_buffer(video->context, video->width, video->height,
                    video->output, &video->texture);
            }
            return status;
        }
        if (status != SULFUR_STATUS_UNSUPPORTED) {
            return status;
        }
    }
    sulfur_video_plane planes[3];
    const size_t count = sulfur_video_frame_planes(frame, planes);
    if (!count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const uint8_t *rgba = planes[0].data;
    if (desc->format == SULFUR_VIDEO_RGB8 ||
        (desc->format == SULFUR_VIDEO_RGBA8 && planes[0].stride != (size_t)video->width * 4U)) {
        if (!video->rgba) {
            video->rgba = malloc(video->pixels * 4U);
            if (!video->rgba) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
        const uint8_t *pixels = planes[0].data;
        for (size_t y = 0; y < video->height; ++y) {
            const uint8_t *src = pixels + y * planes[0].stride;
            uint8_t *dst = video->rgba + y * video->width * 4U;
            if (desc->format == SULFUR_VIDEO_RGBA8) {
                memcpy(dst, src, (size_t)video->width * 4U);
            } else {
                for (size_t x = 0; x < video->width; ++x) {
                    memcpy(dst + x * 4U, src + x * 3U, 3U);
                    dst[x * 4U + 3U] = 255U;
                }
            }
        }
        rgba = video->rgba;
    } else if (desc->format != SULFUR_VIDEO_RGBA8) {
        video_conversion conversion;
        status = conversion_for(desc, false, &conversion);
        void *data;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_map(video->input, 0, (video->pixels +
                2ULL * conversion.chroma_width * conversion.chroma_height) * sizeof(uint32_t), SULFUR_MAP_WRITE, &data);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            transfer_planes(data, planes, count, &conversion, true);
            status = sulfur_buffer_unmap(video->input);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = convert(video, &conversion);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        return graphics_texture_upload_rgba_buffer(video->context, video->width, video->height,
            video->output, &video->texture);
    }
    if (!video->texture) {
        return sulfur_graphics_texture_create(video->context, video->width, video->height, rgba, &video->texture);
    }
    return sulfur_graphics_texture_update(video->texture,
        (sulfur_graphics_image_region){.width = video->width, .height = video->height}, rgba);
}

sulfur_graphics_texture *sulfur_graphics_video_texture(sulfur_graphics_video *video)
{
    return video ? video->texture : NULL;
}

sulfur_status sulfur_graphics_video_capture(sulfur_graphics_video *video,
    sulfur_graphics_target *target, sulfur_video_frame *destination)
{
    const sulfur_video_frame_description *desc = sulfur_video_frame_get_description(destination);
    sulfur_video_plane planes[3];
    const size_t count = sulfur_video_frame_planes(destination, planes);
    if (!video || !target || !desc || !count || desc->width != video->width || desc->height != video->height ||
        target->extent.width != video->width || target->extent.height != video->height || target->context != video->context) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    video_conversion conversion;
    sulfur_status status = conversion_for(desc, true, &conversion);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_target_copy_pixels(target, video->input, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        conversion.premultiplied = target->offscreen_texture->premultiplied;
        status = convert(video, &conversion);
    }
    void *data;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_buffer_map(video->output, 0, (video->pixels +
            2ULL * conversion.chroma_width * conversion.chroma_height) * sizeof(uint32_t), SULFUR_MAP_READ, &data);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        transfer_planes(data, planes, count, &conversion, false);
        status = sulfur_buffer_unmap(video->output);
    }
    return status;
}

static sulfur_status capture_source(void *context, void *target, sulfur_video_frame *frame)
{
    return sulfur_graphics_video_capture(context, target, frame);
}

sulfur_video_capture_source sulfur_graphics_video_capture_source(sulfur_graphics_video *video,
    sulfur_graphics_target *target)
{
    return (sulfur_video_capture_source){.capture = capture_source, .context = video, .target = target};
}

#include <sulfur/format/webm.h>
#include <sulfur/format/video/av1.h>
#include <sulfur/video_vulkan.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

static void print_device_capabilities(sulfur_device_context *context, size_t index)
{
    sulfur_device_information info;
    sulfur_vulkan_video_queues queues;
    if (sulfur_device_get(context, index, &info) != SULFUR_STATUS_SUCCESS ||
        sulfur_vulkan_video_discover(context, index, &queues) != SULFUR_STATUS_SUCCESS) {
        return;
    }
    printf("%s: AV1 decode queues 0x%" PRIx32 ", encode queues 0x%" PRIx32 "\n",
        info.name, queues.decode_queue_mask, queues.encode_queue_mask);
    for (unsigned encode = 0; encode < 2; ++encode) {
        for (unsigned deep = 0; deep < 2; ++deep) {
            const sulfur_vulkan_video_av1_profile profile = {
                .encode = encode != 0, .profile = STD_VIDEO_AV1_PROFILE_MAIN,
                .chroma = VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR,
                .depth = deep ? VK_VIDEO_COMPONENT_BIT_DEPTH_10_BIT_KHR : VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR,
            };
            sulfur_vulkan_video_av1_capabilities caps;
            sulfur_status status = sulfur_vulkan_video_get_av1(context, index, &profile, &caps);
            if (status == SULFUR_STATUS_SUCCESS) {
                printf("  %u-bit %s: %ux%u–%ux%u, %u DPB slots\n", deep ? 10 : 8, encode ? "encode" : "decode",
                    caps.video.minCodedExtent.width, caps.video.minCodedExtent.height,
                    caps.video.maxCodedExtent.width, caps.video.maxCodedExtent.height, caps.video.maxDpbSlots);
            } else if (status != SULFUR_STATUS_UNSUPPORTED) {
                fprintf(stderr, "AV1 profile query: %s\n", sulfur_status_string(status));
            }
        }
    }
}

int main(int argc, char **argv)
{
    if (argc > 2) {
        fprintf(stderr, "Usage: %s [INPUT.webm]\n", argv[0]);
        return EXIT_FAILURE;
    }
    if (argc == 2) {
        sulfur_webm_limits limits;
        sulfur_webm_limits_default(&limits);
        sulfur_webm_reader *reader;
        sulfur_status status = sulfur_webm_reader_open_file(argv[1], &limits, &reader);
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "%s: %s\n", argv[1], sulfur_status_string(status));
            return EXIT_FAILURE;
        }
        const sulfur_webm_information *info = sulfur_webm_reader_information(reader);
        printf("%zu tracks, duration %" PRIu64 " ns, timestamp scale %" PRIu64 " ns\n",
            info->track_count, info->duration_ns, info->timestamp_scale_ns);
        for (size_t i = 0; i < info->track_count; ++i) {
            const sulfur_webm_track *track = sulfur_webm_reader_track(reader, i);
            printf("Track %" PRIu64 ": ", track->number);
            if (track->codec == SULFUR_WEBM_AV1) {
                printf("AV1 %ux%u\n", track->width, track->height);
            } else if (track->codec == SULFUR_WEBM_OPUS) {
                printf("Opus %u channels, %u Hz, delay %" PRIu64 " ns, preroll %" PRIu64 " ns\n",
                    track->channels, track->sample_rate, track->codec_delay_ns, track->seek_preroll_ns);
            } else {
                puts("Unsupported codec");
            }
        }
        sulfur_webm_reader_destroy(reader);
    }
    sulfur_device_context *context;
    sulfur_status status = sulfur_device_init(&context);
    if (status == SULFUR_STATUS_SUCCESS) {
        size_t count;
        if (sulfur_device_count(context, &count) == SULFUR_STATUS_SUCCESS) {
            for (size_t i = 0; i < count; ++i) {
                print_device_capabilities(context, i);
            }
        }
        sulfur_device_destroy(context);
    } else {
        printf("Vulkan device discovery: %s\n", sulfur_status_string(status));
    }
    sulfur_video_context *video;
    status = sulfur_video_context_create(1, &video);
    if (status != SULFUR_STATUS_SUCCESS) {
        return EXIT_FAILURE;
    }
    status = sulfur_video_context_register(video, sulfur_video_av1_software_backend());
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_video_context_destroy(video);
        return EXIT_FAILURE;
    }
    sulfur_video_codec_configuration config;
    sulfur_video_codec_configuration_default(&config);
    sulfur_video_decoder *decoder;
    status = sulfur_video_decoder_create(video, &config, NULL, true, &decoder);
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("Selected decoder: %s\n", sulfur_video_decoder_backend(decoder));
        sulfur_video_decoder_destroy(decoder);
    }
    sulfur_video_context_destroy(video);
    return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
}

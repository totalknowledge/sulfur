#ifndef SULFUR_COMPUTE_INTERNAL_H
#define SULFUR_COMPUTE_INTERNAL_H

#include <sulfur/compute.h>
#include "memory/memory_internal.h"

#include <time.h>

uint32_t sulfur_spirv_find_entry(const uint32_t *words, size_t word_count,
    uint32_t execution_model, const char *entry_point);

struct sulfur_compute_program {
    uint64_t id;
    uint32_t *words;
    size_t word_count;
    char *entry_point;
    sulfur_compute_binding_description *bindings;
    uint32_t binding_count;
    uint32_t push_constant_size;
    uint32_t local_size[3];
    uint32_t shared_memory_bytes;
    sulfur_compute_capabilities required_features;
    uint32_t pipelines;
};

struct sulfur_compute_pipeline {
    sulfur_compute_program *program;
    sulfur_device *device;
    sulfur_compute_pipeline *prepared;
    VkDescriptorSetLayout descriptor_layout;
    VkPipelineLayout layout;
    VkPipeline handle;
    VkDescriptorPool *descriptor_pools;
    uint32_t descriptor_pool_count;
    VkDescriptorSet *descriptor_sets;
    uint32_t descriptor_set_capacity;
    uint32_t descriptor_set_cursor;
    uint32_t storage_binding_count;
    uint32_t uniform_binding_count;
    uint32_t executions;
    uint64_t submissions;
    uint32_t timestamp_bits;
    double timestamp_period;
};

struct sulfur_compute_placement;

struct sulfur_compute_execution {
    struct sulfur_compute_placement *placement;
    sulfur_device *device;
    sulfur_compute_pipeline **pipelines;
    uint32_t pipeline_count;
    sulfur_buffer **buffers;
    uint32_t buffer_count;
    uint32_t stage_count;
    uint32_t query_count;
    uint32_t timestamp_bits;
    double timestamp_period;
    bool measure_stages;
    double *stage_device_seconds;
    struct timespec submitted_at;
    sulfur_compute_timing timing;
    sulfur_status result;
    bool completed;
};

sulfur_status sulfur_compute_prepare_on_device(sulfur_compute_program *program, sulfur_device *device,
    sulfur_compute_pipeline **pipeline);
sulfur_status sulfur_compute_prepare_with_images(sulfur_compute_program *program, sulfur_device *device,
    VkDescriptorSetLayout image_layout, sulfur_compute_pipeline **pipeline);

typedef struct sulfur_compute_images {
    VkDescriptorSet descriptors;
    const VkImageMemoryBarrier *before, *after;
    uint32_t count;
} sulfur_compute_images;

sulfur_status sulfur_compute_submit_with_images(sulfur_compute_pipeline *pipeline, const sulfur_compute_dispatch *dispatch,
    const sulfur_compute_images *images, sulfur_compute_execution **execution);
sulfur_status sulfur_scheduler_place_batch(const sulfur_compute_batch *batch, sulfur_device_place_fn place,
    void *user, sulfur_device **device);

sulfur_status sulfur_compute_pipeline_acquire_set(sulfur_compute_pipeline *pipeline,
                                                  VkDescriptorSet *set_out,
                                                  bool *reused_out);

sulfur_status sulfur_compute_validate_placement(const sulfur_compute_program *program,
    const sulfur_compute_dispatch *dispatch, const sulfur_device *device, bool allow_foreign);
sulfur_status sulfur_compute_validate_dispatch(const sulfur_compute_pipeline *pipeline,
                                                const sulfur_compute_dispatch *dispatch);
double sulfur_compute_timestamp_seconds(uint64_t start, uint64_t end, uint32_t valid_bits,
                                         double period_nanoseconds);

#endif

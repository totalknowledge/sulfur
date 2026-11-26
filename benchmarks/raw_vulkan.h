#ifndef SULFUR_BENCH_RAW_VULKAN_H
#define SULFUR_BENCH_RAW_VULKAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct raw_vk_device_info {
    uint32_t index;
    char name[256];
    uint32_t device_type;
    bool supports_fp64;
    bool supports_int64;
    bool supports_timestamps;
    uint64_t device_local_bytes;
    uint64_t max_storage_range;
    uint32_t max_workgroups[3];
} raw_vk_device_info;

typedef struct raw_vk_context raw_vk_context;
typedef struct raw_vk_buffer raw_vk_buffer;
typedef struct raw_vk_pipeline raw_vk_pipeline;

typedef struct raw_vk_dispatch_step {
    raw_vk_pipeline *pipeline;
    raw_vk_buffer *const *buffers;
    uint32_t buffer_count;
    const void *push_constants;
    uint32_t push_constant_size;
    uint32_t workgroups[3];
} raw_vk_dispatch_step;

uint32_t raw_vk_enumerate_devices(raw_vk_device_info *out, uint32_t max_devices);
int32_t raw_vk_default_gpu_index(void);

bool raw_vk_create(int32_t gpu_index, bool require_fp64, raw_vk_context **out,
                   raw_vk_device_info *info_out, char *err, size_t err_size);
bool raw_vk_create_features(int32_t gpu_index, bool require_fp64, bool require_int64,
                            raw_vk_context **out, raw_vk_device_info *info_out,
                            char *err, size_t err_size);
void raw_vk_destroy(raw_vk_context *ctx);
const raw_vk_device_info *raw_vk_info(const raw_vk_context *ctx);

bool raw_vk_buffer_create(raw_vk_context *ctx, uint64_t size, bool device_local,
                          raw_vk_buffer **out);
void raw_vk_buffer_destroy(raw_vk_context *ctx, raw_vk_buffer *buf);

bool raw_vk_upload(raw_vk_context *ctx, raw_vk_buffer *dst, const void *src, uint64_t size,
                   double *elapsed_s);
bool raw_vk_readback(raw_vk_context *ctx, raw_vk_buffer *src, void *dst, uint64_t size,
                     double *elapsed_s);

bool raw_vk_pipeline_create(raw_vk_context *ctx, const void *spirv, size_t spirv_size,
                            uint32_t binding_count, uint32_t push_constant_size,
                            raw_vk_pipeline **out);
void raw_vk_pipeline_destroy(raw_vk_context *ctx, raw_vk_pipeline *pipe);

bool raw_vk_execute_steps(raw_vk_context *ctx, const raw_vk_dispatch_step *steps,
                          uint32_t step_count, double *host_s, double *device_s);

#endif

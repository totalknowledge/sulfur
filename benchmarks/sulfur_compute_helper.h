#ifndef SULFUR_BENCH_COMPUTE_HELPER_H
#define SULFUR_BENCH_COMPUTE_HELPER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sulfur/compute.h>

typedef struct sulfur_bench_compute sulfur_bench_compute;

typedef struct sulfur_bench_pipeline {
    sulfur_compute_program *program;
    sulfur_compute_pipeline *pipeline;
    uint32_t binding_count;
} sulfur_bench_pipeline;

typedef struct sulfur_bench_step {
    const sulfur_bench_pipeline *pipe;
    sulfur_buffer *const *buffers;
    const uint64_t *sizes;
    uint32_t buffer_count;
    const void *push_constants;
    uint32_t push_constant_size;
    uint32_t workgroups[3];
} sulfur_bench_step;

bool sulfur_bench_compute_create(int32_t gpu_index, bool require_fp64,
                                 sulfur_bench_compute **out, sulfur_device_information *info_out,
                                 char *err, size_t err_size);
bool sulfur_bench_compute_create_features(int32_t gpu_index, bool require_fp64,
                                          bool require_int64, sulfur_bench_compute **out,
                                          sulfur_device_information *info_out, char *err, size_t err_size);
void sulfur_bench_compute_destroy(sulfur_bench_compute *sc);
sulfur_device *sulfur_bench_compute_device(sulfur_bench_compute *sc);
const sulfur_device_information *sulfur_bench_compute_info(const sulfur_bench_compute *sc);

bool sulfur_bench_buffer_create(sulfur_bench_compute *sc, uint64_t size, sulfur_buffer **out);
bool sulfur_bench_upload(sulfur_bench_compute *sc, sulfur_buffer *dst, const void *src,
                         uint64_t size, double *elapsed_s);
bool sulfur_bench_readback(sulfur_bench_compute *sc, sulfur_buffer *src, void *dst,
                           uint64_t size, double *elapsed_s);

bool sulfur_bench_pipeline_create(sulfur_bench_compute *sc, const void *spirv, size_t spirv_size,
                                  const sulfur_compute_binding_description *bindings,
                                  uint32_t binding_count, uint32_t push_constant_size,
                                  const uint32_t local_size[3], uint32_t shared_mem_bytes,
                                  bool fp64, sulfur_bench_pipeline *out);
bool sulfur_bench_pipeline_create_features(sulfur_bench_compute *sc, const void *spirv,
                                           size_t spirv_size,
                                           const sulfur_compute_binding_description *bindings,
                                           uint32_t binding_count, uint32_t push_constant_size,
                                           const uint32_t local_size[3], uint32_t shared_mem_bytes,
                                           bool fp64, bool int64, sulfur_bench_pipeline *out);
void sulfur_bench_pipeline_destroy(sulfur_bench_pipeline *pipe);

bool sulfur_bench_execute_steps(const sulfur_bench_step *steps, uint32_t step_count,
                                double *host_s, double *device_s, bool *device_time_valid);

#endif

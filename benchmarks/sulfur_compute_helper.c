#define _POSIX_C_SOURCE 200809L
#include "compute/compute_internal.h"
#include "benchmarks/sulfur_compute_helper.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct sulfur_bench_compute {
    sulfur_device_context *ctx;
    sulfur_device *device;
    sulfur_device_information info;
    sulfur_buffer *upload_staging;
    uint64_t upload_cap;
    sulfur_buffer *readback_staging;
    uint64_t readback_cap;
};

static double sc_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1.0e-9;
}

bool sulfur_bench_compute_create(int32_t gpu_index, bool require_fp64,
                                 sulfur_bench_compute **out, sulfur_device_information *info_out,
                                 char *err, size_t err_size)
{
    return sulfur_bench_compute_create_features(gpu_index, require_fp64, false,
                                                out, info_out, err, err_size);
}

bool sulfur_bench_compute_create_features(int32_t gpu_index, bool require_fp64,
                                          bool require_int64, sulfur_bench_compute **out,
                                          sulfur_device_information *info_out, char *err, size_t err_size)
{
    if (out == NULL) {
        return false;
    }
    *out = NULL;
    sulfur_bench_compute *sc = calloc(1U, sizeof(*sc));
    if (sc == NULL) {
        if (err != NULL) {
            snprintf(err, err_size, "host allocation failed");
        }
        return false;
    }
    sulfur_status status = sulfur_device_init(&sc->ctx);
    if (status != SULFUR_STATUS_SUCCESS) {
        if (err != NULL) {
            snprintf(err, err_size, "sulfur_device_init: %s", sulfur_status_string(status));
        }
        free(sc);
        return false;
    }
    size_t count = 0U;
    status = sulfur_device_count(sc->ctx, &count);
    if (status != SULFUR_STATUS_SUCCESS || count == 0U) {
        if (err != NULL) {
            snprintf(err, err_size, "no Sulfur devices found");
        }
        sulfur_bench_compute_destroy(sc);
        return false;
    }
    size_t chosen = 0U;
    if (gpu_index >= 0) {
        if ((size_t)gpu_index >= count) {
            if (err != NULL) {
                snprintf(err, err_size, "GPU index %d out of range (%zu devices)",
                         gpu_index, count);
            }
            sulfur_bench_compute_destroy(sc);
            return false;
        }
        chosen = (size_t)gpu_index;
    } else {
        bool found = false;
        for (size_t i = 0U; i < count; ++i) {
            sulfur_device_information di;
            if (sulfur_device_get(sc->ctx, i, &di) == SULFUR_STATUS_SUCCESS &&
                di.type == SULFUR_DEVICE_TYPE_DISCRETE_GPU) {
                chosen = i;
                found = true;
                break;
            }
        }
        if (!found) {
            for (size_t i = 0U; i < count; ++i) {
                sulfur_device_information di;
                if (sulfur_device_get(sc->ctx, i, &di) == SULFUR_STATUS_SUCCESS &&
                    di.type == SULFUR_DEVICE_TYPE_INTEGRATED_GPU) {
                    chosen = i;
                    break;
                }
            }
        }
    }
    status = sulfur_device_get(sc->ctx, chosen, &sc->info);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_bench_compute_destroy(sc);
        return false;
    }
    if (require_fp64 && !sc->info.capabilities.float_64) {
        if (err != NULL) {
            snprintf(err, err_size, "device %zu (%s) lacks float64", chosen, sc->info.name);
        }
        sulfur_bench_compute_destroy(sc);
        return false;
    }
    if (require_int64 && !sc->info.capabilities.integer_64) {
        if (err != NULL) {
            snprintf(err, err_size, "device %zu (%s) lacks integer_64", chosen, sc->info.name);
        }
        sulfur_bench_compute_destroy(sc);
        return false;
    }
    const sulfur_compute_capabilities req = {
        .float_64 = require_fp64, .integer_64 = require_int64,
        .storage_buffer_integer_64 = require_int64,
    };
    status = sulfur_device_open(sc->ctx, chosen,
                                require_fp64 || require_int64 ? &req : NULL, &sc->device);
    if (status != SULFUR_STATUS_SUCCESS) {
        if (err != NULL) {
            snprintf(err, err_size, "sulfur_device_open: %s", sulfur_status_string(status));
        }
        sulfur_bench_compute_destroy(sc);
        return false;
    }
    if (info_out != NULL) {
        *info_out = sc->info;
    }
    *out = sc;
    return true;
}

void sulfur_bench_compute_destroy(sulfur_bench_compute *sc)
{
    if (sc == NULL) {
        return;
    }
    sulfur_buffer_destroy(sc->upload_staging);
    sulfur_buffer_destroy(sc->readback_staging);
    if (sc->device != NULL) {
        sulfur_device_close(sc->device);
    }
    if (sc->ctx != NULL) {
        sulfur_device_destroy(sc->ctx);
    }
    free(sc);
}

sulfur_device *sulfur_bench_compute_device(sulfur_bench_compute *sc)
{
    return sc != NULL ? sc->device : NULL;
}

const sulfur_device_information *sulfur_bench_compute_info(const sulfur_bench_compute *sc)
{
    return sc != NULL ? &sc->info : NULL;
}

bool sulfur_bench_buffer_create(sulfur_bench_compute *sc, uint64_t size, sulfur_buffer **out)
{
    if (sc == NULL || out == NULL || size == 0U) {
        return false;
    }
    const sulfur_buffer_description desc = {
        .size = size,
        .usage = SULFUR_BUFFER_STORAGE | SULFUR_BUFFER_TRANSFER_SOURCE |
                 SULFUR_BUFFER_TRANSFER_DESTINATION,
        .preference = SULFUR_MEMORY_DEVICE,
    };
    return sulfur_buffer_create_on_device(sc->device, &desc, out) == SULFUR_STATUS_SUCCESS;
}

bool sulfur_bench_upload(sulfur_bench_compute *sc, sulfur_buffer *dst, const void *src,
                         uint64_t size, double *elapsed_s)
{
    if (sc == NULL || dst == NULL || src == NULL) {
        return false;
    }
    sulfur_buffer_information info;
    if (sulfur_buffer_get_information(dst, &info) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    if (!info.memory.host_visible && sc->upload_cap < size) {
        sulfur_buffer_destroy(sc->upload_staging);
        sc->upload_staging = NULL;
        sc->upload_cap = 0U;
        const sulfur_buffer_description desc = {
            .size = size,
            .usage = SULFUR_BUFFER_TRANSFER_SOURCE,
            .preference = SULFUR_MEMORY_UPLOAD,
        };
        if (sulfur_buffer_create_on_device(sc->device, &desc, &sc->upload_staging) != SULFUR_STATUS_SUCCESS) {
            return false;
        }
        sc->upload_cap = size;
    }
    const double t0 = sc_now();
    sulfur_status status;
    if (info.memory.host_visible) {
        status = sulfur_buffer_write(dst, 0U, src, size);
    } else {
        status = sulfur_buffer_write(sc->upload_staging, 0U, src, size);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_copy(sc->upload_staging, 0U, dst, 0U, size);
        }
    }
    if (elapsed_s != NULL) {
        *elapsed_s += sc_now() - t0;
    }
    return status == SULFUR_STATUS_SUCCESS;
}

bool sulfur_bench_readback(sulfur_bench_compute *sc, sulfur_buffer *src, void *dst,
                           uint64_t size, double *elapsed_s)
{
    if (sc == NULL || src == NULL || dst == NULL) {
        return false;
    }
    sulfur_buffer_information info;
    if (sulfur_buffer_get_information(src, &info) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    if (!info.memory.host_visible && sc->readback_cap < size) {
        sulfur_buffer_destroy(sc->readback_staging);
        sc->readback_staging = NULL;
        sc->readback_cap = 0U;
        const sulfur_buffer_description desc = {
            .size = size,
            .usage = SULFUR_BUFFER_TRANSFER_DESTINATION,
            .preference = SULFUR_MEMORY_READBACK,
        };
        if (sulfur_buffer_create_on_device(sc->device, &desc, &sc->readback_staging) !=
            SULFUR_STATUS_SUCCESS) {
            return false;
        }
        sc->readback_cap = size;
    }
    const double t0 = sc_now();
    sulfur_status status;
    if (info.memory.host_visible) {
        status = sulfur_buffer_read(src, 0U, dst, size);
    } else {
        status = sulfur_buffer_copy(src, 0U, sc->readback_staging, 0U, size);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_read(sc->readback_staging, 0U, dst, size);
        }
    }
    if (elapsed_s != NULL) {
        *elapsed_s += sc_now() - t0;
    }
    return status == SULFUR_STATUS_SUCCESS;
}

bool sulfur_bench_pipeline_create(sulfur_bench_compute *sc, const void *spirv, size_t spirv_size,
                                  const sulfur_compute_binding_description *bindings,
                                  uint32_t binding_count, uint32_t push_constant_size,
                                  const uint32_t local_size[3], uint32_t shared_mem_bytes,
                                  bool fp64, sulfur_bench_pipeline *out)
{
    return sulfur_bench_pipeline_create_features(sc, spirv, spirv_size, bindings,
                                                  binding_count, push_constant_size,
                                                  local_size, shared_mem_bytes,
                                                  fp64, false, out);
}

bool sulfur_bench_pipeline_create_features(sulfur_bench_compute *sc, const void *spirv,
                                           size_t spirv_size,
                                           const sulfur_compute_binding_description *bindings,
                                           uint32_t binding_count, uint32_t push_constant_size,
                                           const uint32_t local_size[3], uint32_t shared_mem_bytes,
                                           bool fp64, bool int64, sulfur_bench_pipeline *out)
{
    if (sc == NULL || out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    const sulfur_compute_program_description desc = {
        .spirv = spirv,
        .spirv_size = spirv_size,
        .entry_point = "main",
        .bindings = bindings,
        .binding_count = binding_count,
        .push_constant_size = push_constant_size,
        .local_size = {local_size[0], local_size[1], local_size[2]},
        .shared_memory_bytes = shared_mem_bytes,
        .required_features = {
            .float_64 = fp64, .integer_64 = int64,
            .storage_buffer_integer_64 = int64,
        },
    };
    if (sulfur_compute_program_create(&desc, &out->program) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    if (sulfur_compute_prepare_on_device(out->program, sc->device, &out->pipeline) != SULFUR_STATUS_SUCCESS) {
        sulfur_compute_program_destroy(out->program);
        out->program = NULL;
        return false;
    }
    out->binding_count = binding_count;
    return true;
}

void sulfur_bench_pipeline_destroy(sulfur_bench_pipeline *pipe)
{
    if (pipe == NULL) {
        return;
    }
    if (pipe->pipeline != NULL) {
        sulfur_compute_pipeline_destroy(pipe->pipeline);
    }
    if (pipe->program != NULL) {
        sulfur_compute_program_destroy(pipe->program);
    }
    memset(pipe, 0, sizeof(*pipe));
}

bool sulfur_bench_execute_steps(const sulfur_bench_step *steps, uint32_t step_count,
                                double *host_s, double *device_s, bool *device_time_valid)
{
    if (steps == NULL || step_count == 0U) {
        return false;
    }
    sulfur_compute_stage *stages = calloc(step_count, sizeof(*stages));
    sulfur_compute_buffer_binding (*binds)[8] = calloc(step_count, sizeof(*binds));
    if (stages == NULL || binds == NULL) {
        free(stages);
        free(binds);
        return false;
    }
    for (uint32_t s = 0U; s < step_count; ++s) {
        const sulfur_bench_step *step = &steps[s];
        if (step->pipe == NULL || step->pipe->pipeline == NULL || step->buffer_count > 8U) {
            free(stages);
            free(binds);
            return false;
        }
        for (uint32_t i = 0U; i < step->buffer_count; ++i) {
            binds[s][i] = (sulfur_compute_buffer_binding){
                .binding = i,
                .buffer = step->buffers[i],
                .offset = 0U,
                .size = step->sizes[i],
            };
        }
        stages[s] = (sulfur_compute_stage){
            .pipeline = step->pipe->pipeline,
            .dispatch = {
                .bindings = binds[s],
                .binding_count = step->buffer_count,
                .push_constants = step->push_constants,
                .push_constant_size = step->push_constant_size,
                .workgroups = {step->workgroups[0], step->workgroups[1], step->workgroups[2]},
            },
            .dependencies = s == 0U ? SULFUR_COMPUTE_DEPENDENCY_NONE
                                    : SULFUR_COMPUTE_DEPENDENCY_ALL,
        };
    }
    const sulfur_compute_batch batch = {
        .stages = stages,
        .stage_count = step_count,
        .measure_stages = false,
    };
    sulfur_compute_timing timing = {0};
    const sulfur_status st = sulfur_compute_execute_batch(&batch, &timing);
    free(stages);
    free(binds);
    if (st != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    if (host_s != NULL) {
        *host_s += timing.complete_host_seconds;
    }
    if (device_s != NULL && timing.device_time_available) {
        *device_s += timing.device_seconds;
    }
    if (device_time_valid != NULL) {
        *device_time_valid = timing.device_time_available;
    }
    return true;
}

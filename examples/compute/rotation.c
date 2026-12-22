#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <sulfur/compute.h>
#include "compute/compute_internal.h"
#include "platform/platform_internal.h"

#include "examples/compute/rotation_fp32.inc"
#include "examples/compute/rotation_fp64.inc"

enum { ROTATION_AUTOMATIC_DEVICE = -1, ROTATION_ALL_DEVICES = -2 };

typedef struct rotation_options {
    uint32_t matrices;
    uint32_t iterations;
    uint32_t repeat;
    bool fp64;
    char axis;
    double angle;
    int selected_device;
} rotation_options;

typedef struct rotation_data {
    rotation_options options;
    double rotation[9];
    void *input;
    void *output;
    uint64_t bytes;
    size_t stride;
} rotation_data;

typedef struct rotation_device {
    size_t index;
    char name[256];
    sulfur_device *device;
    sulfur_compute_pipeline *pipeline;
    sulfur_buffer *input;
    sulfur_buffer *output;
    double individual_total;
    double individual_compute;
    double throughput;
    double initialization;
} rotation_device;

typedef struct rotation_sample {
    double upload;
    double host_compute;
    double device_compute;
    double readback;
    double total;
    bool device_time_available;
} rotation_sample;

typedef struct rotation_push_f32 {
    uint32_t count;
    uint32_t iterations;
    float rotation[9];
} rotation_push_f32;

typedef struct rotation_push_f64 {
    uint32_t count;
    uint32_t iterations;
    double rotation[9];
} rotation_push_f64;

static double rotation_now(void)
{
    struct timespec now;
    if (sulfur_monotonic_time(&now) != 0) {
        return NAN;
    }
    return (double)now.tv_sec + (double)now.tv_nsec / 1.0e9;
}

static bool rotation_parse_u32(const char *text, uint32_t *value)
{
    if (text == NULL || text[0] == '\0' || text[0] == '-') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    unsigned long long parsed = strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || parsed == 0U || parsed > UINT32_MAX) {
        return false;
    }
    *value = (uint32_t)parsed;
    return true;
}

static double rotation_median(double *values, uint32_t count)
{
    for (uint32_t i = 1U; i < count; ++i) {
        const double value = values[i];
        uint32_t j = i;
        while (j > 0U && values[j - 1U] > value) {
            values[j] = values[j - 1U];
            --j;
        }
        values[j] = value;
    }
    return count % 2U != 0U ? values[count / 2U] :
           (values[count / 2U - 1U] + values[count / 2U]) / 2.0;
}

static bool rotation_verify(const rotation_data *data, uint32_t start, uint32_t count)
{
    if (count == 0U) {
        return false;
    }
    const uint32_t sample_count = count < 17U ? count : 17U;
    for (uint32_t sample = 0U; sample < sample_count; ++sample) {
        const uint32_t matrix_index = start + (uint32_t)(((uint64_t)(count - 1U) * sample) /
                                                          (sample_count - 1U == 0U ? 1U :
                                                           sample_count - 1U));
        double matrix[9];
        for (uint32_t element = 0U; element < 9U; ++element) {
            const size_t position = (size_t)matrix_index * 9U + element;
            matrix[element] = data->options.fp64 ? ((double *)data->input)[position] :
                              (double)((float *)data->input)[position];
        }
        for (uint32_t iteration = 0U; iteration < data->options.iterations; ++iteration) {
            double next[9];
            for (uint32_t row = 0U; row < 3U; ++row) {
                for (uint32_t column = 0U; column < 3U; ++column) {
                    next[row * 3U + column] =
                        data->rotation[row * 3U + 0U] * matrix[0U * 3U + column] +
                        data->rotation[row * 3U + 1U] * matrix[1U * 3U + column] +
                        data->rotation[row * 3U + 2U] * matrix[2U * 3U + column];
                }
            }
            memcpy(matrix, next, sizeof(matrix));
        }
        for (uint32_t element = 0U; element < 9U; ++element) {
            const size_t position = (size_t)matrix_index * 9U + element;
            const double actual = data->options.fp64 ? ((double *)data->output)[position] :
                                  (double)((float *)data->output)[position];
            const double absolute_tolerance = data->options.fp64
                ? 1.0e-10 + (double)data->options.iterations * 1.0e-12
                : 2.0e-4 + (double)data->options.iterations * 5.0e-7;
            const double relative_tolerance = data->options.fp64 ? 1.0e-9 : 1.0e-4;
            if (!isfinite(actual) ||
                fabs(actual - matrix[element]) > absolute_tolerance +
                relative_tolerance * fabs(matrix[element])) {
                fprintf(stderr, "Verification failed at matrix %u, element %u: %.12g vs %.12g\n",
                        matrix_index, element, actual, matrix[element]);
                return false;
            }
        }
    }
    return true;
}

static sulfur_status rotation_submit(rotation_device *device, const rotation_data *data,
                                      uint32_t count, uint32_t iterations,
                                      sulfur_compute_execution **execution)
{
    const sulfur_compute_buffer_binding bindings[2] = {
        {.binding = 0U, .buffer = device->input, .offset = 0U,
         .size = (uint64_t)count * data->stride},
        {.binding = 1U, .buffer = device->output, .offset = 0U,
         .size = (uint64_t)count * data->stride},
    };
    rotation_push_f32 push32 = {.count = count, .iterations = iterations};
    rotation_push_f64 push64 = {.count = count, .iterations = iterations};
    for (uint32_t i = 0U; i < 9U; ++i) {
        push32.rotation[i] = (float)data->rotation[i];
        push64.rotation[i] = data->rotation[i];
    }
    const sulfur_compute_dispatch dispatch = {
        .bindings = bindings,
        .binding_count = 2U,
        .push_constants = data->options.fp64 ? (const void *)&push64 : (const void *)&push32,
        .push_constant_size = data->options.fp64 ? sizeof(push64) : sizeof(push32),
        .workgroups = {count / 64U + (count % 64U != 0U), 1U, 1U},
    };
    return sulfur_compute_submit(device->pipeline, &dispatch, execution);
}

static bool rotation_release_devices(rotation_device *devices, size_t count)
{
    bool passed = true;
    for (size_t i = 0U; i < count; ++i) {
        sulfur_buffer_destroy(devices[i].output);
        sulfur_buffer_destroy(devices[i].input);
        if (devices[i].device != NULL) {
            sulfur_memory_stats stats;
            if (sulfur_device_memory_stats(devices[i].device, &stats) != SULFUR_STATUS_SUCCESS ||
                stats.active_buffers != 0U || stats.active_allocations != 0U) {
                passed = false;
            }
        }
        if (devices[i].pipeline != NULL) {
            passed = sulfur_compute_pipeline_destroy(devices[i].pipeline) ==
                     SULFUR_STATUS_SUCCESS && passed;
        }
        if (devices[i].device != NULL) {
            passed = sulfur_device_close(devices[i].device) == SULFUR_STATUS_SUCCESS && passed;
        }
    }
    return passed;
}

static bool rotation_individual(rotation_device *device, rotation_data *data,
                                rotation_sample *samples, double *scratch)
{
    sulfur_status status = sulfur_buffer_write(device->input, 0U, data->input, data->bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s: warm-up upload: %s\n", device->name, sulfur_status_string(status));
        return false;
    }
    sulfur_compute_execution *execution = NULL;
    status = rotation_submit(device, data, data->options.matrices, 1U, &execution);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_compute_execution_destroy(execution);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s: warm-up: %s\n", device->name, sulfur_status_string(status));
        return false;
    }
    bool device_time_available = true;
    for (uint32_t repeat = 0U; repeat < data->options.repeat; ++repeat) {
        const double start = rotation_now();
        status = sulfur_buffer_write(device->input, 0U, data->input, data->bytes);
        const double uploaded = rotation_now();
        if (status == SULFUR_STATUS_SUCCESS) {
            status = rotation_submit(device, data, data->options.matrices,
                                     data->options.iterations, &execution);
        }
        sulfur_compute_timing timing = {0};
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_compute_wait(execution, &timing);
            const sulfur_status cleanup = sulfur_compute_execution_destroy(execution);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = cleanup;
            }
            execution = NULL;
        }
        const double computed = rotation_now();
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_read(device->output, 0U, data->output, data->bytes);
        }
        const double finished = rotation_now();
        if (status != SULFUR_STATUS_SUCCESS || !rotation_verify(data, 0U, data->options.matrices) ||
            !isfinite(start) || !isfinite(uploaded) || !isfinite(computed) ||
            !isfinite(finished)) {
            fprintf(stderr, "%s: measured execution failed: %s\n", device->name,
                    sulfur_status_string(status));
            return false;
        }
        samples[repeat] = (rotation_sample){
            .upload = uploaded - start,
            .host_compute = timing.host_seconds,
            .device_compute = timing.device_seconds,
            .readback = finished - computed,
            .total = finished - start,
            .device_time_available = timing.device_time_available,
        };
        device_time_available &= timing.device_time_available;
    }
    for (uint32_t i = 0U; i < data->options.repeat; ++i) {
        scratch[i] = samples[i].upload;
    }
    const double upload = rotation_median(scratch, data->options.repeat);
    for (uint32_t i = 0U; i < data->options.repeat; ++i) {
        scratch[i] = samples[i].host_compute;
    }
    device->individual_compute = rotation_median(scratch, data->options.repeat);
    for (uint32_t i = 0U; i < data->options.repeat; ++i) {
        scratch[i] = samples[i].readback;
    }
    const double readback = rotation_median(scratch, data->options.repeat);
    for (uint32_t i = 0U; i < data->options.repeat; ++i) {
        scratch[i] = samples[i].total;
    }
    device->individual_total = rotation_median(scratch, data->options.repeat);
    device->throughput = (double)data->options.matrices * data->options.iterations /
                         device->individual_compute;
    if (device->device != NULL) {
        printf("\nDevice %zu (%s)\n", device->index, device->name);
    } else {
        printf("\n%s\n", device->name);
    }
    printf("Device, pipeline and buffer initialization: %.6f s\n", device->initialization);
    printf("Upload: %.6f s\nHost execution: %.6f s\nReadback: %.6f s\n",
           upload, device->individual_compute, readback);
    if (device_time_available) {
        for (uint32_t i = 0U; i < data->options.repeat; ++i) {
            scratch[i] = samples[i].device_compute;
        }
        printf("Device execution: %.6f s\n", rotation_median(scratch, data->options.repeat));
    } else {
        puts("Device execution: unavailable (timestamp queries unsupported)");
    }
    printf("End-to-end: %.6f s\n", device->individual_total);
    printf("Compute rotations/sec: %.3f\nEnd-to-end rotations/sec: %.3f\n",
           device->throughput,
           (double)data->options.matrices * data->options.iterations / device->individual_total);
    puts("Verification: Passed");
    return true;
}

static bool rotation_combined(rotation_device *devices, size_t count, rotation_data *data,
                              bool weighted, rotation_sample *samples, double *scratch,
                              double fastest_total)
{
    uint32_t *partition = calloc(count, sizeof(*partition));
    uint32_t *offsets = calloc(count, sizeof(*offsets));
    sulfur_compute_execution **executions = calloc(count, sizeof(*executions));
    if (partition == NULL || offsets == NULL || executions == NULL) {
        free(partition);
        free(offsets);
        free(executions);
        return false;
    }
    if (!weighted) {
        for (size_t i = 0U; i < count; ++i) {
            partition[i] = data->options.matrices / (uint32_t)count +
                           (i < data->options.matrices % (uint32_t)count ? 1U : 0U);
        }
    } else {
        double throughput_total = 0.0;
        for (size_t i = 0U; i < count; ++i) {
            throughput_total += devices[i].throughput;
        }
        uint32_t allocated = 0U;
        for (size_t i = 0U; i + 1U < count; ++i) {
            const double share = (double)(data->options.matrices - (uint32_t)count) *
                                 devices[i].throughput / throughput_total;
            partition[i] = 1U + (uint32_t)share;
            allocated += partition[i];
        }
        partition[count - 1U] = data->options.matrices - allocated;
    }
    for (size_t i = 1U; i < count; ++i) {
        offsets[i] = offsets[i - 1U] + partition[i - 1U];
    }
    printf("\nCombined: %s Distribution\n-----------------------------\n",
           weighted ? "Weighted" : "Equal");
    for (size_t i = 0U; i < count; ++i) {
        printf("%s: %u matrices\n", devices[i].name, partition[i]);
    }
    bool passed = true;
    for (uint32_t repeat = 0U; repeat < data->options.repeat; ++repeat) {
        const double start = rotation_now();
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        for (size_t i = 0U; i < count; ++i) {
            const uint64_t bytes = (uint64_t)partition[i] * data->stride;
            status = sulfur_buffer_write(devices[i].input, 0U,
                                         (const char *)data->input + (size_t)offsets[i] * data->stride,
                                         bytes);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
        const double uploaded = rotation_now();
        if (status == SULFUR_STATUS_SUCCESS) {
            for (size_t i = 0U; i < count; ++i) {
                status = rotation_submit(&devices[i], data, partition[i],
                                         data->options.iterations, &executions[i]);
                if (status != SULFUR_STATUS_SUCCESS) {
                    break;
                }
            }
        }
        bool device_time_available = true;
        double max_device_time = 0.0;
        for (size_t i = 0U; i < count; ++i) {
            if (executions[i] != NULL) {
                sulfur_compute_timing timing = {0};
                const sulfur_status waited = sulfur_compute_wait(executions[i], &timing);
                const sulfur_status cleanup = sulfur_compute_execution_destroy(executions[i]);
                executions[i] = NULL;
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = waited != SULFUR_STATUS_SUCCESS ? waited : cleanup;
                }
                device_time_available &= timing.device_time_available;
                if (timing.device_seconds > max_device_time) {
                    max_device_time = timing.device_seconds;
                }
            }
        }
        const double computed = rotation_now();
        if (status == SULFUR_STATUS_SUCCESS) {
            for (size_t i = 0U; i < count; ++i) {
                const uint64_t bytes = (uint64_t)partition[i] * data->stride;
                status = sulfur_buffer_read(devices[i].output, 0U,
                                            (char *)data->output + (size_t)offsets[i] * data->stride,
                                            bytes);
                if (status != SULFUR_STATUS_SUCCESS) {
                    break;
                }
            }
        }
        const double finished = rotation_now();
        if (status != SULFUR_STATUS_SUCCESS ||
            !rotation_verify(data, 0U, data->options.matrices) ||
            !isfinite(start) || !isfinite(uploaded) || !isfinite(computed) ||
            !isfinite(finished)) {
            fprintf(stderr, "Combined execution failed: %s\n", sulfur_status_string(status));
            passed = false;
            break;
        }
        samples[repeat] = (rotation_sample){
            .upload = uploaded - start,
            .host_compute = computed - uploaded,
            .device_compute = max_device_time,
            .readback = finished - computed,
            .total = finished - start,
            .device_time_available = device_time_available,
        };
    }
    if (passed) {
        for (uint32_t i = 0U; i < data->options.repeat; ++i) {
            scratch[i] = samples[i].total;
        }
        const double total = rotation_median(scratch, data->options.repeat);
        for (uint32_t i = 0U; i < data->options.repeat; ++i) {
            scratch[i] = samples[i].host_compute;
        }
        const double compute = rotation_median(scratch, data->options.repeat);
        for (uint32_t i = 0U; i < data->options.repeat; ++i) {
            scratch[i] = samples[i].upload;
        }
        const double upload = rotation_median(scratch, data->options.repeat);
        for (uint32_t i = 0U; i < data->options.repeat; ++i) {
            scratch[i] = samples[i].readback;
        }
        const double readback = rotation_median(scratch, data->options.repeat);
        printf("Upload: %.6f s\nHost execution: %.6f s\nReadback: %.6f s\n",
               upload, compute, readback);
        bool available = true;
        for (uint32_t i = 0U; i < data->options.repeat; ++i) {
            available &= samples[i].device_time_available;
            scratch[i] = samples[i].device_compute;
        }
        if (available) {
            printf("Slowest device execution: %.6f s\n",
                   rotation_median(scratch, data->options.repeat));
        } else {
            puts("Device execution: unavailable (timestamp queries unsupported)");
        }
        printf("End-to-end: %.6f s\nAggregate rotations/sec: %.3f\n",
               total, (double)data->options.matrices * data->options.iterations / total);
        printf("Speedup over fastest individual device: %.3fx\nVerification: Passed\n",
               fastest_total / total);
    }
    free(executions);
    free(offsets);
    free(partition);
    return passed;
}

int main(int argc, char **argv)
{
    rotation_data data = {
        .options = {
            .matrices = 262144U,
            .iterations = 1024U,
            .repeat = 1U,
            .axis = 'Z',
            .angle = 0.01,
            .selected_device = ROTATION_AUTOMATIC_DEVICE,
        },
    };
    for (int i = 1; i < argc; ++i) {
        if (i + 1 >= argc) {
            fprintf(stderr, "Missing value for %s\n", argv[i]);
            return 1;
        }
        const char *option = argv[i++];
        const char *value = argv[i];
        if (strcmp(option, "--matrices") == 0) {
            if (!rotation_parse_u32(value, &data.options.matrices)) {
                return 1;
            }
        } else if (strcmp(option, "--iterations") == 0) {
            if (!rotation_parse_u32(value, &data.options.iterations)) {
                return 1;
            }
        } else if (strcmp(option, "--repeat") == 0) {
            if (!rotation_parse_u32(value, &data.options.repeat)) {
                return 1;
            }
        } else if (strcmp(option, "--precision") == 0) {
            if (strcmp(value, "fp32") == 0) {
                data.options.fp64 = false;
            } else if (strcmp(value, "fp64") == 0) {
                data.options.fp64 = true;
            } else {
                return 1;
            }
        } else if (strcmp(option, "--axis") == 0) {
            if (strlen(value) != 1U || strchr("XYZxyz", value[0]) == NULL) {
                return 1;
            }
            data.options.axis = value[0] >= 'a' ? (char)(value[0] - 'a' + 'A') : value[0];
        } else if (strcmp(option, "--angle") == 0) {
            errno = 0;
            char *end = NULL;
            data.options.angle = strtod(value, &end);
            if (errno != 0 || end == value || *end != '\0' || !isfinite(data.options.angle)) {
                return 1;
            }
        } else if (strcmp(option, "--device") == 0) {
            if (strcmp(value, "all") == 0) {
                data.options.selected_device = ROTATION_ALL_DEVICES;
                continue;
            }
            uint32_t index = 0U;
            if (!rotation_parse_u32(value, &index) && strcmp(value, "0") != 0) {
                return 1;
            }
            if (index > INT32_MAX) {
                return 1;
            }
            data.options.selected_device = (int)index;
        } else {
            fprintf(stderr, "Unknown option: %s\n", option);
            return 1;
        }
    }
    const size_t element_size = data.options.fp64 ? sizeof(double) : sizeof(float);
    data.stride = 9U * element_size;
    if ((uint64_t)data.options.matrices > UINT64_MAX / data.stride ||
        (uint64_t)data.options.matrices > SIZE_MAX / data.stride ||
        (uint64_t)data.options.matrices > UINT64_MAX / data.options.iterations) {
        fputs("Workload size overflow\n", stderr);
        return 1;
    }
    data.bytes = (uint64_t)data.options.matrices * data.stride;
    data.input = malloc((size_t)data.bytes);
    data.output = malloc((size_t)data.bytes);
    rotation_sample *samples = calloc(data.options.repeat, sizeof(*samples));
    double *scratch = calloc(data.options.repeat, sizeof(*scratch));
    if (data.input == NULL || data.output == NULL || samples == NULL || scratch == NULL) {
        fputs("Host allocation failed\n", stderr);
        free(data.input);
        free(data.output);
        free(samples);
        free(scratch);
        return 1;
    }
    const double cosine = cos(data.options.angle);
    const double sine = sin(data.options.angle);
    data.rotation[0] = 1.0;
    data.rotation[4] = 1.0;
    data.rotation[8] = 1.0;
    if (data.options.axis == 'X') {
        data.rotation[4] = cosine;
        data.rotation[5] = -sine;
        data.rotation[7] = sine;
        data.rotation[8] = cosine;
    } else if (data.options.axis == 'Y') {
        data.rotation[0] = cosine;
        data.rotation[2] = sine;
        data.rotation[6] = -sine;
        data.rotation[8] = cosine;
    } else {
        data.rotation[0] = cosine;
        data.rotation[1] = -sine;
        data.rotation[3] = sine;
        data.rotation[4] = cosine;
    }
    if (!data.options.fp64) {
        for (uint32_t i = 0U; i < 9U; ++i) {
            data.rotation[i] = (double)(float)data.rotation[i];
        }
    }
    for (uint32_t matrix = 0U; matrix < data.options.matrices; ++matrix) {
        for (uint32_t element = 0U; element < 9U; ++element) {
            const double value = (element / 3U == element % 3U ? 0.75 : 0.13) +
                                 (double)((matrix * 13U + element * 7U) % 31U) / 101.0;
            const size_t position = (size_t)matrix * 9U + element;
            if (data.options.fp64) {
                ((double *)data.input)[position] = value;
            } else {
                ((float *)data.input)[position] = (float)value;
            }
        }
    }
    printf("Sulfur Compute: Matrix Rotation\n===============================\n");
    printf("Precision: FP%u\nMatrix dimensions: 3 x 3\nMatrix count: %u\n",
           data.options.fp64 ? 64U : 32U, data.options.matrices);
    printf("Rotations per matrix: %u\nTotal rotations: %" PRIu64
           "\nRotation axis: %c\nAngle: %.9g radians\nRepetitions: %u\n",
           data.options.iterations,
           (uint64_t)data.options.matrices * data.options.iterations,
           data.options.axis, data.options.angle, data.options.repeat);

    sulfur_device_context *context = NULL;
    sulfur_compute_program *program = NULL;
    const sulfur_compute_binding_description binding_descs[2] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
    };
    const sulfur_compute_program_description program_desc = {
        .spirv = data.options.fp64 ? (const void *)sulfur_rotation_fp64_spirv :
                                  (const void *)sulfur_rotation_fp32_spirv,
        .spirv_size = data.options.fp64 ? sizeof(sulfur_rotation_fp64_spirv) :
                                       sizeof(sulfur_rotation_fp32_spirv),
        .entry_point = "main",
        .bindings = binding_descs,
        .binding_count = 2U,
        .push_constant_size = data.options.fp64 ? sizeof(rotation_push_f64) :
                                                sizeof(rotation_push_f32),
        .local_size = {64U, 1U, 1U},
        .required_features = {.float_64 = data.options.fp64},
    };
    const double program_started = rotation_now();
    sulfur_status status = sulfur_compute_program_create(&program_desc, &program);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Program creation failed: %s\n", sulfur_status_string(status));
        goto failure;
    }
    printf("Program initialization: %.6f s\n", rotation_now() - program_started);
    if (data.options.selected_device == ROTATION_AUTOMATIC_DEVICE) {
        rotation_device automatic = {.name = "Automatic placement"};
        const sulfur_buffer_description desc = {.size = data.bytes, .usage = SULFUR_BUFFER_STORAGE,
            .preference = SULFUR_MEMORY_DEVICE};
        const double initialized_at = rotation_now();
        status = sulfur_compute_prepare(program, &automatic.pipeline);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_create(&desc, &automatic.input);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_create(&desc, &automatic.output);
        }
        automatic.initialization = rotation_now() - initialized_at;
        const bool verified = status == SULFUR_STATUS_SUCCESS &&
            rotation_individual(&automatic, &data, samples, scratch);
        const bool released = rotation_release_devices(&automatic, 1U);
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "Automatic placement failed: %s\n", sulfur_status_string(status));
        }
        if (!verified || !released) {
            goto failure;
        }
        (void)sulfur_compute_program_destroy(program);
        free(data.input);
        free(data.output);
        free(samples);
        free(scratch);
        return 0;
    }

    status = sulfur_device_init(&context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Discovery failed: %s\n", sulfur_status_string(status));
        goto failure;
    }
    size_t discovered = 0U;
    status = sulfur_device_count(context, &discovered);
    if (status != SULFUR_STATUS_SUCCESS) {
        goto failure;
    }
    if (data.options.selected_device >= 0 &&
        (size_t)data.options.selected_device >= discovered) {
        fputs("Selected device index is unavailable\n", stderr);
        goto failure;
    }
    rotation_device *devices = calloc(discovered, sizeof(*devices));
    if (devices == NULL) {
        goto failure;
    }
    size_t compatible = 0U;
    bool passed = true;
    for (size_t i = 0U; i < discovered; ++i) {
        if (data.options.selected_device >= 0 && i != (size_t)data.options.selected_device) {
            continue;
        }
        sulfur_device_information info;
        status = sulfur_device_get(context, i, &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            passed = false;
            break;
        }
        bool compute_queue = false;
        for (uint32_t family = 0U; family < info.queue_family_count; ++family) {
            compute_queue |= info.queue_families[family].compute;
        }
        if (!compute_queue || (data.options.fp64 && !info.capabilities.float_64) ||
            (uint64_t)(data.options.matrices / 64U +
                       (data.options.matrices % 64U != 0U)) >
                info.limits.max_workgroup_count[0] ||
            data.bytes > info.limits.max_storage_buffer_range) {
            printf("Device %zu (%s): skipped (compute, precision or buffer limit)\n", i, info.name);
            continue;
        }
        bool heap_fits = false;
        for (uint32_t heap = 0U; heap < info.memory_heap_count; ++heap) {
            const sulfur_memory_heap *memory_heap = &info.memory_heaps[heap];
            heap_fits |= data.bytes <= memory_heap->size / 2U &&
                         (!memory_heap->budget_available ||
                          (memory_heap->usage <= memory_heap->budget &&
                           data.bytes <= (memory_heap->budget - memory_heap->usage) / 2U));
        }
        if (!heap_fits) {
            printf("Device %zu (%s): skipped (memory heap limit)\n", i, info.name);
            continue;
        }
        rotation_device *current = &devices[compatible];
        current->index = i;
        (void)snprintf(current->name, sizeof(current->name), "%s", info.name);
        const double initialized_at = rotation_now();
        sulfur_compute_capabilities requested = {.float_64 = data.options.fp64};
        status = sulfur_device_open(context, i, &requested, &current->device);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_compute_prepare_on_device(program, current->device, &current->pipeline);
        }
        const sulfur_buffer_description buffer_desc = {
            .size = data.bytes,
            .usage = SULFUR_BUFFER_STORAGE,
            .preference = SULFUR_MEMORY_DEVICE,
        };
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_create_on_device(current->device, &buffer_desc, &current->input);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_create_on_device(current->device, &buffer_desc, &current->output);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "%s: setup failed: %s\n", info.name, sulfur_status_string(status));
            (void)rotation_release_devices(current, 1U);
            passed = false;
            break;
        }
        current->initialization = rotation_now() - initialized_at;
        ++compatible;
        if (!rotation_individual(current, &data, samples, scratch)) {
            passed = false;
            break;
        }
    }
    if (passed && compatible == 0U) {
        fputs("No compatible compute devices\n", stderr);
        passed = false;
    }
    if (passed && compatible >= 2U && data.options.matrices >= compatible) {
        double fastest = devices[0].individual_total;
        for (size_t i = 1U; i < compatible; ++i) {
            if (devices[i].individual_total < fastest) {
                fastest = devices[i].individual_total;
            }
        }
        passed = rotation_combined(devices, compatible, &data, false, samples, scratch, fastest);
        if (passed) {
            passed = rotation_combined(devices, compatible, &data, true,
                                       samples, scratch, fastest);
        }
    } else if (passed) {
        puts("Combined execution: skipped (fewer than two compatible devices or matrices)");
    }
    if (!rotation_release_devices(devices, compatible)) {
        passed = false;
    }
    if (sulfur_compute_program_destroy(program) != SULFUR_STATUS_SUCCESS) {
        passed = false;
    }
    sulfur_device_destroy(context);
    free(devices);
    free(data.input);
    free(data.output);
    free(samples);
    free(scratch);
    return passed ? 0 : 1;

failure:
    if (program != NULL) {
        (void)sulfur_compute_program_destroy(program);
    }
    sulfur_device_destroy(context);
    free(data.input);
    free(data.output);
    free(samples);
    free(scratch);
    return 1;
}

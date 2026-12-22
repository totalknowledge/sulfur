#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sulfur/scheduler.h>

#include "examples/compute/rotation_fp32.inc"
#include "examples/compute/rotation_fp64.inc"

typedef struct rotation_options {
    uint64_t matrices;
    uint32_t iterations;
    uint32_t repeat;
    bool fp64;
    char axis;
    double angle;
    double rotation[9];
} rotation_options;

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

static bool parse_positive(const char *text, uint64_t maximum, uint64_t *value)
{
    if (text == NULL || text[0] == '\0' || text[0] == '-') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    unsigned long long parsed = strtoull(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || parsed == 0U || parsed > maximum) {
        return false;
    }
    *value = parsed;
    return true;
}

static sulfur_status rotation_partition(void *user, uint64_t first, uint32_t count,
                                        void *push, uint32_t size, uint32_t workgroups[3])
{
    const rotation_options *options = user;
    (void)first;
    if (options->fp64) {
        if (size != sizeof(rotation_push_f64)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        rotation_push_f64 *parameters = push;
        parameters->count = count;
        parameters->iterations = options->iterations;
        memcpy(parameters->rotation, options->rotation, sizeof(parameters->rotation));
    } else {
        if (size != sizeof(rotation_push_f32)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        rotation_push_f32 *parameters = push;
        parameters->count = count;
        parameters->iterations = options->iterations;
        for (uint32_t i = 0U; i < 9U; ++i) {
            parameters->rotation[i] = (float)options->rotation[i];
        }
    }
    workgroups[0] = count / 64U + (count % 64U != 0U);
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static bool rotation_verify(const rotation_options *options, const void *input,
                            const void *output)
{
    const uint64_t samples = options->matrices < 17U ? options->matrices : 17U;
    for (uint64_t sample = 0U; sample < samples; ++sample) {
        const uint64_t index = sample * (options->matrices - 1U) /
                               (samples > 1U ? samples - 1U : 1U);
        double matrix[9];
        for (uint32_t j = 0U; j < 9U; ++j) {
            const size_t position = (size_t)index * 9U + j;
            matrix[j] = options->fp64 ? ((const double *)input)[position] :
                        ((const float *)input)[position];
        }
        for (uint32_t iteration = 0U; iteration < options->iterations; ++iteration) {
            double next[9];
            for (uint32_t row = 0U; row < 3U; ++row) {
                for (uint32_t column = 0U; column < 3U; ++column) {
                    next[row * 3U + column] =
                        options->rotation[row * 3U] * matrix[column] +
                        options->rotation[row * 3U + 1U] * matrix[3U + column] +
                        options->rotation[row * 3U + 2U] * matrix[6U + column];
                }
            }
            memcpy(matrix, next, sizeof(matrix));
        }
        for (uint32_t j = 0U; j < 9U; ++j) {
            const size_t position = (size_t)index * 9U + j;
            const double actual = options->fp64 ? ((const double *)output)[position] :
                                  ((const float *)output)[position];
            const double absolute = options->fp64
                ? 1.0e-10 + options->iterations * 1.0e-12
                : 2.0e-4 + options->iterations * 5.0e-7;
            const double relative = options->fp64 ? 1.0e-9 : 1.0e-4;
            if (!isfinite(actual) || fabs(actual - matrix[j]) >
                absolute + relative * fabs(matrix[j])) {
                fprintf(stderr, "Verification failed at matrix %" PRIu64 ", element %u\n",
                        index, j);
                return false;
            }
        }
    }
    return true;
}

static void print_result(const rotation_options *options, const sulfur_scheduler_result *result,
                         uint32_t repeat)
{
    printf("\nExecution %u\n-----------\n", repeat + 1U);
    printf("Discovered devices: %zu\nEligible devices: %zu\nParticipating devices: %zu\n",
           result->discovered_devices, result->eligible_devices, result->participating_devices);
    for (size_t i = 0U; i < result->device_result_count; ++i) {
        const sulfur_scheduler_device_result *device = &result->devices[i];
        printf("\nDevice %zu\nName: %s\n", i, device->name);
        if (!device->participated) {
            printf("No work: %s\n", device->exclusion_reason != NULL ?
                   device->exclusion_reason : "no pending work");
            continue;
        }
        printf("Matrices processed: %" PRIu64 "\nWorkload percentage: %.2f%%\n",
               device->completed_elements,
               100.0 * device->completed_elements / result->total_elements);
        printf("Partitions: %" PRIu64 "\nPartition size min/max/avg: %" PRIu64 "/%" PRIu64
               "/%.1f\n", device->partitions, device->min_partition,
               device->max_partition, (double)device->completed_elements / device->partitions);
        printf("Buffer setup: %.6f s\nBuffer allocations: %" PRIu64
               "\nBuffer reuses: %" PRIu64 "\n"
               "Upload: %.6f s\nHost compute: %.6f s\nDevice compute: %.6f s\n"
               "Readback: %.6f s\nEstimated matrices/sec: %.0f\n"
               "Observed matrices/sec: %.0f\nPeak allocated memory: %" PRIu64
               " bytes\nRetained memory: %" PRIu64 " bytes\n",
               device->buffer_setup_seconds, device->buffer_allocations,
               device->buffer_reuses, device->upload_seconds, device->compute_host_seconds,
               device->compute_device_seconds, device->readback_seconds,
               device->estimated_elements_per_second, device->observed_elements_per_second,
               device->peak_allocated_bytes, device->retained_allocated_bytes);
    }
    printf("\nScheduler Results\nCompleted matrices: %" PRIu64 "\nTotal partitions: %" PRIu64
           "\nWorker threads created: %" PRIu64 "\nInitialization: %.6f s\n"
           "Execution: %.6f s\nTotal elapsed: %.6f s\n"
           "Aggregate rotations/sec: %.3f\n",
           result->completed_elements, result->partitions, result->worker_creations,
           result->initialization_seconds, result->execution_seconds, result->elapsed_seconds,
           result->elements_per_second * options->iterations);
}

int main(int argc, char **argv)
{
    rotation_options options = {
        .matrices = 262144U,
        .iterations = 1024U,
        .repeat = 1U,
        .axis = 'Z',
        .angle = 0.01,
    };
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 >= argc) {
            fprintf(stderr, "Missing value for %s\n", argv[i]);
            return 1;
        }
        uint64_t parsed = 0U;
        if (strcmp(argv[i], "--matrices") == 0 &&
            parse_positive(argv[i + 1], UINT64_MAX, &parsed)) {
            options.matrices = parsed;
        } else if (strcmp(argv[i], "--iterations") == 0 &&
                   parse_positive(argv[i + 1], UINT32_MAX, &parsed)) {
            options.iterations = (uint32_t)parsed;
        } else if (strcmp(argv[i], "--repeat") == 0 &&
                   parse_positive(argv[i + 1], UINT32_MAX, &parsed)) {
            options.repeat = (uint32_t)parsed;
        } else if (strcmp(argv[i], "--precision") == 0 &&
                   (strcmp(argv[i + 1], "fp32") == 0 || strcmp(argv[i + 1], "fp64") == 0)) {
            options.fp64 = strcmp(argv[i + 1], "fp64") == 0;
        } else if (strcmp(argv[i], "--axis") == 0 && strlen(argv[i + 1]) == 1U &&
                   strchr("XYZxyz", argv[i + 1][0]) != NULL) {
            const char axis = argv[i + 1][0];
            options.axis = axis >= 'a' ? (char)(axis - 'a' + 'A') : axis;
        } else if (strcmp(argv[i], "--angle") == 0) {
            errno = 0;
            char *end = NULL;
            options.angle = strtod(argv[i + 1], &end);
            if (errno != 0 || end == argv[i + 1] || *end != '\0' ||
                !isfinite(options.angle)) {
                return 1;
            }
        } else {
            fprintf(stderr, "Invalid option: %s %s\n", argv[i], argv[i + 1]);
            return 1;
        }
    }
    const size_t stride = 9U * (options.fp64 ? sizeof(double) : sizeof(float));
    if (options.matrices > SIZE_MAX / stride ||
        options.matrices > UINT64_MAX / options.iterations) {
        fputs("Workload size overflow\n", stderr);
        return 1;
    }
    const size_t bytes = (size_t)options.matrices * stride;
    void *input = malloc(bytes);
    void *output = malloc(bytes);
    double *elapsed = calloc(options.repeat, sizeof(*elapsed));
    if (input == NULL || output == NULL || elapsed == NULL) {
        fputs("Host allocation failed\n", stderr);
        free(input);
        free(output);
        free(elapsed);
        return 1;
    }
    const double cosine = cos(options.angle);
    const double sine = sin(options.angle);
    options.rotation[0] = 1.0;
    options.rotation[4] = 1.0;
    options.rotation[8] = 1.0;
    if (options.axis == 'X') {
        options.rotation[4] = cosine;
        options.rotation[5] = -sine;
        options.rotation[7] = sine;
        options.rotation[8] = cosine;
    } else if (options.axis == 'Y') {
        options.rotation[0] = cosine;
        options.rotation[2] = sine;
        options.rotation[6] = -sine;
        options.rotation[8] = cosine;
    } else {
        options.rotation[0] = cosine;
        options.rotation[1] = -sine;
        options.rotation[3] = sine;
        options.rotation[4] = cosine;
    }
    if (!options.fp64) {
        for (uint32_t i = 0U; i < 9U; ++i) {
            options.rotation[i] = (float)options.rotation[i];
        }
    }
    for (uint64_t matrix = 0U; matrix < options.matrices; ++matrix) {
        for (uint32_t element = 0U; element < 9U; ++element) {
            const double value = (element / 3U == element % 3U ? 0.75 : 0.13) +
                (double)((matrix * 13U + element * 7U) % 31U) / 101.0;
            const size_t position = (size_t)matrix * 9U + element;
            if (options.fp64) {
                ((double *)input)[position] = value;
            } else {
                ((float *)input)[position] = (float)value;
            }
        }
    }
    const sulfur_compute_binding_description descriptors[2] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
    };
    const sulfur_compute_program_description program_desc = {
        .spirv = options.fp64 ? (const void *)sulfur_rotation_fp64_spirv :
                                  (const void *)sulfur_rotation_fp32_spirv,
        .spirv_size = options.fp64 ? sizeof(sulfur_rotation_fp64_spirv) :
                                       sizeof(sulfur_rotation_fp32_spirv),
        .entry_point = "main",
        .bindings = descriptors,
        .binding_count = 2U,
        .push_constant_size = options.fp64 ? sizeof(rotation_push_f64) : sizeof(rotation_push_f32),
        .local_size = {64U, 1U, 1U},
        .required_features = {.float_64 = options.fp64},
    };
    sulfur_scheduler *scheduler = NULL;
    sulfur_compute_program *program = NULL;
    sulfur_status status = sulfur_compute_program_create(&program_desc, &program);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_create(&scheduler);
    }
    const sulfur_scheduler_binding bindings[2] = {
        {.binding = 0U, .input = input, .bytes_per_element = stride},
        {.binding = 1U, .output = output, .bytes_per_element = stride},
    };
    const sulfur_scheduler_workload workload = {
        .program = program,
        .element_count = options.matrices,
        .bindings = bindings,
        .binding_count = 2U,
        .partition = rotation_partition,
        .user = &options,
        .profile_key = ((uint64_t)options.fp64 << 32U) | options.iterations,
    };
    printf("Sulfur Scheduler: Matrix Rotation\n=================================\n"
           "Precision: FP%u\nMatrices: %" PRIu64 "\nRotations per matrix: %u\n"
           "Total rotations: %" PRIu64 "\n",
           options.fp64 ? 64U : 32U, options.matrices, options.iterations,
           options.matrices * options.iterations);
    for (uint32_t repeat = 0U; status == SULFUR_STATUS_SUCCESS && repeat < options.repeat; ++repeat) {
        sulfur_scheduler_result result = {0};
        status = sulfur_scheduler_execute(scheduler, &workload, &result);
        if (status == SULFUR_STATUS_SUCCESS && !rotation_verify(&options, input, output)) {
            status = SULFUR_STATUS_COMPUTE_FAILED;
        }
        elapsed[repeat] = result.elapsed_seconds;
        print_result(&options, &result, repeat);
        puts(status == SULFUR_STATUS_SUCCESS ? "Verification: Passed" : "Verification: Failed");
        sulfur_scheduler_result_destroy(&result);
    }
    if (status == SULFUR_STATUS_SUCCESS && options.repeat > 1U) {
        for (uint32_t i = 2U; i < options.repeat; ++i) {
            const double value = elapsed[i];
            uint32_t j = i;
            while (j > 1U && elapsed[j - 1U] > value) {
                elapsed[j] = elapsed[j - 1U];
                --j;
            }
            elapsed[j] = value;
        }
        const uint32_t warmed = options.repeat - 1U;
        const double median = warmed % 2U != 0U ? elapsed[1U + warmed / 2U] :
            (elapsed[warmed / 2U] + elapsed[1U + warmed / 2U]) / 2.0;
        printf("\nSubsequent executions: median %.6f s, min %.6f s, max %.6f s\n",
               median, elapsed[1U], elapsed[options.repeat - 1U]);
    }
    sulfur_scheduler_destroy(scheduler);
    if (program != NULL) {
        const sulfur_status cleanup = sulfur_compute_program_destroy(program);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = cleanup;
        }
    }
    free(output);
    free(input);
    free(elapsed);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Scheduler execution failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}

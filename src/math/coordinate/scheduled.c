#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <stdatomic.h>

struct coordinate_task {
    const sulfur_coordinate_system *from, *to;
    const double *input;
    double *output;
    size_t a, b;
    atomic_int status;
};

static void convert_chunk(void *user, uint64_t begin, uint64_t end, uint32_t worker)
{
    (void)worker;
    struct coordinate_task *task = user;
    const sulfur_status status = sulfur_coordinate_convert_bulk_f64(task->from, task->to,
        task->input + begin * task->a, task->output + begin * task->b, end - begin);
    if (status != SULFUR_STATUS_SUCCESS) {
        int expected = SULFUR_STATUS_SUCCESS;
        atomic_compare_exchange_strong(&task->status, &expected, status);
    }
}

sulfur_status sulfur_coordinate_convert_scheduled_f64(sulfur_math_context *context,
    const sulfur_coordinate_system *from, const sulfur_coordinate_system *to,
    const double *input, double *output, size_t count)
{
    if (context == NULL || count == 0U) {
        return sulfur_coordinate_convert_bulk_f64(from, to, input, output, count);
    }
    const size_t a = sulfur_coordinate_dimensions(from), b = sulfur_coordinate_dimensions(to);
    if (a == 0U || b == 0U || input == NULL || output == NULL || (input == output && a != b)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (a > SIZE_MAX / sizeof(*input) || b > SIZE_MAX / sizeof(*output) ||
        count > SIZE_MAX / a / sizeof(*input) || count > SIZE_MAX / b / sizeof(*output)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t input_bytes = count * a * sizeof(*input), output_bytes = count * b * sizeof(*output);
    if (input != output && sulfur_math_ranges_overlap(input, input_bytes, output, output_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool safe_from = from == NULL || from->kind != SULFUR_COORDINATE_CUSTOM || from->custom->thread_safe;
    const bool safe_to = to == NULL || to->kind != SULFUR_COORDINATE_CUSTOM || to->custom->thread_safe;
    const bool cartesian_from = from == NULL || from->kind <= SULFUR_COORDINATE_CARTESIAN_2D;
    const bool cartesian_to = to == NULL || to->kind <= SULFUR_COORDINATE_CARTESIAN_2D;
    const bool geodetic_inverse = to != NULL && to->kind == SULFUR_COORDINATE_GEODETIC;
    const double work = (double)count * (geodetic_inverse ? 1500.0 : cartesian_from && cartesian_to ? (double)a : 60.0);
    const uint64_t bytes = input_bytes <= UINT64_MAX - output_bytes ? input_bytes + output_bytes : UINT64_MAX;
    const uint32_t mode = (from != NULL ? from->kind : 0U) * 8U + (to != NULL ? to->kind : 0U);
    const uint64_t key = sulfur_math_workload_key(SULFUR_MATH_CLASS_TRANSFORM, 16U + mode, SULFUR_MATH_F64, count, a);
    char reason[128];
    const sulfur_math_strategy selected = sulfur_math_choose_strategy(context, key, work, bytes,
        safe_from && safe_to, false, reason, sizeof(reason));
    struct coordinate_task task = {.from = from, .to = to, .input = input, .output = output, .a = a, .b = b};
    atomic_init(&task.status, SULFUR_STATUS_SUCCESS);
    const double started = sulfur_math_now();
    uint32_t workers = 0U;
    if (selected == SULFUR_MATH_STRATEGY_NATIVE_MULTI) {
        sulfur_native_pool *pool = sulfur_math_get_native_pool(context);
        if (pool != NULL && sulfur_native_pool_size(pool) > 1U) {
            workers = sulfur_scheduler_native_for(pool, count, work, convert_chunk, &task);
        }
    }
    if (workers == 0U) {
        workers = 1U;
        convert_chunk(&task, 0U, count, 0U);
    }
    const double elapsed = sulfur_math_now() - started;
    sulfur_math_observe_strategy(context, key,
        workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI : SULFUR_MATH_STRATEGY_NATIVE_SINGLE, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_TRANSFORM, true, work, 0U, elapsed, workers,
        workers > 1U ? "native-multi-coordinate" : "native-single-coordinate", reason,
        "coordinate descriptors have no built-in compute program");
    return atomic_load(&task.status);
}

#include <sulfur/embed/binding.h>
#include <sulfur/embed/javascript.h>
#include <sulfur/embed/python.h>
#include <sulfur/embed/runtime.h>
#include <sulfur/math.h>

#include "sandbox_workloads.h"

#include <stdio.h>
#include <string.h>

typedef struct demo {
    sulfur_math_context *math;
    sulfur_event_context *events;
    double reported;
    size_t reports;
} demo;

static const sulfur_event_type result_event = {.size = sizeof(double)};

static sulfur_status sum(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *args, size_t count, sulfur_embed_value *result,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)object;
    demo *example = user;
    const sulfur_embed_buffer *buffer = count == 1U && args[0].kind == SULFUR_EMBED_BUFFER
        ? &args[0].as.buffer : NULL;
    size_t bytes = 0;
    if (buffer == NULL || buffer->element != SULFUR_EMBED_F64_ELEMENT ||
        buffer->byte_order != SULFUR_EMBED_NATIVE_ENDIAN ||
        sulfur_embed_buffer_contiguous(buffer, &bytes) != SULFUR_STATUS_SUCCESS ||
        ((uintptr_t)buffer->data + buffer->offset) % alignof(double) != 0U) {
        snprintf(diagnostic->message, sizeof(diagnostic->message), "sum needs a contiguous native Float64 buffer");
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double number = 0;
    const double *data = (const void *)((unsigned char *)buffer->data + buffer->offset);
    sulfur_status status = sulfur_reduce_sum_f64(example->math, data, bytes / sizeof(double), &number);
    if (status == SULFUR_STATUS_SUCCESS) {
        *result = (sulfur_embed_value){.kind = SULFUR_EMBED_F64, .as.f64 = number};
        const sulfur_embed_value event = {.kind = SULFUR_EMBED_BYTES, .as.bytes = {&number, sizeof number}};
        status = sulfur_embed_event_send(context, example->events, &result_event, &event, true);
    }
    return status;
}

static sulfur_status convert(const void *payload, void *user, sulfur_embed_value *argument)
{
    (void)user;
    double number;
    memcpy(&number, payload, sizeof(number));
    *argument = (sulfur_embed_value){.kind = SULFUR_EMBED_F64, .as.f64 = number};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status record(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *args, size_t count, sulfur_embed_value *result,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)object;
    (void)result;
    (void)diagnostic;
    demo *example = user;
    if (count != 1U || sulfur_embed_value_to_f64(args, &example->reported) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    ++example->reports;
    return SULFUR_STATUS_SUCCESS;
}

static void unborrow(void *user)
{
    (void)user;
}

static sulfur_status prepare(demo *example, const sulfur_embed_adapter *adapter,
    const sulfur_embed_value *samples, sulfur_embed_context **context, bool python)
{
    sulfur_status status = sulfur_embed_context_create(adapter, NULL, context, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_context_initialize(*context);
    }
    const sulfur_embed_binding bindings[] = {
        {.name = "sulfur_sum", .kind = SULFUR_EMBED_BIND_FUNCTION, .as.function = {sum, example}},
        {.name = "record", .kind = SULFUR_EMBED_BIND_FUNCTION, .as.function = {record, example}},
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_register_bindings(*context, bindings, 2U);
    }
    const char *script = python
        ? "def on_sum(value):\n    record(value)\ndef run():\n    return sulfur_sum(samples)\n"
        : "function on_sum(value) { record(value); } function run() { return sulfur_sum(samples); }";
    const sulfur_embed_request evaluate = {
        .operation = SULFUR_EMBED_EVALUATE, .as.evaluate = {script, strlen(script), "languages", false},
    };
    const sulfur_embed_request write = {.operation = SULFUR_EMBED_WRITE, .as.variable = {"samples", samples}};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_execute(*context, &evaluate, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_execute(*context, &write, NULL);
    }
    const sulfur_embed_callback callback = {.function = {.kind = SULFUR_EMBED_STRING, .as.string = {"on_sum", 6U}}};
    sulfur_embed_registration subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_event_on(*context, example->events, &result_event, 0,
                                       &callback, convert, &subscription);
    }
    return status;
}

int main(int argc, char **argv)
{
    demo example = {0};
    sulfur_embed_context *contexts[2] = {0};
    const sulfur_embed_adapter *adapters[] = {sulfur_embed_python_adapter(), sulfur_embed_javascript_adapter()};
    double data[] = {1.0, 2.0, 3.0, 4.0};
    const size_t length = sizeof data / sizeof data[0];
    sulfur_embed_value samples = {
        .kind = SULFUR_EMBED_BUFFER, .as.buffer = {
            .data = data, .size = sizeof data, .alignment = alignof(double), .element = SULFUR_EMBED_F64_ELEMENT,
            .dimensions = 1U, .shape = &length, .writable = true,
        },
    };
    sulfur_status status = sulfur_math_context_create(&example.math);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_context_create(NULL, &example.events);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_value_own(&samples, unborrow, NULL);
    }
    for (size_t i = 0; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = prepare(&example, adapters[i], &samples, &contexts[i], i == 0U);
    }
    const sulfur_embed_request run = {.operation = SULFUR_EMBED_CALL, .as.call.name = "run"};
    for (size_t i = 0; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_embed_value result = {0};
        status = sulfur_embed_execute(contexts[i], &run, &result);
        double value = 0;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_embed_value_to_f64(&result, &value);
        }
        if (status == SULFUR_STATUS_SUCCESS && value == 10.0) {
            printf("%s delegated the sum to Sulfur Math: %.1f\n", adapters[i]->name, value);
        } else if (status == SULFUR_STATUS_SUCCESS) {
            status = SULFUR_STATUS_INVALID_PROGRAM;
        }
        sulfur_embed_value_release(&result);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_dispatch(example.events, 0U, NULL);
        if (status == SULFUR_STATUS_SUCCESS && (example.reported != 10.0 || example.reports != 4U)) {
            status = SULFUR_STATUS_INVALID_PROGRAM;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("Both runtimes received both result events (%zu callbacks)\n", example.reports);
    } else {
        for (size_t i = 0; i < 2U; ++i) {
            const sulfur_embed_diagnostic *error = sulfur_embed_last_diagnostic(contexts[i]);
            if (error != NULL && error->kind != SULFUR_EMBED_ERROR_NONE) {
                fprintf(stderr, "%s: %s\n", adapters[i]->name, error->message);
            }
        }
    }
    for (size_t i = 0; i < 2U; ++i) {
        sulfur_status destroyed = sulfur_embed_context_destroy(contexts[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    sulfur_embed_value_release(&samples);
    sulfur_event_context_destroy(example.events);
    sulfur_math_context_destroy(example.math);
    const int sandboxed = argc != 0 ? sulfur_embed_sandbox_workloads(argv[0], false) : 1;
    return status == SULFUR_STATUS_SUCCESS ? sandboxed : 1;
}

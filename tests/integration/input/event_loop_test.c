#include <sulfur/input.h>

#include <stdio.h>
#include <unistd.h>

typedef struct pipe_source {
    int fd;
    sulfur_input_context *input;
    sulfur_input_device_id device_id;
    size_t received;
} pipe_source;

static sulfur_status source_ready(void *user, uint32_t readiness)
{
    pipe_source *source = user;
    if ((readiness & SULFUR_EVENT_READABLE) == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    char byte = 0;
    if (read(source->fd, &byte, 1U) != 1) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_input_event event = {
        .kind = SULFUR_INPUT_BUTTON_PRESSED,
        .device_id = source->device_id,
        .control_index = 0U,
        .value = 1.0,
    };
    return sulfur_input_publish(source->input, &event);
}

static sulfur_event_flow receive(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    pipe_source *source = user;
    if (event->kind == SULFUR_INPUT_BUTTON_PRESSED) {
        ++source->received;
    }
    return SULFUR_EVENT_CONTINUE;
}

int main(void)
{
    int fds[2] = {-1, -1};
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_event_source source_id = 0U;
    sulfur_event_subscription subscription = 0U;
    sulfur_status status = pipe(fds) == 0
        ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INITIALIZATION_FAILED;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_context_create(NULL, &events);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_create(events, NULL, &loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_context_create(&input);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_attach_event_loop(input, loop);
    }
    sulfur_input_control control = {.kind = SULFUR_INPUT_CONTROL_BUTTON};
    sulfur_input_device_information info = {.backend = SULFUR_INPUT_BACKEND_APPLICATION};
    pipe_source source = {.fd = fds[0], .input = input};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_device_register(input, &info, &control, 1U,
                                               &source.device_id);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_input_event_type, 0,
                                 receive, &source, &subscription);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_add_source(loop, fds[0], SULFUR_EVENT_READABLE,
                                               NULL, source_ready, NULL,
                                               &source, &source_id);
    }
    if (status == SULFUR_STATUS_SUCCESS && write(fds[1], "x", 1U) != 1) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_wait_timeout(loop, 100000000U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        double value = 0.0;
        status = sulfur_input_state_get(input, source.device_id, 0U, &value);
        if (status == SULFUR_STATUS_SUCCESS && value != 1.0) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS && source.received != 1U) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (source_id != 0U) {
        (void)sulfur_event_loop_remove_source(loop, source_id);
    }
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (fds[0] >= 0) {
        (void)close(fds[0]);
        (void)close(fds[1]);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Input Event Loop integration failed: %d\n", status);
        return 1;
    }
    return 0;
}

#include <sulfur/input.h>

#include <stdio.h>

static sulfur_event_flow report(const void *payload, void *user)
{
    (void)user;
    const sulfur_input_event *event = payload;
    printf("input event %d from device %llu\n", (int)event->kind,
           (unsigned long long)event->device_id);
    return SULFUR_EVENT_CONTINUE;
}

int main(void)
{
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_event_subscription subscription = 0U;
    sulfur_status status = sulfur_event_context_create(NULL, &events);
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
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_input_event_type, 0,
                                 report, NULL, &subscription);
    }
    sulfur_input_control controls[] = {
        {.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 42U},
        {.kind = SULFUR_INPUT_CONTROL_NATIVE, .native_type = 900U,
         .native_code = 7U},
    };
    sulfur_input_device_information description = {
        .backend = SULFUR_INPUT_BACKEND_APPLICATION,
        .name = "Application-provided controller",
        .virtual_device = true,
    };
    sulfur_input_device_id id = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_device_register(input, &description, controls, 2U, &id);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        size_t count = 0U;
        status = sulfur_input_device_count(input, &count);
        for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < count; ++i) {
            sulfur_input_device_information info = {0};
            status = sulfur_input_device_at(input, i, &info);
            if (status == SULFUR_STATUS_SUCCESS) {
                printf("device %llu: %s (%zu controls)\n",
                       (unsigned long long)info.id, info.name, info.control_count);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_input_event pressed = {
            .kind = SULFUR_INPUT_BUTTON_PRESSED,
            .device_id = id,
            .control_index = 0U,
            .value = 1.0,
        };
        status = sulfur_input_publish(input, &pressed);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        double held = 0.0;
        status = sulfur_input_state_get(input, id, 0U, &held);
        if (status == SULFUR_STATUS_SUCCESS) {
            printf("button held before dispatch: %s\n", held != 0.0 ? "yes" : "no");
            status = sulfur_event_loop_dispatch(loop, 0U, NULL);
        }
    }
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Input discovery example failed: %d\n", status);
        return 1;
    }
    return 0;
}

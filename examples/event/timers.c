#include <sulfur/event.h>

#include <stdio.h>

typedef struct timer_state {
    sulfur_event_loop *loop;
    sulfur_event_timer repeating;
    unsigned int count;
} timer_state;

static void repeat(void *user)
{
    timer_state *state = user;
    ++state->count;
    printf("timer tick %u\n", state->count);
    if (state->count == 3U) {
        (void)sulfur_event_loop_cancel_timer(state->loop, state->repeating);
        (void)sulfur_event_loop_stop(state->loop);
    }
}

int main(void)
{
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_create(events, NULL, &loop);
    }
    timer_state state = {.loop = loop};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_every(loop, 20000000U, repeat,
                                          &state, &state.repeating);
    }
    while (status == SULFUR_STATUS_SUCCESS &&
           !sulfur_event_loop_stopped(loop)) {
        status = sulfur_event_loop_wait(loop);
    }
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status != SULFUR_STATUS_SUCCESS || state.count != 3U) {
        fprintf(stderr, "Timer example failed: %d\n", status);
        return 1;
    }
    return 0;
}

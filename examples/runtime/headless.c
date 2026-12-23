#include <sulfur/runtime.h>

#include <stdio.h>

typedef struct server_state {
    unsigned int fixed_updates;
    unsigned int ticks;
} server_state;

static sulfur_status simulate(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    (void)runtime;
    server_state *state = user;
    ++state->fixed_updates;
    printf("simulation=%llu ms interpolation=%.2f\n",
        (unsigned long long)(context->simulation_time_ns / 1000000U),
        context->interpolation);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status tick(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    server_state *state = user;
    ++state->ticks;
    printf("tick=%llu delta=%llu ms\n",
        (unsigned long long)context->tick,
        (unsigned long long)(context->delta_ns / 1000000U));
    if (state->ticks == 6U) {
        return sulfur_runtime_request_stop(runtime);
    }
    return SULFUR_STATUS_SUCCESS;
}

int main(void)
{
    sulfur_runtime_configuration config = {
        .mode = SULFUR_RUNTIME_FIXED_RATE,
        .fixed_delta_ns = 16666667U,
        .tick_interval_ns = 16666667U,
        .max_elapsed_ns = 250000000U,
        .max_fixed_updates = 4U,
        .render_on_demand = true,
    };
    sulfur_runtime *runtime = NULL;
    sulfur_status status = sulfur_runtime_create(&config, &runtime);
    server_state state = {0};
    sulfur_runtime_hook hook = 0U;
    sulfur_runtime_phase replication = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_add_phase(runtime, SULFUR_RUNTIME_UPDATE,
            SULFUR_RUNTIME_END_TICK, &replication);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_FIXED_UPDATE,
            0, simulate, &state, &hook);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_hook_add(runtime, replication, 0,
            tick, &state, &hook);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_run(runtime);
    }
    sulfur_runtime_destroy(runtime);
    if (status != SULFUR_STATUS_SUCCESS || state.ticks != 6U) {
        fprintf(stderr, "Headless runtime example failed: %d\n", status);
        return 1;
    }
    return 0;
}

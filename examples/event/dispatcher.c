#include <sulfur/event.h>

#include <stdio.h>

typedef struct score_changed {
    uint64_t player_id;
    uint32_t score;
} score_changed;

static const sulfur_event_type score_changed_type = {
    .size = sizeof(score_changed),
};

static sulfur_event_flow print_score(const void *payload, void *user)
{
    (void)user;
    const score_changed *score = payload;
    printf("player=%llu score=%u\n",
        (unsigned long long)score->player_id, score->score);
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow print_once(const void *payload, void *user)
{
    (void)payload;
    (void)user;
    puts("first score received");
    return SULFUR_EVENT_CONTINUE;
}

int main(void)
{
    sulfur_event_context *events = NULL;
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    sulfur_event_subscription first = 0U;
    sulfur_event_subscription recurring = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_once(events, &score_changed_type, 10,
                                    print_once, NULL, &first);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &score_changed_type, 0,
                                  print_score, NULL, &recurring);
    }
    score_changed score = {.player_id = 7U, .score = 100U};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_emit(events, &score_changed_type, &score);
    }
    score.score = 125U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_enqueue(events, &score_changed_type, &score);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_dispatch(events, 0U, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_off(events, recurring);
    }
    sulfur_event_context_destroy(events);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Event dispatcher example failed: %d\n", status);
        return 1;
    }
    return 0;
}

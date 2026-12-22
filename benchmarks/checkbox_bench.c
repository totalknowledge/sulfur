#define _POSIX_C_SOURCE 200809L

#include <sulfur/ui.h>

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static uint64_t now_ns(void)
{
    struct timespec value = {0};
    if (clock_gettime(CLOCK_MONOTONIC, &value) != 0) return 0U;
    return (uint64_t)value.tv_sec * 1000000000U + (uint64_t)value.tv_nsec;
}

static int run(size_t count)
{
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_checkbox **checkboxes = calloc(count, sizeof(*checkboxes));
    if (checkboxes == NULL) return 1;
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    sulfur_ui_configuration config = {
        .events = events, .context_id = 91U,
        .width = 1000.0, .height = 5000.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&config, &ui);
    }
    uint64_t start = now_ns();
    for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_ui_checkbox_create(ui, &checkboxes[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_bounds(
                sulfur_ui_checkbox_control(checkboxes[i]),
                (sulfur_ui_rect){(double)(i % 100U) * 10.0,
                    (double)(i / 100U) * 40.0, 9.0, 32.0});
        }
    }
    uint64_t create_ns = now_ns() - start;
    start = now_ns();
    for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        double width = 0.0;
        double height = 0.0;
        status = sulfur_ui_checkbox_measure(checkboxes[i], &width, &height);
    }
    uint64_t measure_ns = now_ns() - start;
    start = now_ns();
    for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_ui_checkbox_set_value(checkboxes[i],
            SULFUR_UI_CHECKBOX_CHECKED, false);
    }
    uint64_t bulk_ns = now_ns() - start;
    start = now_ns();
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_set_theme(ui, SULFUR_UI_THEME_DARK);
    }
    uint64_t theme_ns = now_ns() - start;
    start = now_ns();
    for (size_t i = 0U; i < 1000U && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_control *hit = NULL;
        status = sulfur_ui_hit_test(ui, 2.0, 16.0, &hit);
        if (status == SULFUR_STATUS_SUCCESS && hit == NULL) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    uint64_t hit_ns = now_ns() - start;
    printf("checkboxes=%zu create_ms=%.3f measure_ms=%.3f "
           "bulk_value_ms=%.3f theme_ms=%.3f hit_us=%.3f\n",
        count, create_ns / 1000000.0, measure_ns / 1000000.0,
        bulk_ns / 1000000.0, theme_ns / 1000000.0,
        hit_ns / 1000000.0 / 1000.0);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
    free(checkboxes);
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}

int main(void)
{
    const size_t sizes[] = {10U, 100U, 1000U, 10000U};
    for (size_t i = 0U; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        if (run(sizes[i]) != 0) return 1;
    }
    return 0;
}

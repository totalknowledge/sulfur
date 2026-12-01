#define _POSIX_C_SOURCE 200809L

#include <sulfur/ui.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint64_t now_ns(clockid_t clock)
{
    struct timespec value = {0};
    if (clock_gettime(clock, &value) != 0) return 0U;
    return (uint64_t)value.tv_sec * 1000000000U + (uint64_t)value.tv_nsec;
}

static size_t resident_kib(void)
{
    FILE *file = fopen("/proc/self/statm", "r");
    if (file == NULL) return 0U;
    unsigned long resident_pages = 0U;
    int matched = fscanf(file, "%*lu %lu", &resident_pages);
    (void)fclose(file);
    long page_bytes = sysconf(_SC_PAGESIZE);
    return matched == 1 && page_bytes > 0
        ? (size_t)resident_pages * (size_t)page_bytes / 1024U : 0U;
}

static int run(size_t count, bool render_gpu)
{
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_button **buttons = calloc(count, sizeof(*buttons));
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    if (buttons == NULL) return 1;
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_create(events, NULL, &loop);
    if (status == SULFUR_STATUS_SUCCESS && render_gpu) {
        status = sulfur_graphics_context_create(&graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS && render_gpu) {
        status = sulfur_graphics_offscreen_target_create(graphics,
            1000U, 5000U, &target);
    }
    if (render_gpu && (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION)) {
        printf("%zu GPU render skipped: no Vulkan device\n", count);
        status = SULFUR_STATUS_SUCCESS;
        render_gpu = false;
    }
    sulfur_ui_config config = {
        .events = events, .graphics = graphics,
        .context_id = 77U, .width = 1000.0, .height = 5000.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&config, &ui);
    size_t resident_before = resident_kib();
    uint64_t start = now_ns(CLOCK_MONOTONIC);
    for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_ui_button_create(ui, &buttons[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_button_set_text(buttons[i], "Action");
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_button_set_bounds(buttons[i],
                (sulfur_ui_rect){(double)(i % 100U) * 10.0,
                    (double)(i / 100U) * 50.0, 9.0, 40.0});
        }
    }
    uint64_t create_ns = now_ns(CLOCK_MONOTONIC) - start;
    size_t resident_after = resident_kib();
    start = now_ns(CLOCK_MONOTONIC);
    for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        double width = 0.0;
        double height = 0.0;
        status = sulfur_ui_button_measure(buttons[i], &width, &height);
    }
    uint64_t measure_ns = now_ns(CLOCK_MONOTONIC) - start;
    start = now_ns(CLOCK_MONOTONIC);
    for (size_t i = 0U; i < 1000U && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_control *hit = NULL;
        status = sulfur_ui_hit_test(ui, 2.0, 20.0, &hit);
        if (status == SULFUR_STATUS_SUCCESS && hit == NULL) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    uint64_t hit_ns = now_ns(CLOCK_MONOTONIC) - start;
    sulfur_input_event moved = {
        .kind = SULFUR_INPUT_POINTER_MOVED, .x = 2.0, .y = 20.0,
    };
    start = now_ns(CLOCK_MONOTONIC);
    for (size_t i = 0U; i < 100U && status == SULFUR_STATUS_SUCCESS; ++i) {
        bool handled = false;
        status = sulfur_ui_handle_input(ui, &moved, &handled);
    }
    uint64_t input_ns = now_ns(CLOCK_MONOTONIC) - start;
    uint64_t render_ns = 0U;
    if (status == SULFUR_STATUS_SUCCESS && render_gpu) {
        start = now_ns(CLOCK_MONOTONIC);
        status = sulfur_graphics_begin(target, 1000U, 5000U, 1U);
        bool active = status == SULFUR_STATUS_SUCCESS;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target,
                0.0f, 1000.0f, 0.0f, 5000.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(ui, target, 1.0);
        if (active) {
            sulfur_status end = sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) status = end;
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
        render_ns = now_ns(CLOCK_MONOTONIC) - start;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_dispatch(events, 0U, NULL);
    }
    uint64_t idle_start = now_ns(CLOCK_THREAD_CPUTIME_ID);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_wait_timeout(loop, 20000000U);
    }
    uint64_t idle_cpu_ns = now_ns(CLOCK_THREAD_CPUTIME_ID) - idle_start;
    printf("buttons=%zu create_ms=%.3f measure_ms=%.3f hit_us=%.3f "
           "input_us=%.3f render_ms=%.3f idle_cpu_us=%.3f rss_delta_kib=%zu\n", count,
           create_ns / 1000000.0, measure_ns / 1000000.0,
           hit_ns / 1000000.0,
           input_ns / 1000.0 / 100.0,
           render_ns / 1000000.0, idle_cpu_ns / 1000.0,
           resident_after >= resident_before ? resident_after - resident_before : 0U);
    sulfur_ui_context_destroy(ui);
    free(buttons);
    sulfur_graphics_target_destroy(target);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}

static int run_layout(size_t count)
{
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_pane *root = NULL;
    sulfur_pane *rows[10] = {0};
    sulfur_ui_button **buttons = calloc(count, sizeof(*buttons));
    if (buttons == NULL) return 1;
    size_t rss_start = resident_kib();
    uint64_t start = now_ns(CLOCK_MONOTONIC);
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&(sulfur_ui_config){.events = events,
            .context_id = 1, .width = 1200, .height = 800}, &ui);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_create_detached(&root);
    sulfur_pane_layout column = {.mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 1};
    sulfur_pane_layout row = {.mode = SULFUR_PANE_LAYOUT_ROW, .gap = 2};
    sulfur_layout_item row_item = {.width = {SULFUR_LAYOUT_SIZE_PERCENT, 100},
        .height = {SULFUR_LAYOUT_SIZE_FILL, 1}};
    sulfur_layout_item content = {.height = {SULFUR_LAYOUT_SIZE_FIXED, 30}};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_set_layout(root, &column);
    for (size_t i = 0; i < 10 && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_pane_create_detached(&rows[i]);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_set_layout(rows[i], &row);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_insert_pane(root, rows[i], i, &row_item);
    }
    for (size_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_ui_button_create(ui, &buttons[i]);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(buttons[i], "Action");
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_insert_control(rows[i % 10], sulfur_ui_button_control(buttons[i]), i / 10, &content);
        }
    }
    uint64_t create = now_ns(CLOCK_MONOTONIC) - start;
    start = now_ns(CLOCK_MONOTONIC);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 1200, 800});
    uint64_t initial = now_ns(CLOCK_MONOTONIC) - start;
    start = now_ns(CLOCK_MONOTONIC);
    for (unsigned i = 0; i < 10000 && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_pane_resolve_layout(root);
    }
    uint64_t unchanged = now_ns(CLOCK_MONOTONIC) - start;
    start = now_ns(CLOCK_MONOTONIC);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 900, 650});
    uint64_t resize = now_ns(CLOCK_MONOTONIC) - start;
    start = now_ns(CLOCK_MONOTONIC);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(buttons[0], "Longer action");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_resolve_layout(root);
    uint64_t child = now_ns(CLOCK_MONOTONIC) - start;
    start = now_ns(CLOCK_MONOTONIC);
    row.gap = 4;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_set_layout(rows[0], &row);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_resolve_layout(root);
    uint64_t nested = now_ns(CLOCK_MONOTONIC) - start;
    start = now_ns(CLOCK_MONOTONIC);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_remove_child(rows[0], 0);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_insert_control(rows[1],
        sulfur_ui_button_control(buttons[0]), 0, &content);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_resolve_layout(root);
    uint64_t edit = now_ns(CLOCK_MONOTONIC) - start;
    size_t rss = resident_kib();
    printf("elements=%zu create_ms=%.3f layout_ms=%.3f unchanged_ns=%.1f resize_ms=%.3f "
           "child_ms=%.3f nested_ms=%.3f reparent_ms=%.3f rss_delta_kib=%zu retained_gpu_bytes=0\n",
        count, create / 1e6, initial / 1e6, unchanged / 10000.0, resize / 1e6,
        child / 1e6, nested / 1e6, edit / 1e6, rss >= rss_start ? rss - rss_start : 0);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
    for (size_t i = 0; i < 10; ++i) sulfur_pane_destroy(rows[i]);
    sulfur_pane_destroy(root);
    free(buttons);
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}

int main(int argc, char **argv)
{
    bool render_gpu = argc == 2 && strcmp(argv[1], "--render") == 0;
    bool layout = argc == 2 && strcmp(argv[1], "--layout") == 0;
    if (argc > 2 || (argc == 2 && !render_gpu && !layout)) {
        fputs("Usage: ui_benchmark [--render | --layout]\n", stderr);
        return 1;
    }
    const size_t sizes[] = {10U, 100U, 1000U, 10000U};
    for (size_t i = 0U; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        if ((layout ? run_layout(sizes[i]) : run(sizes[i], render_gpu)) != 0) return 1;
    }
    return 0;
}

#define _POSIX_C_SOURCE 200809L

#include <sulfur/ui.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static uint64_t wall_ns(void)
{
    LARGE_INTEGER count, frequency;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&frequency);
    const uint64_t ticks = (uint64_t)count.QuadPart, rate = (uint64_t)frequency.QuadPart;
    return ticks / rate * 1000000000U + ticks % rate * 1000000000U / rate;
}

static uint64_t thread_cpu_ns(void)
{
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return 0U;
    return ((((uint64_t)kernel.dwHighDateTime + user.dwHighDateTime) << 32U) +
        kernel.dwLowDateTime + user.dwLowDateTime) * 100U;
}

static size_t resident_kib(void)
{
    return 0U;
}
#else
#include <time.h>
#include <unistd.h>

static uint64_t clock_ns(clockid_t clock)
{
    struct timespec value = {0};
    if (clock_gettime(clock, &value) != 0) return 0U;
    return (uint64_t)value.tv_sec * 1000000000U + (uint64_t)value.tv_nsec;
}

static uint64_t wall_ns(void)
{
    return clock_ns(CLOCK_MONOTONIC);
}

static uint64_t thread_cpu_ns(void)
{
    return clock_ns(CLOCK_THREAD_CPUTIME_ID);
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
#endif

static sulfur_status render_frame(sulfur_ui_context *ui, sulfur_graphics_target *target)
{
    sulfur_status status = sulfur_graphics_begin(target, 1000U, 5000U, 1U);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_set_orthographic(target, 0.0f, 1000.0f, 0.0f, 5000.0f);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_render(ui, target, 1.0);
    }
    sulfur_status end = sulfur_graphics_end(target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = end;
    }
    return status == SULFUR_STATUS_SUCCESS ? sulfur_graphics_target_wait(target) : status;
}

static int run(size_t count, bool render_gpu, bool selection)
{
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_control **controls = calloc(count, sizeof(*controls));
    sulfur_ui_selection_group *group = NULL;
    sulfur_svg *artwork = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    if (controls == NULL) return 1;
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
    sulfur_ui_configuration config = {
        .events = events, .graphics = graphics, .loop = loop,
        .context_id = 77U, .width = 1000.0, .height = 5000.0,
    };
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&config, &ui);
    if (status == SULFUR_STATUS_SUCCESS && selection) {
        status = sulfur_ui_selection_group_create(ui, &group);
    }
    static const char svg[] = "<svg xmlns='http://www.w3.org/2000/svg' width='18' height='18'>"
        "<circle cx='9' cy='9' r='8' fill='#4488cc'/></svg>";
    if (status == SULFUR_STATUS_SUCCESS && selection && render_gpu) {
        status = sulfur_svg_load_memory(svg, sizeof svg - 1U, &artwork);
    }
    size_t resident_before = resident_kib();
    uint64_t start = wall_ns();
    for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (!selection) {
            sulfur_ui_button *button = NULL;
            status = sulfur_ui_button_create(ui, &button);
            controls[i] = sulfur_ui_button_control(button);
        } else if (i % 2U == 0U) {
            sulfur_ui_radio_button *radio = NULL;
            status = sulfur_ui_radio_button_create(ui, &radio);
            controls[i] = sulfur_ui_radio_button_control(radio);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_ui_radio_button_set_group(radio, group);
            }
        } else {
            sulfur_ui_switch *toggle = NULL;
            status = sulfur_ui_switch_create(ui, &toggle);
            controls[i] = sulfur_ui_switch_control(toggle);
            if (status == SULFUR_STATUS_SUCCESS && artwork != NULL && i == 1U) {
                status = sulfur_ui_control_set_skin_svg(controls[i], &(sulfur_ui_artwork){
                    .layer = SULFUR_UI_ARTWORK_THUMB,
                }, artwork);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_text(controls[i], selection ? "Option" : "Action");
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_ui_rect bounds = selection
                ? (sulfur_ui_rect){(double)(i % 12U) * 82.0, (double)(i / 12U) * 34.0, 80.0, 32.0}
                : (sulfur_ui_rect){(double)(i % 100U) * 10.0, (double)(i / 100U) * 50.0, 9.0, 40.0};
            status = sulfur_ui_control_set_bounds(controls[i], bounds);
        }
    }
    uint64_t create_ns = wall_ns() - start;
    size_t resident_after = resident_kib();
    start = wall_ns();
    for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        double width = 0.0;
        double height = 0.0;
        status = sulfur_ui_control_measure(controls[i], &width, &height);
    }
    uint64_t measure_ns = wall_ns() - start;
    start = wall_ns();
    for (size_t i = 0U; i < 1000U && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_control *hit = NULL;
        status = sulfur_ui_hit_test(ui, 2.0, 20.0, &hit);
        if (status == SULFUR_STATUS_SUCCESS && hit == NULL) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    uint64_t hit_ns = wall_ns() - start;
    sulfur_input_event moved = {
        .kind = SULFUR_INPUT_POINTER_MOVED, .x = 2.0, .y = 20.0,
    };
    start = wall_ns();
    for (size_t i = 0U; i < 100U && status == SULFUR_STATUS_SUCCESS; ++i) {
        bool handled = false;
        status = sulfur_ui_handle_input(ui, &moved, &handled);
    }
    uint64_t input_ns = wall_ns() - start;
    uint64_t select_ns = 0U;
    if (selection) {
        start = wall_ns();
        for (size_t i = 0U; i < 1000U && status == SULFUR_STATUS_SUCCESS; ++i) {
            uint64_t id = sulfur_ui_control_id(controls[2U * ((i + 1U) % (count / 2U))]);
            status = sulfur_ui_selection_group_select(group, id, false);
        }
        select_ns = wall_ns() - start;
    }
    uint64_t render_ns = 0U;
    uint64_t warm_ns = 0U;
    if (status == SULFUR_STATUS_SUCCESS && render_gpu) {
        start = wall_ns();
        status = render_frame(ui, target);
        render_ns = wall_ns() - start;
        if (selection && status == SULFUR_STATUS_SUCCESS) {
            start = wall_ns();
            status = render_frame(ui, target);
            warm_ns = wall_ns() - start;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_dispatch(events, 0U, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_poll(loop);
    }
    uint64_t idle_start = thread_cpu_ns();
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_wait_timeout(loop, 20000000U);
    }
    uint64_t idle_cpu_ns = thread_cpu_ns() - idle_start;
    start = wall_ns();
    sulfur_ui_context_destroy(ui);
    uint64_t destroy_ns = wall_ns() - start;
    printf("%s=%zu create_ms=%.3f measure_ms=%.3f hit_us=%.3f "
           "input_us=%.3f render_ms=%.3f idle_cpu_us=%.3f rss_delta_kib=%zu",
           selection ? "selection_controls" : "buttons", count,
           create_ns / 1000000.0, measure_ns / 1000000.0,
           hit_ns / 1000000.0, input_ns / 1000.0 / 100.0,
           render_ns / 1000000.0, idle_cpu_ns / 1000.0,
           resident_after >= resident_before ? resident_after - resident_before : 0U);
    if (selection) {
        printf(" select_us=%.3f warm_render_ms=%.3f", select_ns / 1000000.0, warm_ns / 1000000.0);
    }
    printf(" destroy_ms=%.3f\n", destroy_ns / 1000000.0);
    free(controls);
    sulfur_svg_destroy(artwork);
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
    uint64_t start = wall_ns();
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&(sulfur_ui_configuration){.events = events,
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
    uint64_t create = wall_ns() - start;
    start = wall_ns();
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 1200, 800});
    uint64_t initial = wall_ns() - start;
    start = wall_ns();
    for (unsigned i = 0; i < 10000 && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_pane_resolve_layout(root);
    }
    uint64_t unchanged = wall_ns() - start;
    start = wall_ns();
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 900, 650});
    uint64_t resize = wall_ns() - start;
    start = wall_ns();
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(buttons[0], "Longer action");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_resolve_layout(root);
    uint64_t child = wall_ns() - start;
    start = wall_ns();
    row.gap = 4;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_set_layout(rows[0], &row);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_resolve_layout(root);
    uint64_t nested = wall_ns() - start;
    start = wall_ns();
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_remove_child(rows[0], 0);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_insert_control(rows[1],
        sulfur_ui_button_control(buttons[0]), 0, &content);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_resolve_layout(root);
    uint64_t edit = wall_ns() - start;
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

static sulfur_status collection_model(size_t index, sulfur_ui_collection_item *item, void *user)
{
    bool tree = *(const bool *)user;
    uint64_t id = index + 1U;
    uint64_t parent = tree && index % 64U != 0 ? index - index % 64U + 1U : 0;
    *item = (sulfur_ui_collection_item){.id = id, .parent_id = parent, .text = "Collection item"};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status count_row(const sulfur_ui_collection_item *item, sulfur_graphics_target *target,
    sulfur_ui_rect rect, double factor, void *user)
{
    (void)item;
    (void)target;
    (void)rect;
    (void)factor;
    ++*(size_t *)user;
    return SULFUR_STATUS_SUCCESS;
}

static int run_collection(size_t count, bool tree, sulfur_graphics_context *graphics, sulfur_graphics_target *target)
{
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_collection *collection = NULL;
    size_t rendered = 0;
    size_t rss_before = resident_kib();
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .graphics = graphics, .context_id = 79, .width = 480, .height = 320,
    }, &ui);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_collection_create(ui, &(sulfur_ui_collection_configuration){
        .tree = tree, .multiple = true, .allow_empty = true, .item_extent = 24,
        .render_item = count_row, .render_user = &rendered,
    }, &collection);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_bounds(sulfur_ui_collection_control(collection),
        (sulfur_ui_rect){10, 10, 460, 300});
    uint64_t start = wall_ns();
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_collection_set_model(collection, count, collection_model, &tree);
    size_t initially_visible = sulfur_ui_collection_visible_count(collection);
    uint64_t populate = wall_ns() - start;
    start = wall_ns();
    if (tree && status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_collection_expand_all(collection, true);
    size_t visible = sulfur_ui_collection_visible_count(collection);
    uint64_t expand = wall_ns() - start;
    start = wall_ns();
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < 64; ++i) {
        sulfur_ui_collection_item item;
        (void)collection_model(i, &item, &tree);
        item.text = "Updated item";
        status = sulfur_ui_collection_update(collection, &item);
    }
    (void)sulfur_ui_collection_visible_count(collection);
    uint64_t update = wall_ns() - start;
    start = wall_ns();
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < 256; ++i) {
        status = sulfur_ui_collection_select(collection, 1U + i * 277U % count, true);
    }
    uint64_t select = wall_ns() - start;
    start = wall_ns();
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < 512; ++i) {
        status = sulfur_ui_collection_scroll_to(collection, 1U + i * 179U % count);
    }
    uint64_t scroll = wall_ns() - start;
    start = wall_ns();
    unsigned frames = target != NULL ? 8 : 0;
    for (unsigned i = 0; status == SULFUR_STATUS_SUCCESS && i < frames; ++i) {
        status = sulfur_graphics_begin(target, 480, 320, 1);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(ui, target, 1);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
    }
    uint64_t render = wall_ns() - start;
    size_t rss = resident_kib();
    printf("%s items=%zu initial_visible=%zu visible=%zu populate_ms=%.3f expand_ms=%.3f update64_ms=%.3f "
           "select256_ms=%.3f scroll512_ms=%.3f render8_ms=%.3f rows_drawn=%zu rss_delta_kib=%zu\n",
        tree ? "tree" : "list", count, initially_visible, visible, populate / 1e6, expand / 1e6, update / 1e6,
        select / 1e6, scroll / 1e6, render / 1e6, rendered, rss >= rss_before ? rss - rss_before : 0);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);
    return status == SULFUR_STATUS_SUCCESS && visible == count && rendered <= (size_t)frames * 14U ? 0 : 1;
}

static int benchmark_collections(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_offscreen_target_create(graphics, 480, 320, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        printf("Collection rendering skipped: %s\n", sulfur_status_string(status));
    }
    const size_t counts[] = {1000U, 10000U, 100000U};
    int failed = 0;
    for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i) {
        failed |= run_collection(counts[i], false, target != NULL ? graphics : NULL, target);
        failed |= run_collection(counts[i], true, target != NULL ? graphics : NULL, target);
    }
    sulfur_graphics_target_destroy(target);
    if (graphics != NULL) (void)sulfur_graphics_context_destroy(graphics);
    return failed;
}

enum { text_width = 1152, text_height = 768, text_rows = 24, text_columns = 3, text_frames = 300 };

static int compare_times(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static sulfur_status create_text_interface(sulfur_ui_context *ui, sulfur_ui_control **changing)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (int i = 0; i < text_rows * text_columns && status == SULFUR_STATUS_SUCCESS; ++i) {
        const double x = 8 + i % text_columns * 380, y = 8 + i / text_columns * 31;
        sulfur_ui_control *label = NULL;
        sulfur_ui_text_field *field = NULL;
        status = sulfur_ui_label_create(ui, &label);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_control_set_text(label, "Setting description");
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_bounds(label, (sulfur_ui_rect){x, y, 170, 27});
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_text_field_create(ui, &field);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_text_field_set_text(field, "Current value 12,345");
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_bounds(sulfur_ui_text_field_control(field),
                (sulfur_ui_rect){x + 175, y, 195, 27});
        }
        *changing = label;
    }
    return status;
}

/* One label changes before every frame, so each frame is a full redraw. frame_ms ends when the GPU is done. */
static int benchmark_text(void)
{
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_control *changing = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_native native;
    VkPhysicalDeviceDriverProperties driver = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 gpu = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &driver};
    static uint64_t record[text_frames], total[text_frames];
    size_t frames = 0U;
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, text_width, text_height, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_get_native(graphics, &native);
    if (status == SULFUR_STATUS_SUCCESS) vkGetPhysicalDeviceProperties2(native.physical_device, &gpu);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .graphics = graphics, .context_id = 81U, .width = text_width, .height = text_height,
    }, &ui);
    if (status == SULFUR_STATUS_SUCCESS) status = create_text_interface(ui, &changing);
    /* Warm up for half a second, so the GPU has raised its clock, then measure for up to 1.5 seconds. */
    const uint64_t begun = wall_ns();
    for (size_t frame = 0U; frames < text_frames && status == SULFUR_STATUS_SUCCESS; ++frame) {
        const uint64_t start = wall_ns();
        const bool warm = start - begun >= 500000000U;
        if (start - begun >= 2000000000U && frames >= 10U) break;
        status = sulfur_ui_control_set_text(changing, frame % 2U ? "Setting changed" : "Setting description");
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_begin(target, text_width, text_height, 1);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target, 0, text_width, 0, text_height);
        }
        const uint64_t render = wall_ns();
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(ui, target, 1);
        const uint64_t rendered = wall_ns();
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
        if (warm) {
            record[frames] = rendered - render;
            total[frames++] = wall_ns() - start;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        qsort(record, frames, sizeof *record, compare_times);
        qsort(total, frames, sizeof *total, compare_times);
        printf("gpu: %s\ndriver: %s %s\n", gpu.properties.deviceName, driver.driverName, driver.driverInfo);
        printf("text=%d record_ms=%.3f frame_ms=%.3f\n", 2 * text_rows * text_columns,
            record[frames / 2U] / 1e6, total[frames / 2U] / 1e6);
    } else {
        fprintf(stderr, "Text benchmark failed: %s\n", sulfur_status_string(status));
    }
    sulfur_ui_context_destroy(ui);
    sulfur_graphics_target_destroy(target);
    if (graphics != NULL) (void)sulfur_graphics_context_destroy(graphics);
    sulfur_event_context_destroy(events);
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--collections") == 0) return benchmark_collections();
    if (argc == 2 && strcmp(argv[1], "--text") == 0) return benchmark_text();
    bool render_selection = argc == 2 && strcmp(argv[1], "--selection-render") == 0;
    bool selection = render_selection || (argc == 2 && strcmp(argv[1], "--selection") == 0);
    bool render_gpu = render_selection || (argc == 2 && strcmp(argv[1], "--render") == 0);
    bool layout = argc == 2 && strcmp(argv[1], "--layout") == 0;
    if (argc > 2 || (argc == 2 && !render_gpu && !layout && !selection)) {
        fputs("Usage: ui_benchmark [--render | --layout | --selection | --selection-render | --collections | --text]\n", stderr);
        return 1;
    }
    const size_t sizes[] = {10U, 100U, 1000U, 10000U};
    for (size_t i = 0U; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        if ((layout ? run_layout(sizes[i]) : run(sizes[i], render_gpu && (!selection || sizes[i] <= 1000U), selection)) != 0) return 1;
    }
    return 0;
}

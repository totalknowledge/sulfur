/* Counts the drawing work of a fixed interface. The counts come from the Vulkan calls and the shipped shader
   source, not from a clock, so they are the same on every machine. A lower count is an improvement: update the
   constants. A higher one needs a reason. */
#define _GNU_SOURCE

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/ui.h>

#include "graphics/draw_frag_spirv.h"
#include "graphics/edge_reads_frag_spirv.h"
#include "graphics/graphics_internal.h"
#include "text/font_internal.h"

#include <dlfcn.h>
#include <math.h>
#include <string.h>

enum { width = 480, height = 320, rows = 8 };

#define ok(status) assert_int_equal((status), SULFUR_STATUS_SUCCESS)

static const char *font_path;
static bool count_reads;
static unsigned counting_shaders;
static unsigned draw_calls;
static unsigned faces_created;

struct hb_blob_t;
struct hb_face_t;
struct hb_face_t *__real_hb_face_create(struct hb_blob_t *blob, unsigned index);
struct hb_face_t *__wrap_hb_face_create(struct hb_blob_t *blob, unsigned index);

struct hb_face_t *__wrap_hb_face_create(struct hb_blob_t *blob, unsigned index)
{
    ++faces_created;
    return __real_hb_face_create(blob, index);
}

/* These replace the Vulkan loader's functions for the whole process. */
VKAPI_ATTR void VKAPI_CALL vkCmdDraw(VkCommandBuffer command, uint32_t vertices, uint32_t instances,
    uint32_t first_vertex, uint32_t first_instance)
{
    PFN_vkCmdDraw next;
    *(void **)&next = dlsym(RTLD_NEXT, "vkCmdDraw");
    ++draw_calls;
    next(command, vertices, instances, first_vertex, first_instance);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo *info,
    const VkAllocationCallbacks *allocator, VkShaderModule *module)
{
    PFN_vkCreateShaderModule next;
    *(void **)&next = dlsym(RTLD_NEXT, "vkCreateShaderModule");
    VkShaderModuleCreateInfo counting = *info;
    if (count_reads && info->codeSize == sizeof(sulfur_graphics_frag_spirv) &&
        memcmp(info->pCode, sulfur_graphics_frag_spirv, info->codeSize) == 0) {
        counting.codeSize = sizeof(sulfur_graphics_edge_reads_frag_spirv);
        counting.pCode = (const uint32_t *)sulfur_graphics_edge_reads_frag_spirv;
        ++counting_shaders;
    }
    return next(device, &counting, allocator, module);
}

typedef struct fixture {
    sulfur_graphics_context *graphics;
    sulfur_event_context *events;
    sulfur_ui_context *ui;
    sulfur_ui_control *first;
} fixture;

static int setup(void **state)
{
    static fixture f;
    f = (fixture){0};
    draw_calls = counting_shaders = faces_created = 0U;
    ok(sulfur_graphics_context_create(&f.graphics));
    /* The default font differs between machines, so the test brings its own. */
    ok(sulfur_font_load(font_path, &f.graphics->font.native));
    f.graphics->font.context = f.graphics;
    ok(sulfur_event_context_create(NULL, &f.events));
    ok(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = f.events, .graphics = f.graphics, .context_id = 5, .width = width, .height = height,
    }, &f.ui));
    static const char *const names[rows] = {"Display name", "Email address", "Language", "Time zone",
        "Notifications", "Appearance", "Storage", "Privacy"};
    for (int row = 0; row < rows; ++row) {
        const double y = 8 + row * 38;
        sulfur_ui_control *label = NULL;
        ok(sulfur_ui_label_create(f.ui, &label));
        ok(sulfur_ui_control_set_text(label, names[row]));
        ok(sulfur_ui_control_set_bounds(label, (sulfur_ui_rect){8, y, 150, 30}));
        sulfur_ui_text_field *field = NULL;
        ok(sulfur_ui_text_field_create(f.ui, &field));
        ok(sulfur_ui_text_field_set_text(field, "Sample value"));
        ok(sulfur_ui_control_set_bounds(sulfur_ui_text_field_control(field), (sulfur_ui_rect){166, y, 200, 30}));
        sulfur_ui_button *button = NULL;
        ok(sulfur_ui_button_create(f.ui, &button));
        ok(sulfur_ui_button_set_text(button, "Change"));
        ok(sulfur_ui_button_set_bounds(button, (sulfur_ui_rect){374, y, 98, 30}));
        if (row == 0) f.first = label;
    }
    *state = &f;
    return 0;
}

static int teardown(void **state)
{
    fixture *f = *state;
    sulfur_ui_context_destroy(f->ui);
    sulfur_event_context_destroy(f->events);
    ok(sulfur_graphics_context_destroy(f->graphics));
    count_reads = false;
    return 0;
}

static int setup_counting(void **state)
{
    count_reads = true;
    return setup(state);
}

static void draw(fixture *f, sulfur_graphics_target *target, size_t *primitives)
{
    ok(sulfur_graphics_begin(target, width, height, 1));
    ok(sulfur_graphics_set_orthographic(target, 0, width, 0, height));
    ok(sulfur_ui_render(f->ui, target, 1));
    *primitives = target->primitive_count;
    ok(sulfur_graphics_end(target));
    ok(sulfur_graphics_target_wait(target));
}

static void test_draws(void **state)
{
    fixture *f = *state;
    sulfur_graphics_target *target = NULL;
    ok(sulfur_graphics_offscreen_target_create(f->graphics, width, height, &target));
    size_t primitives = 0U;
    draw(f, target, &primitives);
    print_message("%u draws, %zu primitives\n", draw_calls, primitives);
    assert_int_equal(draw_calls, 1);
    assert_int_equal(primitives, 243);
    sulfur_graphics_target_destroy(target);
}

static void test_edge_reads(void **state)
{
    fixture *f = *state;
    sulfur_graphics_target *target = NULL;
    ok(sulfur_graphics_offscreen_target_create_hdr(f->graphics, width, height, &target));
    size_t primitives = 0U;
    draw(f, target, &primitives);
    assert_true(counting_shaders > 0U);
    static float pixels[width * height * 4];
    ok(sulfur_graphics_target_read_rgba32f(target, pixels, sizeof pixels / sizeof *pixels));
    double reads = 0.0, fragments = 0.0;
    for (size_t i = 0U; i < sizeof pixels / sizeof *pixels; i += 4U) {
        reads += pixels[i];
        fragments += pixels[i + 1U];
    }
    print_message("%.0f edge reads, %.0f fragments\n", reads, fragments);
    /* GPUs may differ on the few pixels whose center lies on a quad's edge. */
    assert_true(fabs(fragments - 174261.0) <= 0.01 * 174261.0);
    assert_true(fabs(reads - 2420018.0) <= 0.01 * 2420018.0);
    sulfur_graphics_target_destroy(target);
}

static void test_idle(void **state)
{
    fixture *f = *state;
    sulfur_pane *pane = NULL;
    ok(sulfur_pane_create_virtual(f->graphics, width, height, &pane));
    bool redrawn = false;
    ok(sulfur_ui_render_pane(f->ui, pane, NULL, NULL, &redrawn));
    assert_true(redrawn);
    const unsigned once = draw_calls;
    assert_true(once > 0U);
    for (int frame = 0; frame < 20; ++frame) {
        ok(sulfur_event_dispatch(f->events, 0U, NULL));
        ok(sulfur_ui_render_pane(f->ui, pane, NULL, NULL, &redrawn));
        assert_false(redrawn);
    }
    assert_int_equal(draw_calls, once);
    sulfur_pane_render_stats stats;
    ok(sulfur_pane_get_render_stats(pane, &stats));
    assert_int_equal(stats.render_count, 1);

    ok(sulfur_ui_control_set_text(f->first, "Full name"));
    ok(sulfur_ui_render_pane(f->ui, pane, NULL, NULL, &redrawn));
    assert_true(redrawn);
    assert_int_equal(draw_calls, 2U * once);
    sulfur_pane_destroy(pane);
}

static void test_font_setup(void **state)
{
    fixture *f = *state;
    sulfur_graphics_target *target = NULL;
    ok(sulfur_graphics_offscreen_target_create(f->graphics, width, height, &target));
    size_t primitives = 0U;
    draw(f, target, &primitives);
    ok(sulfur_ui_control_set_text(f->first, "Full name"));
    draw(f, target, &primitives);
    /* Every label uses the same font, which is set up for shaping once. */
    assert_int_equal(faces_created, 1);
    sulfur_graphics_target_destroy(target);
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    font_path = argv[1];
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup_teardown(test_draws, setup, teardown),
        cmocka_unit_test_setup_teardown(test_edge_reads, setup_counting, teardown),
        cmocka_unit_test_setup_teardown(test_idle, setup, teardown),
        cmocka_unit_test_setup_teardown(test_font_setup, setup, teardown),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}

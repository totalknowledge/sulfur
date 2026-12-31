#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/ui.h>
#include <sulfur/window.h>

enum { width = 200, height = 120 };

static const sulfur_graphics_color red = {1, 0, 0, 1};
static const sulfur_graphics_color green = {0, 1, 0, 1};
static const sulfur_graphics_color blue = {0, 0, 1, 1};

typedef struct fixture {
    sulfur_graphics_context *graphics;
    sulfur_event_context *events;
    sulfur_ui_context *ui;
    sulfur_pane *pane;
    unsigned invalidations;
} fixture;

typedef struct content {
    sulfur_graphics_color color;
    float x;
    unsigned drawn;
    sulfur_status status;
} content;

#define ok(status) assert_int_equal((status), SULFUR_STATUS_SUCCESS)

static void invalidated(void *user)
{
    ++((fixture *)user)->invalidations;
}

static int setup(void **state)
{
    static fixture f;
    f = (fixture){0};
    ok(sulfur_graphics_context_create(&f.graphics));
    ok(sulfur_event_context_create(NULL, &f.events));
    ok(sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = f.events, .graphics = f.graphics, .context_id = 3, .width = width, .height = height,
        .invalidate = invalidated, .invalidate_user = &f,
    }, &f.ui));
    ok(sulfur_pane_create_virtual(f.graphics, width, height, &f.pane));
    *state = &f;
    return 0;
}

static int teardown(void **state)
{
    fixture *f = *state;
    sulfur_ui_context_destroy(f->ui);
    sulfur_pane_destroy(f->pane);
    sulfur_event_context_destroy(f->events);
    ok(sulfur_graphics_context_destroy(f->graphics));
    return 0;
}

static sulfur_status draw_content(sulfur_ui_context *ui, sulfur_graphics_target *target, float scale, void *user)
{
    content *c = user;
    assert_non_null(ui);
    assert_true(scale == 1.0f);
    ++c->drawn;
    sulfur_status status = sulfur_graphics_fill_rect(target, c->x, 0, 20, 20, c->color);
    /* The harness puts the clip and mapping back for the controls. */
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_set_clip(target, 0, 0, 1, 1);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_mapping(target, sulfur_transform_scale_f32((sulfur_vec3f){3, 3, 1}));
    }
    return status == SULFUR_STATUS_SUCCESS ? c->status : status;
}

static uint64_t renders(const sulfur_pane *pane)
{
    sulfur_pane_render_stats stats;
    ok(sulfur_pane_get_render_stats(pane, &stats));
    return stats.render_count;
}

static void expect(fixture *f, bool redraw)
{
    bool redrawn = !redraw;
    const uint64_t before = renders(f->pane);
    ok(sulfur_ui_render_pane(f->ui, f->pane, NULL, NULL, &redrawn));
    assert_int_equal(redrawn, redraw);
    assert_int_equal(renders(f->pane) - before, redraw ? 1 : 0);
    assert_false(sulfur_ui_is_dirty(f->ui));
}

/* The change must dirty the interface, ask for a frame once, and be drawn once. */
static void changed(fixture *f)
{
    assert_true(sulfur_ui_is_dirty(f->ui));
    assert_int_equal(f->invalidations, 1);
    expect(f, true);
    expect(f, false);
    expect(f, false);
    f->invalidations = 0;
}

static void unchanged(fixture *f)
{
    assert_false(sulfur_ui_is_dirty(f->ui));
    assert_int_equal(f->invalidations, 0);
    expect(f, false);
}

static sulfur_pane *detached(void)
{
    sulfur_pane *pane = NULL;
    ok(sulfur_pane_create_detached(&pane));
    return pane;
}

static sulfur_layout_item item(double x, double y, double w, double h)
{
    return (sulfur_layout_item){.absolute = true, .x = x, .y = y,
        .width = {SULFUR_LAYOUT_SIZE_FIXED, w}, .height = {SULFUR_LAYOUT_SIZE_FIXED, h}};
}

static sulfur_pane *filled(sulfur_pane *parent, sulfur_graphics_color color, sulfur_layout_item place)
{
    sulfur_pane *pane = detached();
    ok(sulfur_pane_set_appearance(pane, &(sulfur_pane_appearance){.background = color, .opacity = 1}));
    if (parent != NULL) {
        ok(sulfur_pane_insert_pane(parent, pane, sulfur_pane_child_count(parent), &place));
    }
    return pane;
}

static void check_pixel(const fixture *f, unsigned x, unsigned y, sulfur_graphics_color color)
{
    static uint8_t pixels[width * height * 4];
    sulfur_graphics_texture *texture = NULL;
    sulfur_graphics_target *target = NULL;
    ok(sulfur_pane_get_texture(f->pane, &texture));
    ok(sulfur_graphics_offscreen_target_create(f->graphics, width, height, &target));
    ok(sulfur_graphics_begin(target, width, height, 1));
    ok(sulfur_graphics_draw_masked(target, 0, 0, width, height, texture, SULFUR_GRAPHICS_FILTER_NEAREST,
        NULL, SULFUR_GRAPHICS_FILTER_NEAREST, SULFUR_GRAPHICS_MASK_ALPHA, 1));
    ok(sulfur_graphics_end(target));
    ok(sulfur_graphics_target_read_rgba8(target, pixels, sizeof pixels));
    sulfur_graphics_target_destroy(target);
    const uint8_t *p = pixels + (y * width + x) * 4U;
    const float channels[] = {color.red, color.green, color.blue, color.alpha};
    for (unsigned i = 0; i < 4U; ++i) {
        assert_true(channels[i] > 0.5f ? p[i] > 240U : p[i] < 15U);
    }
}

static void idle_is_not_drawn(void **state)
{
    fixture *f = *state;
    sulfur_ui_button *button = NULL;
    ok(sulfur_ui_button_create(f->ui, &button));
    ok(sulfur_ui_button_set_text(button, "Idle"));
    ok(sulfur_ui_button_set_bounds(button, (sulfur_ui_rect){40, 40, 90, 30}));
    ok(sulfur_ui_focus_control(f->ui, sulfur_ui_button_control(button), true));
    content c = {.color = green, .x = 10};
    bool redrawn = false;
    ok(sulfur_ui_render_pane(f->ui, f->pane, draw_content, &c, &redrawn));
    assert_true(redrawn);
    for (unsigned i = 0; i < 50U; ++i) {
        ok(sulfur_ui_render_pane(f->ui, f->pane, draw_content, &c, &redrawn));
        assert_false(redrawn);
    }
    assert_int_equal(c.drawn, 1);
    assert_int_equal(renders(f->pane), 1);
    sulfur_pane_render_stats stats;
    ok(sulfur_pane_get_render_stats(f->pane, &stats));
    assert_int_equal(stats.reuse_count, 50);
    check_pixel(f, 15, 10, green);

    /* Setters that change nothing do not cost a frame. */
    f->invalidations = 0;
    ok(sulfur_ui_button_set_text(button, "Idle"));
    ok(sulfur_ui_set_region(f->ui, 0, 0, 0, width, height));
    ok(sulfur_ui_set_scaling(f->ui, NULL));
    assert_false(sulfur_ui_is_dirty(f->ui));
    assert_int_equal(f->invalidations, 0);

    /* What the callback reads belongs to the application, which invalidates the pane. */
    c.color = red;
    ok(sulfur_pane_invalidate(f->pane));
    ok(sulfur_ui_render_pane(f->ui, f->pane, draw_content, &c, &redrawn));
    assert_true(redrawn);
    check_pixel(f, 15, 10, red);
    content other = {.color = blue, .x = 60};
    ok(sulfur_ui_render_pane(f->ui, f->pane, draw_content, &other, &redrawn));
    assert_true(redrawn);
    check_pixel(f, 65, 10, blue);
    check_pixel(f, 15, 10, (sulfur_graphics_color){0});
}

static void pane_changes(void **state)
{
    fixture *f = *state;
    sulfur_pane *a = filled(f->pane, red, item(0, 0, 60, 60));
    sulfur_pane *b = filled(f->pane, green, item(40, 0, 60, 60));
    sulfur_pane *inner = filled(a, blue, item(0, 0, 10, 100));
    expect(f, true);
    expect(f, false);
    f->invalidations = 0;
    check_pixel(f, 5, 5, blue);
    check_pixel(f, 30, 5, red);
    check_pixel(f, 50, 5, green);

    ok(sulfur_pane_set_visible(b, true));
    unchanged(f);
    ok(sulfur_pane_set_visible(b, false));
    changed(f);
    check_pixel(f, 50, 5, red);
    ok(sulfur_pane_set_visible(b, true));
    changed(f);
    check_pixel(f, 50, 5, green);

    ok(sulfur_pane_set_stacking_order(a, 2));
    changed(f);
    check_pixel(f, 50, 5, red);
    ok(sulfur_pane_set_stacking_order(a, 2));
    unchanged(f);

    const sulfur_pane_layout scrolling = {.overflow = SULFUR_LAYOUT_SCROLL, .preferred_height = 200};
    ok(sulfur_pane_set_layout(a, &scrolling));
    changed(f);
    ok(sulfur_pane_set_layout(a, &scrolling));
    unchanged(f);
    ok(sulfur_pane_set_scroll(a, 0, 90));
    changed(f);
    check_pixel(f, 5, 5, blue);
    check_pixel(f, 5, 15, red);
    ok(sulfur_pane_set_scroll(a, 0, 90));
    unchanged(f);

    const sulfur_pane_appearance green_fill = {.background = green, .opacity = 1};
    ok(sulfur_pane_set_appearance(inner, &green_fill));
    changed(f);
    check_pixel(f, 5, 5, green);
    ok(sulfur_pane_set_appearance(inner, &green_fill));
    unchanged(f);

    ok(sulfur_pane_set_size(b, 90, 90));
    changed(f);
    ok(sulfur_pane_set_size(b, 90, 90));
    unchanged(f);

    sulfur_layout_item moved = item(100, 0, 60, 60);
    ok(sulfur_pane_insert_pane(f->pane, b, 0, &moved));
    changed(f);
    check_pixel(f, 150, 5, green);
    ok(sulfur_pane_insert_pane(a, b, 0, &moved));
    changed(f);
    ok(sulfur_pane_insert_pane(f->pane, b, 0, &moved));
    changed(f);
    ok(sulfur_pane_remove_child(f->pane, 0));
    changed(f);
    check_pixel(f, 150, 5, (sulfur_graphics_color){0});
    ok(sulfur_pane_set_visible(b, false));
    unchanged(f);
    sulfur_pane_destroy(b);
    unchanged(f);
    sulfur_pane_destroy(inner);
    changed(f);

    ok(sulfur_pane_set_size(f->pane, width - 1, height));
    changed(f);
    ok(sulfur_pane_set_size(f->pane, width - 1, height));
    unchanged(f);

    /* Several changes before a frame are drawn together. */
    ok(sulfur_pane_set_visible(a, false));
    ok(sulfur_pane_set_visible(a, true));
    ok(sulfur_pane_set_scroll(a, 0, 0));
    changed(f);
    sulfur_pane_destroy(a);
    changed(f);
}

static void detached_layout_changes(void **state)
{
    fixture *f = *state;
    sulfur_pane *root = filled(NULL, red, (sulfur_layout_item){0});
    sulfur_pane *child = filled(root, blue, item(20, 20, 20, 20));
    sulfur_ui_button *button = NULL;
    ok(sulfur_ui_button_create(f->ui, &button));
    sulfur_layout_item place = item(60, 60, 40, 20);
    ok(sulfur_pane_insert_control(root, sulfur_ui_button_control(button), 0, &place));
    ok(sulfur_pane_arrange(root, (sulfur_layout_rect){10, 10, 120, 100}));
    expect(f, true);
    f->invalidations = 0;
    check_pixel(f, 12, 12, red);
    check_pixel(f, 35, 35, blue);
    check_pixel(f, 5, 5, (sulfur_graphics_color){0});

    ok(sulfur_pane_arrange(root, (sulfur_layout_rect){10, 10, 120, 100}));
    unchanged(f);
    ok(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 120, 100}));
    changed(f);
    check_pixel(f, 5, 5, red);
    ok(sulfur_pane_set_visible(child, false));
    changed(f);
    check_pixel(f, 25, 25, red);
    ok(sulfur_ui_button_set_text(button, "Changed"));
    changed(f);
    ok(sulfur_ui_control_set_visible(sulfur_ui_button_control(button), false));
    changed(f);
    ok(sulfur_ui_set_region(f->ui, 0, 0, 0, width, height - 1));
    changed(f);

    /* A hidden tree is left out, and its return is noticed. */
    ok(sulfur_pane_set_visible(root, false));
    changed(f);
    check_pixel(f, 5, 5, (sulfur_graphics_color){0});
    ok(sulfur_pane_set_visible(root, true));
    changed(f);
    check_pixel(f, 5, 5, red);
    sulfur_ui_button_destroy(button);
    changed(f);
    sulfur_pane_destroy(child);
    sulfur_pane_destroy(root);
    unchanged(f);
}

static void tab_and_splitter_changes(void **state)
{
    fixture *f = *state;
    sulfur_pane *tabbed = detached();
    sulfur_layout_item place = item(0, 0, width, 60);
    ok(sulfur_pane_insert_pane(f->pane, tabbed, 0, &place));
    sulfur_pane *pages[2] = {filled(NULL, red, place), filled(NULL, blue, place)};
    sulfur_ui_tabs *tabs = NULL;
    ok(sulfur_ui_tabs_create(f->ui, tabbed, &(sulfur_ui_tabs_configuration){.strip_size = 20}, &tabs));
    for (size_t i = 0; i < 2U; ++i) {
        ok(sulfur_ui_tabs_insert(tabs, pages[i], i, &(sulfur_ui_tab_configuration){.label = i == 0 ? "A" : "B"}));
    }
    sulfur_pane *split = detached();
    place = item(0, 60, width, 60);
    ok(sulfur_pane_insert_pane(f->pane, split, 1, &place));
    ok(sulfur_pane_set_layout(split, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_ROW,
        .vertical = SULFUR_LAYOUT_STRETCH_Y}));
    sulfur_pane *sides[2] = {filled(NULL, green, place), filled(NULL, blue, place)};
    const sulfur_layout_item share = {.width = {SULFUR_LAYOUT_SIZE_FILL, 1}};
    ok(sulfur_pane_insert_pane(split, sides[0], 0, &share));
    ok(sulfur_pane_insert_pane(split, sides[1], 1, &share));
    sulfur_ui_splitter *splitter = NULL;
    ok(sulfur_ui_splitter_create(f->ui, sides[0], sides[1],
        &(sulfur_ui_splitter_configuration){.thickness = 4, .hit_size = 8, .keyboard_step = 8,
            .collapsible = true}, &splitter));
    expect(f, true);
    expect(f, false);
    f->invalidations = 0;
    check_pixel(f, 100, 40, red);
    check_pixel(f, 50, 90, green);

    ok(sulfur_ui_tabs_select(tabs, sulfur_pane_id(pages[1])));
    changed(f);
    check_pixel(f, 100, 40, blue);
    ok(sulfur_ui_tabs_select(tabs, sulfur_pane_id(pages[1])));
    unchanged(f);
    ok(sulfur_ui_tabs_move(tabs, sulfur_pane_id(pages[1]), 0));
    changed(f);
    ok(sulfur_ui_splitter_resize(splitter, 30));
    changed(f);
    check_pixel(f, 50, 90, blue);
    ok(sulfur_ui_splitter_collapse(splitter, true));
    changed(f);
    ok(sulfur_ui_splitter_restore(splitter));
    changed(f);
    sulfur_pane_destroy(tabbed);
    sulfur_pane_destroy(split);
    for (size_t i = 0; i < 2U; ++i) {
        sulfur_pane_destroy(pages[i]);
        sulfur_pane_destroy(sides[i]);
    }
}

static void empty_panes_are_reused(void **state)
{
    fixture *f = *state;
    expect(f, true);
    for (unsigned i = 0; i < 5U; ++i) {
        expect(f, false);
    }
    /* An interface that becomes empty clears what it drew before. */
    content c = {.color = red};
    ok(sulfur_ui_render_pane(f->ui, f->pane, draw_content, &c, NULL));
    check_pixel(f, 10, 10, red);
    expect(f, true);
    expect(f, false);
    check_pixel(f, 10, 10, (sulfur_graphics_color){0});

    /* The primitives accept an empty pane too. */
    sulfur_graphics_target *target = NULL;
    ok(sulfur_pane_invalidate(f->pane));
    assert_int_equal(sulfur_pane_frame_reuse(f->pane), SULFUR_STATUS_RESOURCE_BUSY);
    ok(sulfur_pane_frame_begin(f->pane, &target));
    assert_int_equal(sulfur_pane_frame_reuse(f->pane), SULFUR_STATUS_INVALID_ARGUMENT);
    ok(sulfur_pane_frame_end(f->pane));
    ok(sulfur_pane_frame_reuse(f->pane));

    /* A frame drawn by hand is not mistaken for the harness's own. */
    expect(f, true);
    expect(f, false);
}

static void failures_are_retried(void **state)
{
    fixture *f = *state;
    content c = {.color = red, .status = SULFUR_STATUS_UNSUPPORTED};
    bool redrawn = true;
    assert_int_equal(sulfur_ui_render_pane(NULL, f->pane, NULL, NULL, &redrawn), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_false(redrawn);
    assert_int_equal(sulfur_ui_render_pane(f->ui, NULL, NULL, NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    for (unsigned i = 1; i < 4U; ++i) {
        redrawn = true;
        assert_int_equal(sulfur_ui_render_pane(f->ui, f->pane, draw_content, &c, &redrawn),
            SULFUR_STATUS_UNSUPPORTED);
        assert_false(redrawn);
        assert_int_equal(c.drawn, i);
        assert_true(sulfur_ui_is_dirty(f->ui));
    }
    c.status = SULFUR_STATUS_SUCCESS;
    ok(sulfur_ui_render_pane(f->ui, f->pane, draw_content, &c, &redrawn));
    assert_true(redrawn);
    ok(sulfur_ui_render_pane(f->ui, f->pane, draw_content, &c, &redrawn));
    assert_false(redrawn);
    check_pixel(f, 10, 10, red);
}

static void one_context_in_two_panes(void **state)
{
    fixture *f = *state;
    sulfur_ui_button *button = NULL;
    ok(sulfur_ui_button_create(f->ui, &button));
    ok(sulfur_ui_button_set_bounds(button, (sulfur_ui_rect){0, 0, 90, 30}));
    sulfur_pane *second = NULL;
    ok(sulfur_pane_create_virtual(f->graphics, width, height, &second));
    for (unsigned round = 0; round < 2U; ++round) {
        bool redrawn = false;
        ok(sulfur_ui_render_pane(f->ui, second, NULL, NULL, &redrawn));
        assert_true(redrawn);
        expect(f, true);
        expect(f, false);
        ok(sulfur_ui_render_pane(f->ui, second, NULL, NULL, &redrawn));
        assert_false(redrawn);
        ok(sulfur_ui_button_set_text(button, "Both"));
    }
    sulfur_pane_destroy(second);
    expect(f, false);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup_teardown(idle_is_not_drawn, setup, teardown),
        cmocka_unit_test_setup_teardown(pane_changes, setup, teardown),
        cmocka_unit_test_setup_teardown(detached_layout_changes, setup, teardown),
        cmocka_unit_test_setup_teardown(tab_and_splitter_changes, setup, teardown),
        cmocka_unit_test_setup_teardown(empty_panes_are_reused, setup, teardown),
        cmocka_unit_test_setup_teardown(failures_are_retried, setup, teardown),
        cmocka_unit_test_setup_teardown(one_context_in_two_panes, setup, teardown),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}

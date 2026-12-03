#include <sulfur/compute.h>
#include <sulfur/embed/java.h>
#include <sulfur/embed/javascript.h>
#include <sulfur/embed/python.h>
#include <sulfur/embed/webassembly.h>
#include <sulfur/format/svg.h>
#include <sulfur/format/x3d.h>
#include <sulfur/graphics.h>
#include <sulfur/math/hash.h>
#include <sulfur/math/vector.h>
#include <sulfur/network.h>
#include <sulfur/scene.h>
#include <sulfur/ui/button.h>
#include <sulfur/ui.h>
#include <sulfur/version.h>
#include <sulfur/window.h>

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void check_primary(void)
{
    assert(strcmp(sulfur_version_string(), SULFUR_VERSION_STRING) == 0);
    assert(sulfur_version_major() == SULFUR_VERSION_MAJOR);
    assert(sulfur_version_year() == SULFUR_VERSION_YEAR);
    assert(sulfur_version_month() == SULFUR_VERSION_MONTH);
    assert(sulfur_version_day() == SULFUR_VERSION_DAY);
    assert(sulfur_vec3f_dot((sulfur_vec3f){1, 2, 3}, (sulfur_vec3f){4, 5, 6}) == 32);

    const sulfur_compute_program_desc invalid = {0};
    sulfur_compute_program *program = NULL;
    assert(sulfur_compute_program_create(&invalid, &program) == SULFUR_STATUS_INVALID_PROGRAM);
    assert(program == NULL);
    const unsigned char expected_digest[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
    };
    sulfur_sha256_digest digest;
    assert(sulfur_sha256_batch_fixed(NULL, "abc", 1, 3, &digest) == SULFUR_STATUS_SUCCESS);
    assert(memcmp(digest.bytes, expected_digest, sizeof(expected_digest)) == 0);

    sulfur_scene *scene = NULL;
    sulfur_scene_node group = sulfur_scene_node_default();
    group.name = "assembly";
    uint32_t definition, occurrence;
    assert(sulfur_scene_create(NULL, &scene) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_add_definition(scene, &group, &definition) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instantiate(scene, definition, UINT32_MAX, &occurrence) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance = NULL;
    assert(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_destroy(scene);
    assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);

    sulfur_svg *svg = NULL;
    sulfur_svg_info svg_info = {0};
    assert(sulfur_svg_load_string("<svg xmlns='http://www.w3.org/2000/svg' width='8' height='4'/>", &svg)
        == SULFUR_STATUS_SUCCESS);
    assert(sulfur_svg_get_info(svg, &svg_info) == SULFUR_STATUS_SUCCESS);
    assert(svg_info.intrinsic_pixel_width == 8 && svg_info.intrinsic_pixel_height == 4);
    sulfur_svg_destroy(svg);

    const char x3d[] = "<X3D profile='Interchange' version='3.3'><Scene><Transform DEF='Root'/></Scene></X3D>";
    sulfur_x3d_document *document = NULL;
    assert(sulfur_x3d_document_load_memory(x3d, sizeof(x3d) - 1, NULL, NULL, NULL, &document)
        == SULFUR_STATUS_SUCCESS);
    assert(sulfur_x3d_find_def(document, "Root") != NULL);
    sulfur_x3d_document_destroy(document);

    sulfur_window_config window;
    sulfur_window_config_default(&window);
    assert(window.width == 1280 && window.height == 720 && window.resizable);
    assert(sulfur_window_create(NULL, &window, NULL) == SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_button *button = NULL;
    sulfur_ui_button_state button_state = {0};
    assert(sulfur_event_context_create(NULL, &events) == SULFUR_STATUS_SUCCESS);
    const sulfur_ui_config ui_config = {.events = events, .context_id = 1, .width = 80, .height = 40};
    assert(sulfur_ui_context_create(&ui_config, &ui) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_button_create(ui, &button) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_button_set_enabled(button, false) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_button_get_state(button, &button_state) == SULFUR_STATUS_SUCCESS);
    assert(!button_state.enabled);
    sulfur_ui_context_destroy(ui);
    sulfur_event_context_destroy(events);

    sulfur_http_config http;
    sulfur_http_config_default(&http);
    char *url = NULL;
    assert(sulfur_http_resolve_url("https://example.invalid/assets/model.gltf", "../image.png", &http, &url)
        == SULFUR_STATUS_SUCCESS);
    assert(strcmp(url, "https://example.invalid/image.png") == 0);
    free(url);
}

static void check_graphics(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    unsigned char pixels[4 * 4 * 4] = {0};
    assert(sulfur_graphics_context_create(&graphics) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_offscreen_target_create(graphics, 4, 4, &target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_begin(target, 4, 4, 1) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_clear(target, (sulfur_graphics_color){1, 0, 0, 1}) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_end(target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels)) == SULFUR_STATUS_SUCCESS);
    for (size_t offset = 0; offset < sizeof(pixels); offset += 4) {
        assert(pixels[offset] == 255 && pixels[offset + 1] == 0 && pixels[offset + 2] == 0 && pixels[offset + 3] == 255);
    }
    sulfur_graphics_target_destroy(target);
    assert(sulfur_graphics_context_destroy(graphics) == SULFUR_STATUS_SUCCESS);
}

static void check_adapters(void)
{
    const sulfur_embed_adapter *const adapters[] = {
        sulfur_embed_javascript_adapter(), sulfur_embed_python_adapter(),
        sulfur_embed_webassembly_adapter(), sulfur_embed_java_adapter(),
    };
    sulfur_embed_registry *registry = NULL;
    assert(sulfur_embed_registry_create(&registry) == SULFUR_STATUS_SUCCESS);
    for (size_t index = 0; index < sizeof(adapters) / sizeof(*adapters); ++index) {
        const sulfur_embed_adapter *adapter = adapters[index];
        assert(sulfur_embed_registry_register(registry, adapter) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_embed_registry_find(registry, adapter->name) == adapter);

        sulfur_embed_context *context = NULL;
        sulfur_embed_diagnostic diagnostic = {0};
        assert(sulfur_embed_context_create(adapter, NULL, &context, &diagnostic) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_embed_context_initialize(context) == SULFUR_STATUS_SUCCESS);
        if (index < 2) {
            const sulfur_embed_request request = {
                .operation = SULFUR_EMBED_EVALUATE,
                .as.evaluate = {.source = "6 * 7", .size = 5U, .expression = true},
            };
            sulfur_embed_value value = {0};
            int64_t number = 0;
            assert(sulfur_embed_execute(context, &request, &value) == SULFUR_STATUS_SUCCESS);
            assert(sulfur_embed_value_to_i64(&value, &number) == SULFUR_STATUS_SUCCESS && number == 42);
            sulfur_embed_value_release(&value);
        }
        assert(sulfur_embed_context_destroy(context) == SULFUR_STATUS_SUCCESS);
    }
    assert(sulfur_embed_registry_count(registry) == sizeof(adapters) / sizeof(*adapters));
    sulfur_embed_registry_destroy(registry);
}

int main(void)
{
    check_primary();
    check_graphics();
    check_adapters();
    return 0;
}

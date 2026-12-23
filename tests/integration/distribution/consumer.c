#include <sulfur/audio.h>
#include <sulfur/audio/pipewire.h>
#include <sulfur/cache.h>
#include <sulfur/compute.h>
#include <sulfur/embed/java.h>
#include <sulfur/embed/javascript.h>
#include <sulfur/embed/python.h>
#include <sulfur/embed/sandbox.h>
#include <sulfur/embed/webassembly.h>
#include <sulfur/format.h>
#include <sulfur/format/asset.h>
#include <sulfur/format/audio.h>
#include <sulfur/format/image.h>
#include <sulfur/format/scene_document.h>
#include <sulfur/format/svg.h>
#include <sulfur/format/x3d.h>
#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/graphics.h>
#include <sulfur/graphics_mesh.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/math.h>
#include <sulfur/math/hash.h>
#include <sulfur/math/vector.h>
#include <sulfur/network.h>
#include <sulfur/scene.h>
#include <sulfur/ui/button.h>
#include <sulfur/ui.h>
#include <sulfur/version.h>
#include <sulfur/video_vulkan.h>
#include <sulfur/window.h>

#include <assert.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check_x3d_audio(void)
{
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene><AudioDestination>"
        "<BufferAudioSource sampleRate='48000' numberOfChannels='1' loop='true' "
        "buffer='0.25 0.5' playbackRate='-1'/></AudioDestination></Scene></X3D>";
    sulfur_x3d_document *document;
    assert(sulfur_x3d_document_load_memory(xml, sizeof(xml) - 1U, NULL, NULL, NULL, &document) == SULFUR_STATUS_SUCCESS);
    sulfur_x3d *model;
    assert(sulfur_x3d_document_convert(document, NULL, &model) == SULFUR_STATUS_SUCCESS);
    sulfur_x3d_document_destroy(document);
    sulfur_scene_instance *instance;
    assert(sulfur_scene_instance_create(sulfur_x3d_get_scene(model), &instance) == SULFUR_STATUS_SUCCESS);
    sulfur_x3d_runtime *runtime;
    assert(sulfur_x3d_runtime_create(model, instance, &runtime) == SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout layout;
    assert(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_MONO, &layout) == SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer;
    assert(sulfur_audio_renderer_create(&layout, 48000U, 1U, &renderer) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_x3d_runtime_enable_audio(runtime, &(sulfur_x3d_audio_configuration){
        .renderer = renderer, .sample_rate = 48000U, .time_origin = 1.0}) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_x3d_runtime_step(runtime, 1.0, 1.0f) == SULFUR_STATUS_SUCCESS);
    float samples[2];
    const sulfur_audio_buffer_view output = {.format = {.layout = SULFUR_AUDIO_PLANAR,
        .sample_type = SULFUR_AUDIO_SAMPLE_F32, .sample_rate = 48000U, .channel_count = 1U,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}}, .planes = {samples}, .frames = 2U};
    assert(sulfur_x3d_runtime_render_audio(runtime, 0, &output, 1) == SULFUR_STATUS_SUCCESS);
    assert(samples[0] == 0.5f && samples[1] == 0.25f);
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
}

static sulfur_status load_consumer_resource(const char *source, const char *url, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    (void)source;
    (void)user;
    (void)location;
    static const char obj[] = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    static const char image[] = "P6\n1 1\n255\n\xff\0\0";
    if (strcmp(url, "consumer://fixture/scene") == 0) {
        *resource = (sulfur_asset_resource){.data = obj, .size = sizeof(obj) - 1U};
    } else if (strcmp(url, "consumer://fixture/image") == 0) {
        *resource = (sulfur_asset_resource){.data = image, .size = sizeof(image) - 1U};
    } else {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    return resource->size <= limit ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

static sulfur_status load_consumer_image(void *user)
{
    return sulfur_image_load("consumer://fixture/image", NULL, user);
}

static sulfur_status load_consumer_scene(void *user)
{
    return sulfur_scene_load("consumer://fixture/scene", user);
}

static void check_scene_document(void)
{
    assert(sulfur_asset_provider_register("consumer", load_consumer_resource, NULL) == SULFUR_STATUS_SUCCESS);
    sulfur_asset_cache *cache;
    assert(sulfur_asset_cache_create(0, &cache) == SULFUR_STATUS_SUCCESS);
    sulfur_image *image, *same_image;
    assert(sulfur_asset_cache_run(cache, load_consumer_image, &image) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_asset_cache_run(cache, load_consumer_image, &same_image) == SULFUR_STATUS_SUCCESS);
    assert(image == same_image);
    sulfur_image_destroy(same_image);
    sulfur_image_destroy(image);
    sulfur_scene_document *document, *same_scene;
    assert(sulfur_asset_cache_run(cache, load_consumer_scene, &document) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_asset_cache_run(cache, load_consumer_scene, &same_scene) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_document_get_scene(document) == sulfur_scene_document_get_scene(same_scene));
    sulfur_scene_document_destroy(same_scene);
    sulfur_asset_cache_destroy(cache);
    assert(sulfur_asset_provider_unregister("consumer") == SULFUR_STATUS_SUCCESS);
    sulfur_scene_document_information info;
    assert(sulfur_scene_document_get_information(document, &info) == SULFUR_STATUS_SUCCESS);
    assert(info.format == SULFUR_SCENE_DOCUMENT_OBJ);
    sulfur_scene_instance *instance;
    assert(sulfur_scene_document_instance_create(document, &instance) == SULFUR_STATUS_SUCCESS);
    uint32_t mesh_occurrence;
    assert(sulfur_scene_instance_find_occurrence(instance, UINT32_MAX, "Mesh", &mesh_occurrence) == SULFUR_STATUS_SUCCESS);
    assert(mesh_occurrence != UINT32_MAX);
    uint32_t viewpoint = sulfur_scene_instance_binding(instance, SULFUR_SCENE_BIND_VIEWPOINT).occurrence;
    sulfur_scene_camera_pose pose;
    assert(sulfur_scene_instance_camera_pose(instance, viewpoint, 1.f, &pose) == SULFUR_STATUS_SUCCESS);
    assert(pose.pivot.x == .5 && pose.pivot.y == .5);
    assert(sulfur_scene_instance_set_hidden(instance, mesh_occurrence, true) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
    bool visible = true;
    assert(sulfur_scene_instance_get_visible(instance, mesh_occurrence, &visible) == SULFUR_STATUS_SUCCESS);
    assert(!visible);
    assert(sulfur_animation_apply_layers(instance, NULL, 0U) == SULFUR_STATUS_SUCCESS);
    sulfur_mat4d basis;
    assert(sulfur_coordinate_axes_transform_f64((int[]){-1, 2, 3}, (int[]){1, 2, 3}, 2., &basis) ==
        SULFUR_STATUS_SUCCESS);
    sulfur_vec3d translation, scaling;
    sulfur_quatd rotation;
    assert(sulfur_transform_decompose_trs_f64(basis, &translation, &rotation, &scaling) == SULFUR_STATUS_SUCCESS);
    assert(scaling.x == -2. && scaling.y == 2. && scaling.z == 2.);
    sulfur_scene_document_runtime *runtime;
    assert(sulfur_scene_document_runtime_create(document, instance, NULL, &runtime) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_document_runtime_step(runtime, 1.0, 1.0f) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
}

static void check_primary(void)
{
    assert(strcmp(sulfur_version_string(), SULFUR_VERSION_STRING) == 0);
    sulfur_cache *cache;
    sulfur_cache_stats stats;
    assert(sulfur_cache_create(&(sulfur_cache_description){.budget_bytes = 4096}, &cache) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_cache_get_stats(cache, &stats) == SULFUR_STATUS_SUCCESS);
    assert(stats.budget_bytes == 4096 && stats.entry_count == 0);
    assert(sulfur_cache_destroy(cache) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_version_major() == SULFUR_VERSION_MAJOR);
    assert(sulfur_version_year() == SULFUR_VERSION_YEAR);
    assert(sulfur_version_month() == SULFUR_VERSION_MONTH);
    assert(sulfur_version_day() == SULFUR_VERSION_DAY);
    assert(sulfur_vec3f_dot((sulfur_vec3f){1, 2, 3}, (sulfur_vec3f){4, 5, 6}) == 32);

    const sulfur_vec2d profile[] = {{0,0},{-2,-1},{-2,1},{0,0},{2,1},{2,-1},{0,0}};
    const sulfur_vec3d spine[] = {{0,0,0},{0,1,0}};
    const sulfur_primitive_extrusion_description extrusion = {.cross_section = profile, .cross_section_count = 7,
        .spine = spine, .spine_count = 2, .closed_profile = true, .begin_cap = true, .retain_sources = true};
    const sulfur_extrusion_options extrusion_options = {.split_touching_caps = true};
    sulfur_extrusion_result extrusion_result;
    sulfur_primitive_mesh *sweep;
    assert(sulfur_primitive_extrusion_ex(&extrusion,NULL,&extrusion_options,&sweep,&extrusion_result) == SULFUR_STATUS_SUCCESS);
    assert(extrusion_result.split_caps == 1 && sweep->section_count == 2);
    sulfur_mesh_mappings mappings;
    void *mapping_storage;
    size_t mapping_bytes;
    assert(sulfur_mesh_map_primitive_sources(sweep,4096,&mappings,&mapping_storage,&mapping_bytes) == SULFUR_STATUS_SUCCESS);
    assert(mapping_bytes > 0 && mappings.corner_count == 42 && mappings.corners[36].face == UINT32_MAX);
    free(mapping_storage);
    sulfur_primitive_mesh_destroy(sweep);

    const uint32_t value = UINT32_C(0x87654321);
    uint32_t readback = 0U;
    sulfur_buffer *buffer = NULL;
    const sulfur_buffer_description buffer_desc = {.size = sizeof(value), .usage = SULFUR_BUFFER_STORAGE,
        .preference = SULFUR_MEMORY_HOST};
    assert(sulfur_buffer_create(&buffer_desc, &buffer) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_buffer_write(buffer, 0U, &value, sizeof(value)) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_buffer_read(buffer, 0U, &readback, sizeof(readback)) == SULFUR_STATUS_SUCCESS);
    assert(readback == value);
    sulfur_buffer_destroy(buffer);
    const sulfur_compute_program_description invalid = {0};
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
    sulfur_sha256_stream stream;
    assert(sulfur_sha256_init(&stream) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_sha256_update(&stream, "a", 1) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_sha256_update(&stream, "bc", 2) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_sha256_finish(&stream, &digest) == SULFUR_STATUS_SUCCESS);
    assert(memcmp(digest.bytes, expected_digest, sizeof(expected_digest)) == 0);
    const uint8_t key[32] = {0};
    uint8_t signature[64] = {0};
    memset(signature + 32, 255, 32);
    bool valid = true;
    assert(sulfur_ed25519_verify(key, signature, NULL, 0, &valid) == SULFUR_STATUS_SUCCESS);
    assert(!valid);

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
    sulfur_scene_node part = sulfur_scene_node_default();
    const sulfur_scene_asset subscene = {.nodes = &part, .node_count = 1, .unit_meters = 1};
    sulfur_scene_subscene_mapping mapping;
    assert(sulfur_scene_instance_replace_subscene(instance, definition, &subscene, 2, NULL, NULL, &mapping)
           == SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *composed = NULL;
    assert(sulfur_scene_get_subscene(sulfur_scene_instance_get_asset(instance), definition, &composed, &mapping)
           == SULFUR_STATUS_SUCCESS);
    assert(composed == &subscene && mapping.definition != 0);
    sulfur_scene_state *saved = NULL, *loaded = NULL;
    const void *saved_bytes = NULL;
    size_t saved_size = 0;
    assert(sulfur_scene_state_create(&saved) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instance_capture_state(instance, saved) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_state_serialize(saved, &saved_bytes, &saved_size) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_state_deserialize(saved_bytes, saved_size, &loaded) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instance_restore_state(instance, loaded) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_state_destroy(loaded);
    sulfur_scene_state_destroy(saved);
    sulfur_post_process post = sulfur_post_process_default();
    post.bloom.enabled = true;
    assert(sulfur_post_process_validate(&post) == SULFUR_STATUS_SUCCESS && sulfur_post_process_active(&post));
    sulfur_scene_instance_destroy(instance);

    const uint8_t pixel[4] = {255, 128, 0, 255};
    const sulfur_image_information pixel_info = {.width = 1, .height = 1, .stride = 4, .byte_count = 4};
    sulfur_image *image = NULL, *retained = NULL;
    assert(sulfur_image_create(&pixel_info, pixel, NULL, &image) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_image_retain(image, &retained) == SULFUR_STATUS_SUCCESS && retained == image);
    sulfur_image_destroy(image);
    sulfur_image_information retained_info;
    assert(sulfur_image_get_information(retained, &retained_info) == SULFUR_STATUS_SUCCESS && retained_info.width == 1);
    sulfur_image_destroy(retained);

    sulfur_svg *svg = NULL;
    sulfur_svg_information svg_info = {0};
    assert(sulfur_svg_load_string("<svg xmlns='http://www.w3.org/2000/svg' width='8' height='4'/>", &svg)
        == SULFUR_STATUS_SUCCESS);
    assert(sulfur_svg_get_information(svg, &svg_info) == SULFUR_STATUS_SUCCESS);
    assert(svg_info.intrinsic_pixel_width == 8 && svg_info.intrinsic_pixel_height == 4);
    sulfur_svg_destroy(svg);

    const char x3d[] = "<X3D profile='Interchange' version='3.3'><Scene><Transform DEF='Root'/></Scene></X3D>";
    sulfur_x3d_document *document = NULL;
    assert(sulfur_x3d_document_load_memory(x3d, sizeof(x3d) - 1, NULL, NULL, NULL, &document)
        == SULFUR_STATUS_SUCCESS);
    assert(sulfur_x3d_find_def(document, "Root") != NULL);
    sulfur_x3d_document_destroy(document);
    check_x3d_audio();
    check_scene_document();

    sulfur_window_configuration window;
    sulfur_window_configuration_default(&window);
    assert(window.width == 1280 && window.height == 720 && window.resizable);
    assert(sulfur_window_create(NULL, &window, NULL) == SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_ui_button *button = NULL;
    sulfur_ui_button_state button_state = {0};
    assert(sulfur_event_context_create(NULL, &events) == SULFUR_STATUS_SUCCESS);
    const sulfur_ui_configuration ui_config = {.events = events, .context_id = 1, .width = 80, .height = 40};
    assert(sulfur_ui_context_create(&ui_config, &ui) == SULFUR_STATUS_SUCCESS);
    sulfur_ui_control *label = NULL;
    assert(sulfur_ui_label_create(ui, &label) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_control_set_text(label, "Ready") == SULFUR_STATUS_SUCCESS);
    sulfur_ui_accessibility accessible;
    assert(sulfur_ui_control_get_accessibility(label, &accessible) == SULFUR_STATUS_SUCCESS);
    assert(accessible.role == SULFUR_UI_ROLE_LABEL && strcmp(accessible.name, "Ready") == 0);
    sulfur_ui_label_destroy(label);
    assert(sulfur_window_set_application_icon(NULL, NULL) == SULFUR_STATUS_INVALID_ARGUMENT);
    assert(sulfur_ui_button_create(ui, &button) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_button_set_enabled(button, false) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_button_get_state(button, &button_state) == SULFUR_STATUS_SUCCESS);
    assert(!button_state.enabled);
    sulfur_ui_selection_group *selection_group = NULL;
    sulfur_ui_radio_button *radio = NULL;
    sulfur_ui_switch *toggle = NULL;
    assert(sulfur_ui_selection_group_create(ui, &selection_group) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_radio_button_create(ui, &radio) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_radio_button_set_group(radio, selection_group) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_radio_button_is_selected(radio));
    assert(sulfur_ui_selection_group_selected(selection_group) ==
        sulfur_ui_control_id(sulfur_ui_radio_button_control(radio)));
    assert(sulfur_ui_button_set_group(button, selection_group) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_button_get_group(button) == selection_group);
    assert(sulfur_ui_button_set_selected(button, true) == SULFUR_STATUS_SUCCESS);
    assert(!sulfur_ui_radio_button_is_selected(radio));
    assert(sulfur_ui_button_get_state(button, &button_state) == SULFUR_STATUS_SUCCESS && button_state.selected);
    sulfur_pane *button_row = NULL;
    assert(sulfur_pane_create_detached(&button_row) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_pane_set_layout(button_row, &(sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_ROW}) ==
        SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_pane_set_buttons_connected(button_row, true) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_pane_insert_control(button_row, sulfur_ui_button_control(button), 0U,
        &(sulfur_layout_item){0}) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_switch_create(ui, &toggle) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_switch_set_value(toggle, true, true) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_switch_get_value(toggle));
    static const char ppm[] = "P6\n1 1\n255\n" "\xff\0\0";
    sulfur_visual *artwork = NULL;
    assert(sulfur_visual_load_memory(ppm, sizeof(ppm) - 1U, NULL, &artwork) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_control_set_icon(sulfur_ui_button_control(button), artwork, 12, 12) == SULFUR_STATUS_SUCCESS);
    const sulfur_ui_artwork background = {.layer = SULFUR_UI_ARTWORK_BACKGROUND};
    assert(sulfur_ui_control_set_skin(sulfur_ui_switch_control(toggle), &background, artwork) == SULFUR_STATUS_SUCCESS);
    sulfur_ui_dropdown *dropdown = NULL;
    const sulfur_ui_dropdown_item options[] = {{.id = 1U, .label = "Profile", .value = 67U}};
    assert(sulfur_ui_dropdown_create(ui, SULFUR_UI_DROPDOWN_SELECT, "Choose", &dropdown) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_dropdown_set_items(dropdown, options, 1U) == SULFUR_STATUS_SUCCESS);
    sulfur_ui_dropdown_choice choice;
    assert(sulfur_ui_dropdown_get_selection(dropdown, &choice) == SULFUR_STATUS_SUCCESS);
    assert(choice.item_id == 1U && choice.value == 67U && strcmp(choice.label, "Profile") == 0);
    sulfur_pane *tab_host = NULL, *tab_page = NULL;
    sulfur_ui_tabs *tabs = NULL;
    assert(sulfur_pane_create_detached(&tab_host) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_pane_create_detached(&tab_page) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_tabs_create(ui, tab_host, NULL, &tabs) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_tabs_insert(tabs, tab_page, 0U,
        &(sulfur_ui_tab_configuration){.label = "Details"}) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_pane_id(tab_page) != 0U && sulfur_ui_tabs_selected(tabs) == sulfur_pane_id(tab_page));
    sulfur_ui_text_field *edit = NULL;
    assert(sulfur_ui_text_field_create(ui, &edit) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_text_field_configure(edit, &(sulfur_ui_text_field_configuration){.multiline = true}) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_text_field_set_text(edit, "one\ntwo") == SULFUR_STATUS_SUCCESS);
    assert(strcmp(sulfur_ui_text_field_text(edit), "one\ntwo") == 0);
    sulfur_ui_modal *dialog = NULL;
    sulfur_ui_modal_variant_configuration dialog_config;
    sulfur_ui_modal_dialog_configuration_default(SULFUR_UI_MODAL_INFORMATION, &dialog_config);
    assert(sulfur_ui_modal_create(ui, &dialog) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_modal_configure(dialog, &dialog_config) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_modal_open(dialog) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_modal_is_open(dialog));
    sulfur_ui_modal_destroy(dialog);
    sulfur_ui_collection *list = NULL;
    assert(sulfur_ui_collection_create(ui, NULL, &list) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_collection_insert(list, &(sulfur_ui_collection_item){.id = 11, .text = "Profile"}) ==
        SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_collection_is_selected(list, 11));
    sulfur_ui_progress *progress = NULL;
    assert(sulfur_ui_progress_create(ui, &progress) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_progress_set_value(progress, 25) == SULFUR_STATUS_SUCCESS);
    sulfur_ui_context_destroy(ui);
    sulfur_pane_destroy(button_row);
    sulfur_visual_destroy(artwork);
    assert(sulfur_pane_get_parent(tab_page) == NULL);
    sulfur_pane_destroy(tab_page);
    sulfur_pane_destroy(tab_host);
    sulfur_event_context_destroy(events);

    sulfur_http_configuration http;
    sulfur_http_configuration_default(&http);
    char *url = NULL;
    assert(sulfur_http_resolve_url("https://example.invalid/assets/model.gltf", "../image.png", &http, &url)
        == SULFUR_STATUS_SUCCESS);
    assert(strcmp(url, "https://example.invalid/image.png") == 0);
    free(url);

    sulfur_audio_context *audio = NULL;
    assert(sulfur_audio_context_create(&audio) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_audio_context_backend(audio) == NULL);
    assert(sulfur_audio_backend_shutdown(audio) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_audio_backend_initialize(audio, NULL) == SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_status audio_status = sulfur_audio_backend_initialize(audio, sulfur_audio_pipewire_backend());
    assert(audio_status == SULFUR_STATUS_SUCCESS || audio_status == SULFUR_STATUS_INITIALIZATION_FAILED);
    if (audio_status == SULFUR_STATUS_SUCCESS) {
        size_t audio_devices = 0;
        assert(sulfur_audio_device_refresh(audio) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_audio_device_count(audio, &audio_devices) == SULFUR_STATUS_SUCCESS);
    }
    assert(sulfur_audio_backend_shutdown(audio) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_audio_backend_initialize(audio, sulfur_audio_offline_backend()) == SULFUR_STATUS_SUCCESS);
    sulfur_audio_playback_description offline = {
        .format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32, .layout = SULFUR_AUDIO_INTERLEAVED, .sample_rate = 48000,
                   .channel_count = 1, .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},
        .queue_frames = 4,
    };
    sulfur_audio_stream *offline_stream = NULL;
    assert(sulfur_audio_playback_create(audio, &offline, &offline_stream) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_audio_stream_start(offline_stream) == SULFUR_STATUS_SUCCESS);
    float tone[2] = {0.5f, -0.5f};
    float rendered[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    sulfur_audio_buffer_view tone_view = {.format = offline.format, .planes = {tone}, .frames = 2};
    sulfur_audio_buffer_view rendered_view = {.format = offline.format, .planes = {rendered}, .frames = 4};
    size_t tone_frames = 0;
    assert(sulfur_audio_stream_write_at(offline_stream, &tone_view, 1, &tone_frames) == SULFUR_STATUS_SUCCESS);
    assert(tone_frames == 2);
    assert(sulfur_audio_offline_render(offline_stream, &rendered_view) == SULFUR_STATUS_SUCCESS);
    assert(rendered[0] == 0.0f && rendered[1] == 0.5f && rendered[2] == -0.5f && rendered[3] == 0.0f);

    sulfur_math_context *math = NULL;
    sulfur_audio_mixer *mixer = NULL;
    sulfur_audio_destination *destination = NULL;
    assert(sulfur_math_context_create(&math) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_audio_mixer_create(&offline.format, 2U, &mixer) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_audio_mixer_set_acceleration(mixer, sulfur_math_context_executor(math)) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_audio_destination_create_stream(offline_stream, 2U, &destination) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_audio_mixer_service_stream(mixer, destination, 4U, 2U, &tone_frames) == SULFUR_STATUS_SUCCESS);
    assert(tone_frames == 4U);
    float pressure[9] = {[4] = 1.0f};
    assert(sulfur_acoustic_wave_2d_f32(math, pressure, pressure, pressure, 3U, 3U,
                                      1.0f, 1.0f, 1.0f, 0.25f, 1U, SULFUR_HEAT_BC_DIRICHLET) ==
           SULFUR_STATUS_SUCCESS);
    assert(pressure[4] == 0.75f);
    sulfur_audio_destination_destroy(destination);
    sulfur_audio_mixer_destroy(mixer);
    sulfur_math_context_destroy(math);

    const sulfur_audio_clock clock = {.sample_rate = 48000U, .monotonic_ns = 1000000000U, .timed = true};
    sulfur_audio_video_sync_result video;
    assert(sulfur_audio_video_sync(&clock, 0U, 0U, 0U, 40000000U, clock.monotonic_ns, &video) ==
           SULFUR_STATUS_SUCCESS);
    assert(video.action == SULFUR_AUDIO_VIDEO_PRESENT);
    const sulfur_audio_opus_stream_description remote = {.stream_id = 7U, .channel_count = 1U, .packet_frames = 120U};
    sulfur_audio_opus_sender *sender;
    sulfur_audio_opus_receiver *receiver;
    assert(sulfur_audio_opus_sender_create(&remote, NULL, &sender) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_audio_opus_receiver_create(&remote, 0U, &receiver) == SULFUR_STATUS_SUCCESS);
    float packet_pcm[120] = {0};
    sulfur_audio_buffer_view packet_view = {.format = offline.format, .planes = {packet_pcm}, .frames = 120U};
    unsigned char datagram[SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE];
    size_t datagram_size;
    assert(sulfur_audio_opus_sender_encode(sender, 100U, &packet_view, NULL, datagram, sizeof(datagram), &datagram_size) ==
           SULFUR_STATUS_SUCCESS);
    assert(sulfur_audio_opus_receiver_push(receiver, datagram, datagram_size, 1000U) == SULFUR_STATUS_SUCCESS);
    sulfur_audio_opus_playout playout;
    assert(sulfur_audio_opus_receiver_playout(receiver, 1000U, 0U, &playout) == SULFUR_STATUS_SUCCESS);
    assert(playout.media_frame == 100U && playout.kind == SULFUR_AUDIO_OPUS_RECEIVED);
    sulfur_audio_opus_receiver_destroy(receiver);
    sulfur_audio_opus_sender_destroy(sender);

    sulfur_audio_context_destroy(audio);

    sulfur_audio_format wav_format = offline.format;
    wav_format.sample_type = SULFUR_AUDIO_SAMPLE_S16;
    sulfur_audio_encoder *wav_encoder = NULL;
    assert(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &wav_format, &wav_encoder) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_audio_encoder_write(wav_encoder, &rendered_view) == SULFUR_STATUS_SUCCESS);
    const void *wav_bytes = NULL;
    size_t wav_size = 0;
    assert(sulfur_audio_encoder_finish(wav_encoder, &wav_bytes, &wav_size) == SULFUR_STATUS_SUCCESS);
    sulfur_audio_decoder *wav_decoder = NULL;
    assert(sulfur_audio_load_memory(wav_bytes, wav_size, &wav_decoder) == SULFUR_STATUS_SUCCESS);
    float decoded[4] = {0};
    sulfur_audio_buffer_view decoded_view = {.format = offline.format, .planes = {decoded}, .frames = 4};
    size_t decoded_frames = 0;
    assert(sulfur_audio_decoder_read(wav_decoder, &decoded_view, &decoded_frames) == SULFUR_STATUS_SUCCESS);
    assert(decoded_frames == 4 && decoded[1] == 0.5f && decoded[2] == -0.5f);
    sulfur_audio_decoder_destroy(wav_decoder);
    sulfur_audio_encoder_destroy(wav_encoder);
}

static void check_iamf_object(void)
{
    const unsigned char iamf[] = {
        0xf8,6,'i','a','m','f',5,5,
        0,14,0,'i','p','c','m',8,0,0,1,16,0,0,0xbb,0x80,
        8,8,0,0x40,0,1,0,0,1,1,
        0x10,41,0,0,1,1,0,0x20,13,1,3,1,0xc0,0xbb,1,0x80,0x0f,0,127,0,0xfa,0,
        2,0x80,0xf7,2,0x80,0xfa,0,3,0x80,0xf7,2,0x80,0,0,1,0x80,0,0xe8,0,0,0,
        0x18,7,1,4,4,0,0xf1,0,127,
        0x30,16,0,64,0,64,0,64,0,64,0,64,0,64,0,64,0,64,
    };
    sulfur_iamf_document *document;
    assert(sulfur_iamf_document_parse(iamf, sizeof(iamf), &document) == SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource *rendered;
    assert(sulfur_iamf_render(document, 0, NULL, false, &rendered) == SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view view;
    assert(sulfur_audio_resource_get_view(rendered, &view) == SULFUR_STATUS_SUCCESS);
    assert(view.frames == 8 && view.format.channel_count == 2);
    const float *left = view.planes[0], *right = view.planes[1];
    assert(left[0] < 0.00001f && right[0] > 0.125f && right[0] < 0.126f);
    sulfur_audio_resource_destroy(rendered);
    sulfur_iamf_document_destroy(document);
}

static void check_graphics(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    unsigned char pixels[4 * 4 * 4] = {0};
    assert(sulfur_graphics_context_create(&graphics) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_shader *shader = NULL;
    assert(sulfur_graphics_shader_create(graphics, NULL, &shader) == SULFUR_STATUS_INVALID_ARGUMENT);
    assert(sulfur_graphics_compute_shader_create(graphics, NULL, &shader) == SULFUR_STATUS_INVALID_ARGUMENT);
    assert(sulfur_graphics_scene_renderer_set_occurrence_shader(NULL, 0, 0, NULL) == SULFUR_STATUS_INVALID_ARGUMENT);
    assert(sulfur_graphics_offscreen_target_create(graphics, 4, 4, &target) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_texture *storage = NULL;
    assert(sulfur_graphics_storage_texture_create(graphics, 4, 4, SULFUR_IMAGE_RGBA8, &storage) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_texture_destroy(storage) == SULFUR_STATUS_SUCCESS);
    static const float vertices[][9] = {
        {-1, -1, 0, 1, 0, 0, 1, 0, 0}, {1, -1, 0, 1, 0, 0, 1, 0, 0}, {0, 1, 0, 1, 0, 0, 1, 0, 0},
    };
    sulfur_buffer *buffer = NULL;
    assert(sulfur_graphics_buffer_create(graphics, &(sulfur_buffer_description){.size = sizeof vertices,
        .usage = SULFUR_BUFFER_VERTEX | SULFUR_BUFFER_STORAGE}, &buffer) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_buffer_write(buffer, 0U, vertices, sizeof vertices) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_geometry *geometry = NULL;
    assert(sulfur_graphics_geometry_create_from_buffers(graphics, &(sulfur_graphics_geometry_buffers){
        .vertices = buffer, .vertex_count = 3U, .topology = SULFUR_GRAPHICS_TRIANGLES,
        .bounds = {{-1, -1, 0}, {1, 1, 0}},
    }, &geometry) == SULFUR_STATUS_SUCCESS);
    sulfur_buffer_destroy(buffer);
    sulfur_primitive_mesh *primitive = NULL;
    assert(sulfur_primitive_sphere(1.0f, 8U, 4U, NULL, &primitive) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_mesh *mesh = NULL;
    assert(sulfur_graphics_mesh_create_from_primitive(graphics, primitive, &mesh) == SULFUR_STATUS_SUCCESS);
    sulfur_primitive_mesh_destroy(primitive);
    assert(sulfur_graphics_mesh_destroy(mesh) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_begin(target, 4, 4, 1) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_clear(target, (sulfur_graphics_color){1, 0, 0, 1}) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_draw(target, geometry, (sulfur_graphics_color){1, 1, 1, 1}) == SULFUR_STATUS_SUCCESS);
    static const char markup[] = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 2 2'>"
        "<rect width='2' height='2' fill='red'/></svg>";
    sulfur_visual *visual = NULL;
    assert(sulfur_visual_load_memory(markup, sizeof(markup) - 1U, NULL, &visual) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_push_state(target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_draw_visual(target, visual, 0.f, 0.f, 2.f, 2.f) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_pop_state(target) == SULFUR_STATUS_SUCCESS);
    sulfur_visual_destroy(visual);
    assert(sulfur_graphics_end(target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels)) == SULFUR_STATUS_SUCCESS);
    for (size_t offset = 0; offset < sizeof(pixels); offset += 4) {
        assert(pixels[offset] == 255 && pixels[offset + 1] == 0 && pixels[offset + 2] == 0 && pixels[offset + 3] == 255);
    }
    assert(sulfur_graphics_geometry_destroy(geometry) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(target);
    assert(sulfur_graphics_context_destroy(graphics) == SULFUR_STATUS_SUCCESS);
}

static sulfur_sandbox_state wait_worker(sulfur_sandbox *worker, sulfur_sandbox_state pending)
{
    struct pollfd watch = {.fd = sulfur_sandbox_fd(worker),.events = POLLIN};
    sulfur_sandbox_state state;
    while ((state = sulfur_sandbox_poll(worker)) == pending) {
        assert(poll(&watch,1,5000) == 1);
    }
    return state;
}

static void check_worker(const char *workers, const char *directory, const char *language)
{
    char path[4096];
    assert(snprintf(path,sizeof(path),"%s/sulfur-embed-%s-worker",workers,language) < (int)sizeof(path));
    sulfur_execution_policy policy;
    assert(sulfur_execution_policy_default_with_lifetime(SULFUR_EXECUTION_GAME_MOD,
        SULFUR_EXECUTION_PERSISTENT,&policy) == SULFUR_STATUS_SUCCESS);
    policy.limits.memory_bytes = (size_t)1536 << 20;
    policy.session.startup_wall_ns = 4000000000U;
    sulfur_sandbox *worker;
    sulfur_sandbox_diagnostic diagnostic;
    assert(sulfur_sandbox_create_with_runtime(path,"/nonexistent/sulfur-runtime",&policy,&worker,&diagnostic) ==
        SULFUR_STATUS_INITIALIZATION_FAILED);
    assert(worker == NULL && diagnostic.failure == SULFUR_SANDBOX_LAUNCH && diagnostic.system_error == ENOENT);
    assert(sulfur_sandbox_create_with_runtime(path,directory,&policy,&worker,&diagnostic) == SULFUR_STATUS_SUCCESS);
    const sulfur_sandbox_state started = wait_worker(worker,SULFUR_SANDBOX_STARTING);
    if (started == SULFUR_SANDBOX_STOPPED) {
        diagnostic = sulfur_sandbox_last_diagnostic(worker);
        if (strcmp(language,"java") == 0 && sulfur_sandbox_discover().landlock_abi < 8 &&
            diagnostic.failure == SULFUR_SANDBOX_LANDLOCK) {
            printf("Java worker requires Landlock ABI 8; loaded the external JVM and verified the bootstrap diagnostic\n");
            sulfur_sandbox_destroy(worker);
            return;
        }
        fprintf(stderr,"%s worker failed (stage %d, errno %d, exit %d)\n",
            language,diagnostic.failure,diagnostic.system_error,diagnostic.exit_code);
    }
    assert(started == SULFUR_SANDBOX_IDLE);
    const bool python = strcmp(language,"python") == 0;
    unsigned char packet[256];
    size_t packet_size = 0;
    if (python) {
        const sulfur_embed_value fields[] = {
            {.kind = SULFUR_EMBED_U64,.as.u64 = SULFUR_EMBED_EVALUATE},
            {.kind = SULFUR_EMBED_NULL},
            {.kind = SULFUR_EMBED_STRING,.as.string = {"6 * 7",5}},
            {.kind = SULFUR_EMBED_BOOL,.as.boolean = true},
        };
        const sulfur_embed_value request = {.kind = SULFUR_EMBED_ARRAY,.as.array = {fields,4}};
        assert(sulfur_embed_sandbox_encode(&request,packet,sizeof(packet),&packet_size) == SULFUR_STATUS_SUCCESS);
    }
    assert(sulfur_sandbox_submit(worker,packet,packet_size) == SULFUR_STATUS_SUCCESS);
    assert(wait_worker(worker,SULFUR_SANDBOX_PENDING) == SULFUR_SANDBOX_REPLY);
    sulfur_sandbox_reply reply;
    assert(sulfur_sandbox_take_reply(worker,&reply) == SULFUR_STATUS_SUCCESS);
    assert(reply.status == SULFUR_STATUS_SUCCESS);
    if (python) {
        sulfur_embed_value value;
        assert(sulfur_embed_sandbox_decode(reply.data,reply.size,&value) == SULFUR_STATUS_SUCCESS);
        int64_t result;
        assert(value.kind == SULFUR_EMBED_ARRAY && value.as.array.count == 5);
        assert(sulfur_embed_value_to_i64(&value.as.array.items[0],&result) == SULFUR_STATUS_SUCCESS && result == 42);
        sulfur_embed_value_release(&value);
    }
    assert(sulfur_sandbox_submit(worker,packet,packet_size) == SULFUR_STATUS_SUCCESS);
    assert(wait_worker(worker,SULFUR_SANDBOX_PENDING) == SULFUR_SANDBOX_REPLY);
    assert(sulfur_sandbox_take_reply(worker,&reply) == SULFUR_STATUS_SUCCESS && reply.status == SULFUR_STATUS_SUCCESS);
    assert(sulfur_sandbox_get_usage(worker).requests == 2);
    assert(sulfur_sandbox_close(worker) == SULFUR_STATUS_SUCCESS);
    assert(wait_worker(worker,SULFUR_SANDBOX_CLOSING) == SULFUR_SANDBOX_STOPPED);
    diagnostic = sulfur_sandbox_last_diagnostic(worker);
    char description[128];
    assert(diagnostic.failure == SULFUR_SANDBOX_OK &&
        sulfur_sandbox_format_diagnostic(&diagnostic,description,sizeof(description)) > 0);
    sulfur_sandbox_destroy(worker);
    printf("%s worker initialized and answered with the external runtime\n",language);
}

static void check_adapters(void)
{
    const sulfur_embed_python_configuration missing = {.home = "/nonexistent/sulfur-python"};
    const sulfur_embed_configuration unavailable = {.adapter_config = &missing};
    sulfur_embed_context *invalid = NULL;
    assert(sulfur_embed_context_create(sulfur_embed_python_adapter(),&unavailable,&invalid,NULL) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_embed_context_initialize(invalid) == SULFUR_STATUS_INITIALIZATION_FAILED);
    assert(strstr(sulfur_embed_last_diagnostic(invalid)->message,"compatible CPython") != NULL);
    assert(sulfur_embed_context_destroy(invalid) == SULFUR_STATUS_SUCCESS);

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
            const char *define = index == 0 ? "var saved = [1, 2];" : "saved = [1, 2]";
            const sulfur_embed_request assign = {.operation = SULFUR_EMBED_EVALUATE,
                .as.evaluate = {.source = define, .size = strlen(define)}};
            assert(sulfur_embed_execute(context, &assign, NULL) == SULFUR_STATUS_SUCCESS);
            sulfur_embed_state_report report;
            assert(sulfur_embed_state_capture(context, NULL, 0U, &value, &report) == SULFUR_STATUS_SUCCESS);
            assert(report.captured == 1U);
            assert(sulfur_embed_state_restore(context, &value, &report) == SULFUR_STATUS_SUCCESS && report.restored == 1U);
            sulfur_embed_value_release(&value);
        }
        assert(sulfur_embed_context_destroy(context) == SULFUR_STATUS_SUCCESS);
    }
    assert(sulfur_embed_registry_count(registry) == sizeof(adapters) / sizeof(*adapters));
    sulfur_embed_registry_destroy(registry);
}

static void check_ui_tables_and_disclosure(void)
{
    sulfur_event_context *events = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_pane *root = NULL, *header = NULL, *body = NULL;
    assert(sulfur_event_context_create(NULL, &events) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_context_create(&(sulfur_ui_configuration){.events = events, .context_id = 1, .width = 300, .height = 200}, &ui)
        == SULFUR_STATUS_SUCCESS);
    assert(sulfur_pane_create_detached(&root) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_pane_create_detached(&header) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_pane_create_detached(&body) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_card_configure(root, header, body, NULL, NULL) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_card_set_skin_svg(ui, root, NULL) == SULFUR_STATUS_SUCCESS);
    sulfur_ui_collapsible *area = NULL;
    assert(sulfur_ui_card_make_collapsible(ui, root, header, body, NULL, NULL, &area) == SULFUR_STATUS_SUCCESS);
    sulfur_ui_table *table = NULL;
    assert(sulfur_ui_table_create(ui, NULL, &table) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_pane_insert_control(body, sulfur_ui_table_control(table), 0, &(sulfur_layout_item){0})
        == SULFUR_STATUS_SUCCESS);
    const sulfur_ui_table_track template = {.id = 1U, .definition.size = {SULFUR_LAYOUT_SIZE_FIXED, 32}};
    assert(sulfur_ui_table_insert_track(table, SULFUR_UI_TABLE_ROWS, &template, 0) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_table_insert_track(table, SULFUR_UI_TABLE_COLUMNS, &template, 0) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_table_set_text(table, 1, 1, "SDK cell") == SULFUR_STATUS_SUCCESS);
    assert(sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, 300, 200}) == SULFUR_STATUS_SUCCESS);
    sulfur_ui_accessibility info;
    assert(sulfur_ui_table_get_accessibility(table, 1, 1, &info) == SULFUR_STATUS_SUCCESS);
    assert(info.visible && info.role == SULFUR_UI_ROLE_CELL && strcmp(info.name, "SDK cell") == 0);
    assert(sulfur_ui_collapsible_set_expanded(area, false) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_ui_table_get_accessibility(table, 1, 1, &info) == SULFUR_STATUS_SUCCESS);
    assert(!info.visible);
    sulfur_ui_context_destroy(ui);
    sulfur_pane_destroy(root);
    sulfur_pane_destroy(header);
    sulfur_pane_destroy(body);
    sulfur_event_context_destroy(events);
}

int main(int argc, char **argv)
{
    check_primary();
    check_ui_tables_and_disclosure();
    sulfur_vulkan_video_queues video_queues;
    assert(sulfur_vulkan_video_discover(NULL, 0, &video_queues) == SULFUR_STATUS_INVALID_ARGUMENT);
    check_iamf_object();
    check_graphics();
    check_adapters();
    if (argc == 4) {
        check_worker(argv[1],argv[2],"python");
        check_worker(argv[1],argv[3],"java");
    }
    return 0;
}

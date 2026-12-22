#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/scene_document.h>
#include <sulfur/format/image.h>

#include <linux/input-event-codes.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <cmocka.h>

#define SUCCESS SULFUR_STATUS_SUCCESS

static const char x3d_scene[] =
    "\xEF\xBB\xBF<?xml version='1.0' encoding='UTF-8'?>\n"
    "<X3D profile='Immersive' version='3.3'><head><meta name='title' content='Unified'/></head><Scene>"
    "<Viewpoint description='Front' position='0 0 10'/>"
    "<Transform DEF='Mover'><Shape><Box/></Shape></Transform>"
    "<TimeSensor DEF='Clock' cycleInterval='1' loop='true'/>"
    "<PositionInterpolator DEF='Path' key='0 1' keyValue='0 0 0 10 0 0'/>"
    "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='Path' toField='set_fraction'/>"
    "<ROUTE fromNode='Path' fromField='value_changed' toNode='Mover' toField='set_translation'/>"
    "</Scene></X3D>";

static const char obj_scene[] = "# triangle\n\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";

static const char gltf_scene[] = "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
    "\"scenes\":[{\"nodes\":[0,1]}],"
    "\"cameras\":[{\"type\":\"perspective\",\"perspective\":{\"yfov\":1,\"znear\":0.1}}],"
    "\"accessors\":[{\"componentType\":5126,\"count\":1,\"type\":\"SCALAR\",\"min\":[0],\"max\":[0]},"
    "{\"componentType\":5126,\"count\":1,\"type\":\"VEC3\"}],"
    "\"animations\":[{\"samplers\":[{\"input\":0,\"output\":1}],\"channels\":["
    "{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"translation\"}}]}],"
    "\"nodes\":[{\"name\":\"moving\",\"translation\":[2,0,0]},{\"name\":\"eye\",\"camera\":0,\"translation\":[0,0,5]}]}";

static void test_identify(void **state)
{
    (void)state;
    sulfur_scene_document_format format;
    assert_int_equal(sulfur_scene_document_identify(x3d_scene, sizeof(x3d_scene) - 1U, NULL, &format), SUCCESS);
    assert_int_equal(format, SULFUR_SCENE_DOCUMENT_X3D);
    const char spaced[] = "\xEF\xBB\xBF \r\n\t<X3D/>";
    assert_int_equal(sulfur_scene_document_identify(spaced, sizeof(spaced) - 1U, NULL, &format), SUCCESS);
    assert_int_equal(format, SULFUR_SCENE_DOCUMENT_X3D);
    assert_int_equal(sulfur_scene_document_identify(gltf_scene, sizeof(gltf_scene) - 1U, NULL, &format), SUCCESS);
    assert_int_equal(format, SULFUR_SCENE_DOCUMENT_GLTF);
    assert_int_equal(sulfur_scene_document_identify("glTF\x02\0\0\0", 8U, NULL, &format), SUCCESS);
    assert_int_equal(format, SULFUR_SCENE_DOCUMENT_GLB);
    assert_int_equal(sulfur_scene_document_identify(obj_scene, sizeof(obj_scene) - 1U, NULL, &format), SUCCESS);
    assert_int_equal(format, SULFUR_SCENE_DOCUMENT_OBJ);
    const char fbx[] = "; FBX 7.4.0 project file\nFBXHeaderExtension: { }\n";
    assert_int_equal(sulfur_scene_document_identify(fbx, sizeof(fbx) - 1U, NULL, &format), SUCCESS);
    assert_int_equal(format, SULFUR_SCENE_DOCUMENT_FBX);
    const char json[] = "{\"name\":\"not a scene\"}";
    assert_int_equal(sulfur_scene_document_identify(json, sizeof(json) - 1U, NULL, &format), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(format, SULFUR_SCENE_DOCUMENT_AUTO);
    assert_int_equal(sulfur_scene_document_identify(json, sizeof(json) - 1U, "game://scenes/a.GLTF", &format), SUCCESS);
    assert_int_equal(format, SULFUR_SCENE_DOCUMENT_GLTF);
    const char prose[] = "hello world\n";
    assert_int_equal(sulfur_scene_document_identify(prose, sizeof(prose) - 1U, NULL, &format), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_scene_document_identify(NULL, 1U, NULL, &format), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_string_equal(sulfur_scene_document_format_name(SULFUR_SCENE_DOCUMENT_X3D), "X3D");
}

static void test_x3d_document(void **state)
{
    (void)state;
    sulfur_scene_document *document;
    sulfur_scene_document_diagnostic diagnostic;
    assert_int_equal(sulfur_scene_document_load_memory(x3d_scene, sizeof(x3d_scene) - 1U, "memory://unified.x3d",
        NULL, &diagnostic, &document), SUCCESS);
    sulfur_scene_document_information info;
    assert_int_equal(sulfur_scene_document_get_information(document, &info), SUCCESS);
    assert_int_equal(info.format, SULFUR_SCENE_DOCUMENT_X3D);
    assert_string_equal(info.source, "memory://unified.x3d");
    assert_string_equal(info.title, "Unified");
    assert_true(info.viewpoint_count >= 1U);
    assert_true(info.initial_viewpoint < info.viewpoint_count);
    assert_true(info.interactive);
    assert_non_null(sulfur_scene_document_get_x3d(document));
    assert_null(sulfur_scene_document_get_model(document));

    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_document_instance_create(document, &instance), SUCCESS);
    assert_true(sulfur_scene_instance_is_evaluated(instance));
    sulfur_scene_document_runtime *runtime;
    assert_int_equal(sulfur_scene_document_runtime_create(document, instance, NULL, &runtime), SUCCESS);
    assert_non_null(sulfur_scene_document_runtime_get_x3d(runtime));
    sulfur_scene_document_runtime_state runtime_state;
    assert_int_equal(sulfur_scene_document_runtime_get_state(runtime, .016, &runtime_state), SUCCESS);
    assert_true(runtime_state.evaluation_deadline == 0);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, 0., 1.f), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, .25, 1.f), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_get_state(runtime, .016, &runtime_state), SUCCESS);
    assert_true(runtime_state.evaluation_deadline > .25 && runtime_state.evaluation_deadline <= .266);
    sulfur_aabbd early, late;
    bool found;
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance, &early, &found), SUCCESS);
    assert_true(found);
    assert_int_equal(sulfur_scene_document_runtime_evaluate_instance(runtime, instance, .75), SUCCESS);
    assert_int_equal(sulfur_scene_instance_visible_bounds(instance, &late, &found), SUCCESS);
    assert_true(late.min.x > early.min.x + 1.);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, .5, 1.f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_document_runtime_select_viewpoint(runtime, info.initial_viewpoint, 1.f, .75),
        SUCCESS);

    bool captured = true;
    const sulfur_scene_viewport viewport = {.width = 100., .height = 100.};
    assert_int_equal(sulfur_scene_document_runtime_pointer(runtime, .8, viewport, (sulfur_vec2d){50., 50.},
        SULFUR_SCENE_DOCUMENT_POINTER_MOVE, &captured), SUCCESS);
    assert_false(captured);
    const sulfur_input_event key = {.kind = SULFUR_INPUT_KEY_PRESSED, .control_index = KEY_A};
    bool consumed = true;
    assert_int_equal(sulfur_scene_document_runtime_key(runtime, .8, &key, &consumed), SUCCESS);
    assert_false(consumed);
    assert_int_equal(sulfur_scene_document_runtime_cancel_input(runtime, .8), SUCCESS);
    sulfur_scene_document_load *load;
    assert_int_equal(sulfur_scene_document_runtime_take_load(runtime, .8, &load), SUCCESS);
    assert_null(load);
    uint64_t revision;
    const size_t count = sulfur_scene_document_runtime_diagnostic_count(runtime, &revision);
    if (count != 0U) {
        assert_int_equal(sulfur_scene_document_runtime_get_diagnostic(runtime, 0U, &diagnostic), SUCCESS);
        assert_int_equal(diagnostic.format, SULFUR_SCENE_DOCUMENT_X3D);
    }
    assert_int_equal(sulfur_scene_document_runtime_get_diagnostic(runtime, count, &diagnostic),
        SULFUR_STATUS_INVALID_RANGE);
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
}

static void test_x3d_default_viewpoint(void **state)
{
    (void)state;
    static const char xml[] = "<X3D profile='Immersive' version='3.3'><Scene>"
        "<Transform translation='60 40 0'><Shape><Box size='10 8 4'/></Shape></Transform></Scene></X3D>";
    sulfur_scene_document *document;
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_document_load_memory(xml, sizeof(xml) - 1U, NULL, NULL, NULL, &document), SUCCESS);
    assert_int_equal(sulfur_scene_document_instance_create(document, &instance), SUCCESS);
    const uint32_t camera = sulfur_scene_instance_binding(instance, SULFUR_SCENE_BIND_VIEWPOINT).occurrence;
    sulfur_scene_camera_pose pose;
    assert_int_equal(sulfur_scene_instance_camera_pose(instance, camera, 1.f, &pose), SUCCESS);
    assert_true(fabs(pose.pivot.x - 60.) < 1e-9 && fabs(pose.pivot.y - 40.) < 1e-9);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
}

static sulfur_status resolve_deferred(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    (void)source;
    (void)user;
    const static char child[] = "<X3D profile='Immersive' version='3.3'><Scene><Shape><Box/></Shape></Scene></X3D>";
    if (strcmp(reference, "child.x3d") != 0 || limit < sizeof(child) - 1) return SULFUR_STATUS_TRANSFER_FAILED;
    *resource = (sulfur_asset_resource){.data = child, .size = sizeof(child) - 1};
    location->effective = "memory://deferred/child.x3d";
    return SUCCESS;
}

static void notify_load(void *user)
{
    bool *notified = user;
    *notified = true;
}

static void test_deferred_document_load(void **state)
{
    (void)state;
    const char xml[] = "<X3D profile='Immersive' version='3.3'><Scene>"
        "<Inline DEF='Portal' load='false' url='&quot;child.x3d&quot;'/></Scene></X3D>";
    const sulfur_scene_document_configuration config = {.resolver.relative = resolve_deferred};
    sulfur_scene_document *document;
    sulfur_scene_instance *instance;
    sulfur_scene_document_runtime *runtime;
    assert_int_equal(sulfur_scene_document_load_memory(xml, sizeof(xml) - 1, "memory://deferred/root.x3d",
        &config, NULL, &document), SUCCESS);
    assert_int_equal(sulfur_scene_document_instance_create(document, &instance), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_create(document, instance, NULL, &runtime), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, 0, 1), SUCCESS);
    sulfur_x3d_runtime *x3d = sulfur_scene_document_runtime_get_x3d(runtime);
    sulfur_x3d_inline_information inline_info;
    assert_int_equal(sulfur_x3d_runtime_get_inline(x3d, 0, &inline_info), SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(x3d, inline_info.node.scope, inline_info.node.source_node, "set_load",
        SULFUR_X3D_SFBOOL, (const double[]){1}, 1), SUCCESS);
    sulfur_scene_document_load *load;
    assert_int_equal(sulfur_scene_document_runtime_take_load(runtime, 0, &load), SUCCESS);
    assert_non_null(load);
    bool notified = false;
    assert_int_equal(sulfur_scene_document_load_submit_notify(load, notify_load, &notified), SUCCESS);
    sulfur_status loaded;
    assert_int_equal(sulfur_scene_document_load_join(load, &loaded), SUCCESS);
    assert_int_equal(loaded, SUCCESS);
    assert_true(notified);
    sulfur_scene_document_runtime_state runtime_state;
    assert_int_equal(sulfur_scene_document_runtime_get_state(runtime, .016, &runtime_state), SUCCESS);
    assert_true(runtime_state.evaluation_deadline == 0);
    assert_int_equal(sulfur_scene_document_runtime_complete_load(runtime, load, 0), SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_get_inline(x3d, 0, &inline_info), SUCCESS);
    assert_true(inline_info.loaded);
    sulfur_scene_document_load_destroy(load);
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
}

static void test_document_audio_attachment(void **state)
{
    (void)state;
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene><AudioDestination>"
        "<BufferAudioSource sampleRate='48000' numberOfChannels='1' buffer='0.25 0.5 0.75 1' loop='true'/>"
        "</AudioDestination><Script url='&quot;ecmascript:function initialize() {}&quot;'/></Scene></X3D>";
    sulfur_scene_document *document;
    sulfur_scene_instance *instance;
    sulfur_scene_document_runtime *runtime;
    assert_int_equal(sulfur_scene_document_load_memory(xml, sizeof(xml) - 1, "attach.x3d", NULL, NULL, &document), SUCCESS);
    assert_int_equal(sulfur_scene_document_instance_create(document, &instance), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_create(document, instance, NULL, &runtime), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, 0, 1), SUCCESS);
    sulfur_scene_document_runtime_state runtime_state;
    assert_int_equal(sulfur_scene_document_runtime_get_state(runtime, .016, &runtime_state), SUCCESS);
    assert_true(runtime_state.has_audio);
    assert_true(runtime_state.has_scripts);
    sulfur_audio_layout layout;
    sulfur_audio_renderer *renderer;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO, &layout), SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create(&layout, 48000, 4, &renderer), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_set_audio(runtime, renderer, 48000), SUCCESS);
    size_t count;
    assert_int_equal(sulfur_audio_renderer_element_count(renderer, &count), SUCCESS);
    assert_int_equal(count, 1);
    assert_int_equal(sulfur_scene_document_runtime_set_audio(runtime, NULL, 0), SUCCESS);
    assert_int_equal(sulfur_audio_renderer_element_count(renderer, &count), SUCCESS);
    assert_int_equal(count, 0);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, .5, 1), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_set_audio(runtime, renderer, 48000), SUCCESS);
    assert_int_equal(sulfur_audio_renderer_element_count(renderer, &count), SUCCESS);
    assert_int_equal(count, 1);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, .4, 1), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
}

static void test_obj_document(void **state)
{
    (void)state;
    sulfur_scene_document *document;
    assert_int_equal(sulfur_scene_document_load_memory(obj_scene, sizeof(obj_scene) - 1U, NULL, NULL, NULL, &document),
        SUCCESS);
    sulfur_scene_document_information info;
    assert_int_equal(sulfur_scene_document_get_information(document, &info), SUCCESS);
    assert_int_equal(info.format, SULFUR_SCENE_DOCUMENT_OBJ);
    assert_null(info.source);
    assert_null(info.title);
    assert_int_equal(info.viewpoint_count, 1U);
    assert_int_equal(info.initial_viewpoint, 0U);
    assert_false(info.interactive);
    assert_int_equal(info.diagnostic_count, 0U);
    sulfur_scene_document_diagnostic diagnostic;
    assert_int_equal(sulfur_scene_document_get_diagnostic(document, 0U, &diagnostic), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_scene_document_get_scene(document)->mesh_count, 1U);
    assert_non_null(sulfur_scene_document_get_model(document));
    assert_null(sulfur_scene_document_get_x3d(document));

    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_document_instance_create(document, &instance), SUCCESS);
    sulfur_scene_document_runtime *runtime;
    assert_int_equal(sulfur_scene_document_runtime_create(document, instance, NULL, &runtime), SUCCESS);
    assert_null(sulfur_scene_document_runtime_get_x3d(runtime));
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, 1., 1.f), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_select_viewpoint(runtime, 0U, .5f, 1.), SUCCESS);
    const uint32_t camera = sulfur_scene_instance_binding(instance, SULFUR_SCENE_BIND_VIEWPOINT).occurrence;
    sulfur_scene_camera_pose pose;
    assert_int_equal(sulfur_scene_instance_camera_pose(instance, camera, .5f, &pose), SUCCESS);
    assert_true(fabs(pose.pivot.x - .5) < 1e-9);
    assert_true(fabs(pose.pivot.y - .5) < 1e-9);
    assert_true(pose.origin.z > 0. && pose.near_plane > 0.f && pose.far_plane > pose.near_plane);
    assert_int_equal(sulfur_scene_document_runtime_play_animation(runtime, 0U, NULL), SULFUR_STATUS_INVALID_RANGE);
    bool captured = true;
    assert_int_equal(sulfur_scene_document_runtime_pointer(runtime, 1., (sulfur_scene_viewport){.width = 1., .height = 1.},
        (sulfur_vec2d){0., 0.}, SULFUR_SCENE_DOCUMENT_POINTER_PRESS, &captured), SUCCESS);
    assert_false(captured);
    sulfur_scene_document_load *load;
    assert_int_equal(sulfur_scene_document_runtime_take_load(runtime, 1., &load), SUCCESS);
    assert_null(load);
    assert_int_equal(sulfur_scene_document_runtime_diagnostic_count(runtime, NULL), 0U);
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);

    sulfur_scene_document *other;
    assert_int_equal(sulfur_scene_document_load_memory(obj_scene, sizeof(obj_scene) - 1U, NULL, NULL, NULL, &other),
        SUCCESS);
    assert_int_equal(sulfur_scene_document_instance_create(other, &instance), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_create(document, instance, NULL, &runtime),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(other);
    sulfur_scene_document_destroy(document);
}

static void test_simultaneous_animations(void **state)
{
    (void)state;
    static const char input[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"name\":\"moving\"}],"
        "\"buffers\":[{\"byteLength\":56,\"uri\":\"data:application/octet-stream;base64,AAAAAAAAAEAAAAAAAAAAAAAAAAAAAIBAAAAAAAAAAAAAAIA/AACAPwAAgD8AAEBAAABAQAAAQEA=\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":8},{\"buffer\":0,\"byteOffset\":8,\"byteLength\":24},"
        "{\"buffer\":0,\"byteOffset\":32,\"byteLength\":24}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\",\"min\":[0],\"max\":[2]},"
        "{\"bufferView\":1,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"},"
        "{\"bufferView\":2,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"}],"
        "\"animations\":[{\"samplers\":[{\"input\":0,\"output\":1}],\"channels\":["
        "{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"translation\"}}]},"
        "{\"samplers\":[{\"input\":0,\"output\":1}],\"channels\":["
        "{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"translation\"}}]},"
        "{\"samplers\":[{\"input\":0,\"output\":2}],\"channels\":["
        "{\"sampler\":0,\"target\":{\"node\":0,\"path\":\"scale\"}}]}]}";
    sulfur_scene_document *document;
    sulfur_scene_instance *instance;
    sulfur_scene_document_runtime *runtime;
    assert_int_equal(sulfur_scene_document_load_memory(input, sizeof(input) - 1U, NULL, NULL, NULL, &document), SUCCESS);
    assert_int_equal(sulfur_scene_document_instance_create(document, &instance), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_create(document, instance, NULL, &runtime), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_set_animation(runtime, 0U, NULL, 1.f), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_set_animation(runtime, 1U,
        &(const sulfur_animation_playback){.speed = 2.}, 3.f), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_set_animation(runtime, 2U,
        &(const sulfur_animation_playback){.time = 1., .speed = 1., .paused = true}, 1.f), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, .5, 1.f), SUCCESS);
    uint32_t moving;
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_find_occurrence(instance, UINT32_MAX, "moving", &moving), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, moving, &world, NULL), SUCCESS);
    assert_true(fabs(world.m[3] - 1.75) < 1e-6);
    assert_true(fabs(world.m[0] - 2.) < 1e-6);

    sulfur_animation_playback playback;
    float weight;
    assert_int_equal(sulfur_scene_document_runtime_get_animation(runtime, 1U, &playback, &weight), SUCCESS);
    assert_true(playback.time == 1. && weight == 3.f);
    assert_int_equal(sulfur_scene_document_runtime_stop_animation(runtime, 1U), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, .75, 1.f), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, moving, &world, NULL), SUCCESS);
    assert_true(fabs(world.m[3] - 1.5) < 1e-6);
    assert_true(fabs(world.m[0] - 2.) < 1e-6);

    sulfur_scene_state *captured;
    assert_int_equal(sulfur_scene_state_create(&captured), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_capture_state(runtime, captured), SUCCESS);
    assert_int_equal(sulfur_scene_state_unsupported_count(captured), 0U);
    sulfur_scene_instance *copy;
    sulfur_scene_document_runtime *restored;
    assert_int_equal(sulfur_scene_document_instance_create(document, &copy), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_create(document, copy, NULL, &restored), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_restore_state(restored, captured), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_get_animation(restored, 2U, &playback, &weight), SUCCESS);
    assert_true(playback.paused && playback.time == 1. && weight == 1.f);
    assert_int_equal(sulfur_scene_document_runtime_step(restored, .5, 1.f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_document_runtime_step(restored, 1., 1.f), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, 1., 1.f), SUCCESS);
    sulfur_mat4d expected;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, moving, &expected, NULL), SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(copy, moving, &world, NULL), SUCCESS);
    assert_memory_equal(&world, &expected, sizeof(world));
    sulfur_scene_state_destroy(captured);
    sulfur_scene_document_runtime_destroy(restored);
    sulfur_scene_instance_destroy(copy);
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
}

static void test_gltf_document(void **state)
{
    (void)state;
    sulfur_scene_document *document;
    assert_int_equal(sulfur_scene_document_load_memory(gltf_scene, sizeof(gltf_scene) - 1U, "scene.gltf", NULL, NULL,
        &document), SUCCESS);
    sulfur_scene_document_information info;
    assert_int_equal(sulfur_scene_document_get_information(document, &info), SUCCESS);
    assert_int_equal(info.format, SULFUR_SCENE_DOCUMENT_GLTF);
    assert_int_equal(info.viewpoint_count, 1U);
    assert_int_equal(info.initial_viewpoint, 0U);
    assert_int_equal(info.animation_count, 1U);
    assert_true(info.interactive);

    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_document_instance_create(document, &instance), SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_document_get_scene(document);
    const uint32_t bound = sulfur_scene_instance_binding(instance, SULFUR_SCENE_BIND_VIEWPOINT).occurrence;
    assert_true(bound < asset->node_count);
    assert_int_not_equal(asset->nodes[bound].camera, UINT32_MAX);

    sulfur_scene_document_runtime_configuration config;
    sulfur_scene_document_runtime_configuration_default(&config);
    config.animation = 0U;
    sulfur_scene_document_runtime *runtime;
    assert_int_equal(sulfur_scene_document_runtime_create(document, instance, &config, &runtime), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, .5, 1.f), SUCCESS);
    sulfur_mat4d world;
    uint32_t moving = 0U;
    while (strcmp(asset->nodes[moving].name, "moving") != 0) {
        ++moving;
    }
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, moving, &world, NULL), SUCCESS);
    assert_float_equal(world.m[12], 0., 1e-9);
    assert_int_equal(sulfur_scene_document_runtime_select_viewpoint(runtime, 0U, 1.f, .5), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_select_viewpoint(runtime, 1U, 1.f, .5), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_scene_document_runtime_play_animation(runtime, SULFUR_SCENE_DOCUMENT_NONE, NULL), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, 1., 1.f), SUCCESS);
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
}

struct resolver_calls {
    size_t count, documents;
    char reference[64], source[64];
};

static const char resolver_scene[] = "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":4,\"uri\":\"values.bin\"}],"
    "\"nodes\":[{\"name\":\"a\"}],\"scenes\":[{\"nodes\":[0]}]}";

static void release_bytes(const void *data, void *user)
{
    (void)data;
    (void)user;
}

static sulfur_status resolve_buffer(const char *source, const char *reference, size_t max_bytes, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    static const uint8_t bytes[4] = {0};
    struct resolver_calls *calls = user;
    if (source == NULL) {
        assert_string_equal(reference, "example://requested/scene");
        if (max_bytes < sizeof(resolver_scene) - 1) return SULFUR_STATUS_INVALID_RANGE;
        ++calls->documents;
        *resource = (sulfur_asset_resource){.data = resolver_scene, .size = sizeof(resolver_scene) - 1, .release = release_bytes};
        location->resolved = reference;
        location->effective = "example://effective/models/scene.gltf";
        return SUCCESS;
    }
    snprintf(calls->source, sizeof(calls->source), "%s", source);
    ++calls->count;
    snprintf(calls->reference, sizeof(calls->reference), "%s", reference);
    if (max_bytes < sizeof(bytes)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *resource = (sulfur_asset_resource){.data = bytes, .size = sizeof(bytes), .release = release_bytes};
    location->resolved = location->effective = reference;
    return SUCCESS;
}

static void test_resolver(void **state)
{
    (void)state;
    struct resolver_calls calls = {0};
    sulfur_scene_document_configuration config;
    sulfur_scene_document_configuration_default(&config);
    config.resolver = (sulfur_asset_resolver){.relative = resolve_buffer, .user = &calls};
    sulfur_scene_document *document;
    sulfur_scene_document_diagnostic diagnostic;
    assert_int_equal(sulfur_scene_document_load_memory(resolver_scene, sizeof(resolver_scene) - 1U, "game://scene.gltf", &config,
        &diagnostic, &document), SUCCESS);
    assert_true(calls.count >= 1U);
    assert_string_equal(calls.reference, "values.bin");
    sulfur_scene_document_destroy(document);

    calls = (struct resolver_calls){0};
    assert_int_equal(sulfur_scene_document_load_location("example://requested/scene", &config, &diagnostic, &document),
        SUCCESS);
    assert_int_equal(calls.documents, 1);
    assert_true(calls.count >= 1);
    assert_string_equal(calls.reference, "values.bin");
    assert_string_equal(calls.source, "example://effective/models/scene.gltf");
    sulfur_scene_document_destroy(document);
}

struct provider_calls {
    size_t root, gltf, buffer, obj, mtl, image;
};

static sulfur_status load_fixture(const char *source, const char *url, size_t max_bytes, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    static const char root[] =
        "<X3D profile='Immersive' version='3.3'><Scene>"
        "<Inline url='&quot;models/part.gltf?revision=1&quot;'/>"
        "<Inline url='&quot;fixture://store/parts/model.gltf&quot;'/>"
        "<Inline url='&quot;../models/shape&quot;'/>"
        "</Scene></X3D>";
    static const char gltf[] = "\xef\xbb\xbf{\"asset\":{\"version\":\"2.0\"},"
        "\"buffers\":[{\"byteLength\":4,\"uri\":\"../data/values.bin\"},"
        "{\"byteLength\":4,\"uri\":\"fixture://store/data/values.bin\"}],"
        "\"nodes\":[{\"name\":\"nested\"}],\"scenes\":[{\"nodes\":[0]}]}";
    static const char obj[] = "mtllib paint.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl red\nf 1 2 3\n";
    static const char mtl[] = "newmtl red\nKd 1 0 0\nmap_Kd pixel.ppm\n";
    static const char ppm[] = "P6\n1 1\n255\n\xff\0\0";
    struct provider_calls *calls = user;
    const struct {
        const char *requested, *effective, *source, *data;
        size_t size, *count;
    } fixtures[] = {
        {"fixture://store/entry", "fixture://store/world/main.x3d", NULL, root, sizeof(root) - 1U, &calls->root},
        {"fixture://store/world/models/part.gltf?revision=1", "fixture://store/parts/model.gltf",
            "fixture://store/world/main.x3d", gltf, sizeof(gltf) - 1U, &calls->gltf},
        {"fixture://store/data/values.bin", NULL, "fixture://store/parts/model.gltf", "abcd", 4U, &calls->buffer},
        {"fixture://store/models/shape", "fixture://store/models/shape.obj", "fixture://store/world/main.x3d",
            obj, sizeof(obj) - 1U, &calls->obj},
        {"fixture://store/models/paint.mtl", "fixture://store/materials/paint.mtl",
            "fixture://store/models/shape.obj", mtl, sizeof(mtl) - 1U, &calls->mtl},
        {"fixture://store/materials/pixel.ppm", NULL, "fixture://store/materials/paint.mtl",
            ppm, sizeof(ppm) - 1U, &calls->image},
    };
    for (size_t i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); ++i) {
        if (strcmp(url, fixtures[i].requested) == 0) {
            if (source != NULL && fixtures[i].source != NULL) {
                assert_string_equal(source, fixtures[i].source);
            }
            ++*fixtures[i].count;
            if (max_bytes < fixtures[i].size) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            *resource = (sulfur_asset_resource){.data = fixtures[i].data, .size = fixtures[i].size};
            location->effective = fixtures[i].effective;
            return SUCCESS;
        }
    }
    return SULFUR_STATUS_TRANSFER_FAILED;
}

static void test_provider_loading(void **state)
{
    (void)state;
    struct provider_calls calls = {0};
    assert_int_equal(sulfur_asset_provider_register("http", load_fixture, &calls), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_asset_provider_register("fixture", load_fixture, &calls), SUCCESS);
    assert_int_equal(sulfur_asset_provider_register("FIXTURE", load_fixture, &calls), SULFUR_STATUS_RESOURCE_BUSY);

    sulfur_scene_document *document;
    sulfur_scene_document_diagnostic diagnostic;
    assert_int_equal(sulfur_scene_load("fixture://store/entry", &document), SUCCESS);
    sulfur_scene_document_information info;
    assert_int_equal(sulfur_scene_document_get_information(document, &info), SUCCESS);
    assert_string_equal(info.source, "fixture://store/world/main.x3d");
    assert_int_equal(info.diagnostic_count, 0);
    assert_int_equal(calls.root, 1);
    assert_int_equal(calls.gltf, 1);
    assert_int_equal(calls.buffer, 1);
    assert_int_equal(calls.obj, 1);
    assert_int_equal(calls.mtl, 1);
    assert_int_equal(calls.image, 1);
    const sulfur_scene_asset *composed = sulfur_scene_document_get_scene(document);
    assert_int_equal(composed->mesh_count, 1);
    assert_int_equal(composed->meshes[0].geometry.image_count, 1);
    sulfur_scene_document_destroy(document);

    assert_int_equal(sulfur_scene_document_load_location("fixture://store/models/shape", NULL, &diagnostic, &document),
        SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_document_get_scene(document);
    assert_int_equal(asset->mesh_count, 1);
    assert_int_equal(asset->meshes[0].geometry.image_count, 1);
    assert_int_equal(calls.obj, 2);
    assert_int_equal(calls.mtl, 2);
    assert_int_equal(calls.image, 2);
    sulfur_scene_document_destroy(document);

    sulfur_image *image;
    assert_int_equal(sulfur_image_load("fixture://store/materials/pixel.ppm", NULL, &image), SUCCESS);
    sulfur_image_destroy(image);
    assert_int_equal(calls.image, 3);

    sulfur_asset_resource resource;
    assert_int_equal(sulfur_asset_load("fixture://store/materials/pixel.ppm", 1, &resource),
        SULFUR_STATUS_INVALID_RANGE);
    assert_null(resource.data);
    assert_int_equal(sulfur_asset_load("fixture://store/materials/pixel.ppm", 32, &resource), SUCCESS);
    assert_int_equal(sulfur_asset_provider_unregister("fixture"), SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_asset_resource_release(&resource);
    assert_int_equal(sulfur_asset_provider_unregister("FIXTURE"), SUCCESS);
    assert_int_equal(sulfur_asset_load("fixture://store/entry", 1024, &resource), SULFUR_STATUS_UNSUPPORTED);

    assert_int_equal(sulfur_asset_load("data:application/octet-stream,abcd", 4, &resource), SUCCESS);
    assert_memory_equal(resource.data, "abcd", 4);
    sulfur_asset_resource_release(&resource);
}

static sulfur_status load_shared_scene(void *user)
{
    return sulfur_scene_load("fixture://store/entry", user);
}

static sulfur_status load_shared_image(void *user)
{
    return sulfur_image_load("fixture://store/materials/pixel.ppm", NULL, user);
}

struct shared_resource_request {
    const char *source, *reference;
    size_t limit;
    sulfur_asset_resource resource;
    sulfur_asset_location location;
};

static sulfur_status load_shared_resource(void *user)
{
    struct shared_resource_request *request = user;
    return sulfur_asset_resolve(request->source, request->reference, request->limit, NULL,
        &request->resource, &request->location);
}

static void test_shared_resource_cache(void **state)
{
    (void)state;
    struct provider_calls calls = {0};
    assert_int_equal(sulfur_asset_provider_register("fixture", load_fixture, &calls), SUCCESS);
    sulfur_asset_cache *cache;
    assert_int_equal(sulfur_asset_cache_create(0, &cache), SUCCESS);

    sulfur_scene_document *first, *second;
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_scene, &first), SUCCESS);
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_scene, &second), SUCCESS);
    assert_int_equal(calls.root, 1);
    assert_int_equal(calls.gltf, 1);
    assert_int_equal(calls.buffer, 1);
    assert_int_equal(calls.obj, 1);
    assert_int_equal(calls.mtl, 1);
    assert_int_equal(calls.image, 1);
    const sulfur_x3d_document *parsed = sulfur_x3d_get_source_document(sulfur_scene_document_get_x3d(first));
    assert_non_null(parsed);
    assert_ptr_equal(parsed, sulfur_x3d_get_source_document(sulfur_scene_document_get_x3d(second)));
    const sulfur_scene_asset *first_asset = sulfur_scene_document_get_scene(first);
    const sulfur_scene_asset *second_asset = sulfur_scene_document_get_scene(second);
    assert_ptr_equal(first_asset, second_asset);
    assert_int_equal(first_asset->mesh_count, 1);
    assert_int_equal(second_asset->mesh_count, 1);
    assert_ptr_equal(first_asset->meshes[0].geometry.images[0].image,
        second_asset->meshes[0].geometry.images[0].image);
    sulfur_image *image, *same_image;
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_image, &image), SUCCESS);
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_image, &same_image), SUCCESS);
    assert_ptr_equal(image, same_image);
    assert_int_equal(calls.image, 2);
    sulfur_image_destroy(same_image);
    assert_int_equal(sulfur_asset_cache_invalidate(cache, NULL, "fixture://store/materials/pixel.ppm"), SUCCESS);
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_image, &same_image), SUCCESS);
    assert_ptr_not_equal(image, same_image);
    assert_int_equal(calls.image, 3);
    sulfur_image_destroy(same_image);

    struct shared_resource_request alias = {.reference = "fixture://store/world/main.x3d", .limit = 4096};
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_resource, &alias), SUCCESS);
    assert_string_equal(alias.location.resolved, "fixture://store/world/main.x3d");
    assert_string_equal(alias.location.effective, "fixture://store/world/main.x3d");
    assert_int_equal(calls.root, 1);
    struct shared_resource_request root = {.reference = "fixture://store/entry", .limit = 1};
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_resource, &root), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(calls.root, 1);
    root.limit = 4096;
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_resource, &root), SUCCESS);
    assert_ptr_equal(root.resource.data, alias.resource.data);
    sulfur_asset_resource_release(&root.resource);

    assert_int_equal(sulfur_asset_cache_invalidate(cache, "fixture://store/models/shape.obj", "paint.mtl"), SUCCESS);
    sulfur_scene_document *updated;
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_scene, &updated), SUCCESS);
    assert_ptr_not_equal(first_asset, sulfur_scene_document_get_scene(updated));
    assert_ptr_equal(parsed, sulfur_x3d_get_source_document(sulfur_scene_document_get_x3d(updated)));
    assert_int_equal(calls.mtl, 2U);
    sulfur_scene_document_destroy(updated);

    assert_int_equal(sulfur_asset_cache_invalidate(cache, NULL, "fixture://store/entry"), SUCCESS);
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_resource, &root), SUCCESS);
    assert_int_equal(calls.root, 2);
    assert_ptr_not_equal(root.resource.data, alias.resource.data);
    assert_memory_equal(root.resource.data, alias.resource.data, root.resource.size);
    sulfur_asset_resource_release(&root.resource);
    sulfur_scene_document *fresh;
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_scene, &fresh), SUCCESS);
    assert_ptr_not_equal(parsed, sulfur_x3d_get_source_document(sulfur_scene_document_get_x3d(fresh)));
    sulfur_scene_document_destroy(fresh);
    root.source = "fixture://store/caller.x3d";
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_resource, &root), SUCCESS);
    assert_int_equal(calls.root, 3);
    sulfur_asset_resource_release(&root.resource);
    root.source = NULL;

    assert_int_equal(sulfur_asset_provider_unregister("fixture"), SUCCESS);
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_resource, &root), SULFUR_STATUS_UNSUPPORTED);
    struct provider_calls replacement = {0};
    assert_int_equal(sulfur_asset_provider_register("fixture", load_fixture, &replacement), SUCCESS);
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_resource, &root), SUCCESS);
    assert_int_equal(replacement.root, 1);
    sulfur_asset_resource_release(&root.resource);
    assert_int_equal(sulfur_asset_cache_clear(cache), SUCCESS);
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_resource, &root), SUCCESS);
    assert_int_equal(replacement.root, 2);
    sulfur_asset_resource_release(&root.resource);
    sulfur_asset_cache *tiny;
    assert_int_equal(sulfur_asset_cache_create(1, &tiny), SUCCESS);
    assert_int_equal(sulfur_asset_cache_run(tiny, load_shared_resource, &root), SUCCESS);
    sulfur_asset_resource_release(&root.resource);
    assert_int_equal(sulfur_asset_cache_run(tiny, load_shared_resource, &root), SUCCESS);
    sulfur_asset_resource_release(&root.resource);
    assert_int_equal(replacement.root, 4);
    sulfur_asset_cache_destroy(tiny);
    assert_int_equal(sulfur_asset_provider_unregister("fixture"), SUCCESS);

    sulfur_asset_cache_destroy(cache);
    sulfur_scene_document_destroy(first);
    sulfur_scene_document_destroy(second);
    assert_memory_equal(alias.resource.data, "<X3D", 4);
    sulfur_asset_resource_release(&alias.resource);
    const uint8_t *pixels;
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SUCCESS);
    assert_memory_equal(pixels, ((const uint8_t[]){255, 0, 0, 255}), 4);
    sulfur_image_destroy(image);
}

static sulfur_status load_deferred_provider(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    assert_string_equal(source, "deferredcache://store/root.x3d");
    assert_string_equal(reference, "deferredcache://store/child.x3d");
    atomic_uint *calls = user;
    atomic_fetch_add(calls, 1U);
    const sulfur_status status = resolve_deferred(source, "child.x3d", limit, NULL, resource, location);
    location->effective = reference;
    return status;
}

static void test_shared_file_replacement(void **state)
{
    (void)state;
    const char *temporary = getenv("TEST_TMPDIR");
    assert_non_null(temporary);
    char path[4096];
    assert_true(snprintf(path, sizeof(path), "%s/asset-XXXXXX", temporary) < (int)sizeof(path));
    int fd = mkstemp(path);
    assert_true(fd >= 0);
    assert_int_equal(write(fd, "old", 3), 3);
    sulfur_asset_cache *cache;
    assert_int_equal(sulfur_asset_cache_create(0, &cache), SUCCESS);
    struct shared_resource_request first = {.reference = path, .limit = 100};
    struct shared_resource_request second = {.reference = path, .limit = 100};
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_resource, &first), SUCCESS);
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_resource, &second), SUCCESS);
    assert_ptr_equal(first.resource.data, second.resource.data);
    sulfur_asset_resource_release(&second.resource);
    assert_int_equal(lseek(fd, 0, SEEK_SET), 0);
    assert_int_equal(write(fd, "fresh", 5), 5);
    assert_int_equal(close(fd), 0);
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_resource, &second), SUCCESS);
    assert_int_equal(second.resource.size, 5);
    assert_memory_equal(second.resource.data, "fresh", 5);
    assert_memory_equal(first.resource.data, "old", 3);
    sulfur_asset_resource_release(&first.resource);
    sulfur_asset_resource_release(&second.resource);
    sulfur_asset_cache_destroy(cache);
    assert_int_equal(unlink(path), 0);
}

static sulfur_status load_deferred_parent(void *user)
{
    const char xml[] = "<X3D profile='Immersive' version='3.3'><Scene>"
        "<Inline DEF='Portal' load='false' url='&quot;child.x3d&quot;'/></Scene></X3D>";
    return sulfur_scene_document_load_memory(xml, sizeof(xml) - 1U, "deferredcache://store/root.x3d", NULL, NULL, user);
}

static void test_shared_cache_deferred_worker(void **state)
{
    (void)state;
    atomic_uint calls = 0;
    assert_int_equal(sulfur_asset_provider_register("deferredcache", load_deferred_provider, &calls), SUCCESS);
    sulfur_asset_cache *cache;
    assert_int_equal(sulfur_asset_cache_create(0, &cache), SUCCESS);
    struct shared_resource_request child = {.source = "deferredcache://store/root.x3d", .reference = "child.x3d",
        .limit = 1024};
    assert_int_equal(sulfur_asset_cache_run(cache, load_shared_resource, &child), SUCCESS);
    sulfur_asset_resource_release(&child.resource);

    sulfur_scene_document *document;
    sulfur_scene_instance *instance;
    sulfur_scene_document_runtime *runtime;
    assert_int_equal(sulfur_asset_cache_run(cache, load_deferred_parent, &document), SUCCESS);
    sulfur_asset_cache_destroy(cache);
    assert_int_equal(sulfur_scene_document_instance_create(document, &instance), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_create(document, instance, NULL, &runtime), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, 0, 1), SUCCESS);
    sulfur_x3d_runtime *x3d = sulfur_scene_document_runtime_get_x3d(runtime);
    sulfur_x3d_inline_information inline_info;
    assert_int_equal(sulfur_x3d_runtime_get_inline(x3d, 0, &inline_info), SUCCESS);
    assert_int_equal(sulfur_x3d_runtime_send(x3d, inline_info.node.scope, inline_info.node.source_node, "set_load",
        SULFUR_X3D_SFBOOL, (const double[]){1}, 1), SUCCESS);
    sulfur_scene_document_load *load;
    assert_int_equal(sulfur_scene_document_runtime_take_load(runtime, 0, &load), SUCCESS);
    assert_non_null(load);
    assert_int_equal(sulfur_scene_document_load_submit(load), SUCCESS);
    sulfur_status loaded;
    assert_int_equal(sulfur_scene_document_load_join(load, &loaded), SUCCESS);
    assert_int_equal(loaded, SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_complete_load(runtime, load, 0), SUCCESS);
    assert_int_equal(atomic_load(&calls), 1);
    sulfur_scene_document_load_destroy(load);
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
    assert_int_equal(sulfur_asset_provider_unregister("deferredcache"), SUCCESS);
}

static sulfur_status resolve_inline_fbx(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    (void)user;
    if (strcmp(reference, "motion.fbx") != 0) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    assert_string_equal(source, "gallery.x3d");
    location->effective = "examples/graphics/fbx_motion.fbx";
    return sulfur_asset_load(location->effective, limit, resource);
}

static void test_inline_fbx(void **state)
{
    (void)state;
    const char xml[] = "<X3D profile='Immersive' version='3.3'><Scene>"
        "<Inline url='&quot;motion.fbx&quot;'/></Scene></X3D>";
    const sulfur_scene_document_configuration config = {.resolver.relative = resolve_inline_fbx};
    sulfur_scene_document *document = NULL;
    sulfur_scene_document_diagnostic diagnostic;
    const sulfur_status status = sulfur_scene_document_load_memory(xml, sizeof(xml) - 1U, "gallery.x3d",
        &config, &diagnostic, &document);
    if (status != SUCCESS) {
        fprintf(stderr, "%s at %s\n", diagnostic.reason, diagnostic.source);
        assert_int_equal(status, SUCCESS);
    }
    sulfur_scene_document_information info;
    assert_int_equal(sulfur_scene_document_get_information(document, &info), SUCCESS);
    assert_int_equal(info.diagnostic_count, 0);
    const sulfur_scene_asset *scene = sulfur_scene_document_get_scene(document);
    bool found = false;
    for (uint32_t i = 0; i < scene->node_count; ++i) {
        const char *name = scene->nodes[i].name;
        found |= name != NULL && strcmp(name, "JointTip") == 0;
    }
    assert_true(found);
    sulfur_scene_document_destroy(document);
}

static void test_fbx_file(void **state)
{
    (void)state;
    sulfur_scene_document *document;
    sulfur_scene_document_diagnostic diagnostic;
    assert_int_equal(sulfur_scene_document_load_file("examples/graphics/fbx_motion.fbx", NULL, &diagnostic, &document),
        SUCCESS);
    sulfur_scene_document_information info;
    assert_int_equal(sulfur_scene_document_get_information(document, &info), SUCCESS);
    assert_int_equal(info.format, SULFUR_SCENE_DOCUMENT_FBX);
    assert_string_equal(info.source, "examples/graphics/fbx_motion.fbx");
    assert_true(info.animation_count >= 1U);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_document_instance_create(document, &instance), SUCCESS);
    sulfur_scene_document_runtime *runtime;
    assert_int_equal(sulfur_scene_document_runtime_create(document, instance, NULL, &runtime), SUCCESS);
    assert_int_equal(sulfur_scene_document_runtime_play_animation(runtime, 0U, NULL), SUCCESS);
    const uint64_t before = sulfur_scene_instance_revision(instance);
    assert_int_equal(sulfur_scene_document_runtime_step(runtime, .5, 1.f), SUCCESS);
    assert_int_not_equal(sulfur_scene_instance_revision(instance), before);
    sulfur_scene_document_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_document_destroy(document);
}

static void test_failures(void **state)
{
    (void)state;
    sulfur_scene_document *document = (sulfur_scene_document *)&document;
    sulfur_scene_document_diagnostic diagnostic;
    const char prose[] = "hello world\n";
    assert_int_equal(sulfur_scene_document_load_memory(prose, sizeof(prose) - 1U, "notes.txt", NULL, &diagnostic,
        &document), SULFUR_STATUS_UNSUPPORTED);
    assert_null(document);
    assert_int_equal(diagnostic.kind, SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_IDENTIFICATION);
    assert_int_equal(diagnostic.format, SULFUR_SCENE_DOCUMENT_AUTO);
    assert_string_equal(diagnostic.source, "notes.txt");
    assert_true(diagnostic.reason[0] != '\0');

    const char broken[] = "<X3D profile='Interchange' version='3.3'>\n<Scene><Shape></Scene></X3D>";
    assert_int_not_equal(sulfur_scene_document_load_memory(broken, sizeof(broken) - 1U, "broken.x3d", NULL, &diagnostic,
        &document), SUCCESS);
    assert_int_equal(diagnostic.format, SULFUR_SCENE_DOCUMENT_X3D);
    assert_int_equal(diagnostic.kind, SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_SYNTAX);
    assert_true(diagnostic.line >= 1U);
    assert_true(diagnostic.reason[0] != '\0');

    const char gltf[] = "{\"asset\":{\"version\":\"9.0\"}}";
    assert_int_not_equal(sulfur_scene_document_load_memory(gltf, sizeof(gltf) - 1U, "old.gltf", NULL, &diagnostic,
        &document), SUCCESS);
    assert_int_equal(diagnostic.format, SULFUR_SCENE_DOCUMENT_GLTF);
    assert_int_not_equal(diagnostic.kind, SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_NONE);
    assert_true(diagnostic.reason[0] != '\0');

    const char over_budget[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"buffers\":[{\"uri\":\"data:application/octet-stream;base64,AAAAAAAAAAA=\",\"byteLength\":8}]}";
    const sulfur_gltf_configuration gltf_limits = {.limits.max_resource_bytes = 4};
    const sulfur_model_configuration model_limits = {.gltf = &gltf_limits};
    const sulfur_scene_document_configuration bounded = {.model = &model_limits};
    assert_int_equal(sulfur_scene_document_load_memory(over_budget, sizeof(over_budget) - 1U, "budget.gltf",
        &bounded, &diagnostic, &document), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(diagnostic.kind, SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_LIMIT);
    assert_string_equal(diagnostic.subject, "buffers");

    const sulfur_scene_document_configuration forced = {.format = SULFUR_SCENE_DOCUMENT_OBJ};
    assert_int_not_equal(sulfur_scene_document_load_memory(x3d_scene, sizeof(x3d_scene) - 1U, NULL, &forced, &diagnostic,
        &document), SUCCESS);
    assert_int_equal(diagnostic.format, SULFUR_SCENE_DOCUMENT_OBJ);
    assert_int_equal(sulfur_scene_document_load_memory(NULL, 0U, NULL, NULL, &diagnostic, &document),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_document_load_file("/nonexistent/scene.x3d", NULL, &diagnostic, &document),
        SULFUR_STATUS_TRANSFER_FAILED);
    assert_int_equal(diagnostic.kind, SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RESOURCE);
    assert_null(document);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_identify),
        cmocka_unit_test(test_x3d_document),
        cmocka_unit_test(test_x3d_default_viewpoint),
        cmocka_unit_test(test_deferred_document_load),
        cmocka_unit_test(test_document_audio_attachment),
        cmocka_unit_test(test_obj_document),
        cmocka_unit_test(test_gltf_document),
        cmocka_unit_test(test_simultaneous_animations),
        cmocka_unit_test(test_resolver),
        cmocka_unit_test(test_provider_loading),
        cmocka_unit_test(test_shared_resource_cache),
        cmocka_unit_test(test_shared_file_replacement),
        cmocka_unit_test(test_shared_cache_deferred_worker),
        cmocka_unit_test(test_fbx_file),
        cmocka_unit_test(test_inline_fbx),
        cmocka_unit_test(test_failures),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}

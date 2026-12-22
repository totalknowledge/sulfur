#include <sulfur/math/arithmetic.h>
#include <sulfur/math/transform.h>
#include <sulfur/scene_audio.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <cmocka.h>

#ifdef __linux__
static unsigned calloc_failure_countdown;

void *__real_calloc(size_t count, size_t size);
void *__wrap_calloc(size_t count, size_t size)
{
    if (calloc_failure_countdown > 0U && --calloc_failure_countdown == 0U) {
        return NULL;
    }
    return __real_calloc(count, size);
}
#endif

typedef struct listening_room {
    sulfur_scene *scene;
    sulfur_scene_instance *instance;
    uint32_t speaker_stand;
    uint32_t speaker;
    sulfur_audio_sound *sound;
    sulfur_audio_element *element;
    sulfur_audio_renderer *renderer;
} listening_room;

static const sulfur_coordinate_system cartesian = {.kind = SULFUR_COORDINATE_CARTESIAN_3D};

static sulfur_audio_sound *steady_mono_sound(void)
{
    static float samples[512];
    for (size_t frame = 0U; frame < 512U; frame++) {
        samples[frame] = 0.5f;
    }
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_INTERLEAVED,
                                                .sample_rate = 48000U,
                                                .channel_count = 1U,
                                                .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},
                                     .planes = {samples},
                                     .frames = 512U};
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    return sound;
}

static listening_room open_room(void)
{
    listening_room room = {0};
    assert_int_equal(sulfur_scene_create(&cartesian, &room.scene), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node stand = sulfur_scene_node_default();
    stand.local = sulfur_transform_translation_f32((sulfur_vec3f){-4.0f, 0.0f, 0.0f});
    assert_int_equal(sulfur_scene_add_node(room.scene, &stand, &room.speaker_stand), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node speaker = sulfur_scene_node_default();
    speaker.local = sulfur_transform_rotate_y_f32((float)(SULFUR_MATH_PI_F64 / 2.0));
    assert_int_equal(sulfur_scene_add_occurrence(room.scene, &speaker, room.speaker_stand, &room.speaker),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(room.scene), &room.instance),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(room.instance), SULFUR_STATUS_SUCCESS);
    room.sound = steady_mono_sound();
    assert_int_equal(sulfur_audio_element_create_object_based(room.sound, &room.element), SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout stereo;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO, &stereo), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create(&stereo, 48000U, 4U, &room.renderer), SULFUR_STATUS_SUCCESS);
    return room;
}

static void close_room(listening_room *room)
{
    sulfur_audio_renderer_destroy(room->renderer);
    sulfur_audio_element_destroy(room->element);
    sulfur_audio_sound_destroy(room->sound);
    sulfur_scene_instance_destroy(room->instance);
    sulfur_scene_destroy(room->scene);
}

static void render_stereo(sulfur_audio_renderer *renderer, uint64_t frame, float *left, float *right, size_t frames)
{
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = 48000U,
                                                .channel_count = 2U,
                                                .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
                                                             SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
                                     .planes = {left, right},
                                     .frames = frames};
    assert_int_equal(sulfur_audio_renderer_render(renderer, frame, &view), SULFUR_STATUS_SUCCESS);
}

static void test_emitters_follow_occurrences(void **state)
{
    (void)state;
    listening_room room = open_room();
    sulfur_scene_audio *bridge = NULL;
    assert_int_equal(sulfur_scene_audio_create(room.instance, room.renderer, 2U, &bridge), SULFUR_STATUS_SUCCESS);
    sulfur_scene_audio_emitter emitter = sulfur_scene_audio_emitter_default();
    emitter.location = (sulfur_vec3d){0.0, 0.0, 1.0};
    emitter.gain = 0.5f;
    assert_int_equal(sulfur_scene_audio_attach(bridge, room.speaker, room.element, &emitter), SULFUR_STATUS_SUCCESS);
    bool follows_sound = false;
    assert_int_equal(sulfur_audio_element_get_follows_sound(room.element, &follows_sound), SULFUR_STATUS_SUCCESS);
    assert_true(follows_sound);
    size_t count = 0U;
    assert_int_equal(sulfur_scene_audio_emitter_count(bridge, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 1U);

    sulfur_audio_listener listener = sulfur_audio_listener_default();
    assert_int_equal(sulfur_scene_audio_update(bridge, &listener), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound_spatial spatial;
    assert_int_equal(sulfur_audio_sound_get_spatial(room.sound, &spatial), SULFUR_STATUS_SUCCESS);
    assert_float_equal(spatial.position[0], -3.0, 1e-6);
    assert_float_equal(spatial.position[1], 0.0, 1e-6);
    assert_float_equal(spatial.position[2], 0.0, 1e-6);
    assert_float_equal(spatial.direction[0], 1.0, 1e-6);
    assert_float_equal(spatial.direction[2], 0.0, 1e-6);
    float gain = 0.0f;
    assert_int_equal(sulfur_audio_element_get_gain(room.element, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, 0.5f, 0.0f);

    float left[256];
    float right[256];
    render_stereo(room.renderer, 0U, left, right, 256U);
    float attenuation = powf(10.0f, -2.0f / 9.0f);
    assert_float_equal(left[0], 0.5f * 0.5f * attenuation, 1e-6);
    assert_float_equal(right[0], 0.0f, 1e-6);

    assert_int_equal(sulfur_scene_instance_set_visible(room.instance, room.speaker_stand, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(room.instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_audio_update(bridge, &listener), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_get_gain(room.element, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, 0.0f, 0.0f);
    render_stereo(room.renderer, 256U, left, right, 256U);
    assert_float_equal(left[255], 0.0f, 0.0f);

    assert_int_equal(sulfur_scene_instance_set_visible(room.instance, room.speaker_stand, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(room.instance), SULFUR_STATUS_SUCCESS);
    emitter.location = (sulfur_vec3d){0.0, 0.0, 0.0};
    emitter.spatialize = false;
    assert_int_equal(sulfur_scene_audio_set_emitter(bridge, room.element, &emitter), SULFUR_STATUS_SUCCESS);
    listener.position = (sulfur_vec3d){8.0, 0.0, 0.0};
    assert_int_equal(sulfur_scene_audio_update(bridge, &listener), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_get_spatial(room.sound, &spatial), SULFUR_STATUS_SUCCESS);
    assert_float_equal(spatial.position[0], -4.0, 1e-6);
    assert_false(spatial.spatialize);
    sulfur_audio_listener received;
    assert_int_equal(sulfur_audio_renderer_get_listener(room.renderer, &received), SULFUR_STATUS_SUCCESS);
    assert_float_equal(received.position.x, 8.0, 0.0);

    assert_int_equal(sulfur_scene_audio_detach(bridge, room.element), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_element_count(room.renderer, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 0U);
    assert_int_equal(sulfur_scene_audio_detach(bridge, room.element), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_audio_attach(bridge, room.speaker, room.element, &emitter), SULFUR_STATUS_SUCCESS);
    sulfur_scene_audio_destroy(bridge);
    assert_int_equal(sulfur_audio_renderer_element_count(room.renderer, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 0U);
    sulfur_scene_audio_destroy(NULL);
    close_room(&room);
}

static void test_bridge_contract(void **state)
{
    (void)state;
    listening_room room = open_room();
    sulfur_scene_audio *bridge = (sulfur_scene_audio *)1;
    assert_int_equal(sulfur_scene_audio_create(NULL, room.renderer, 1U, &bridge), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(bridge);
    assert_int_equal(sulfur_scene_audio_create(room.instance, NULL, 1U, &bridge), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_audio_create(room.instance, room.renderer, 0U, &bridge),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_audio_create(room.instance, room.renderer, 1U, &bridge), SULFUR_STATUS_SUCCESS);
    sulfur_scene_audio_emitter emitter = sulfur_scene_audio_emitter_default();
    assert_int_equal(sulfur_scene_audio_attach(bridge, 99U, room.element, &emitter), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_audio_emitter inverted = emitter;
    inverted.max_front = 0.5;
    assert_int_equal(sulfur_scene_audio_attach(bridge, room.speaker, room.element, &inverted),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    inverted = emitter;
    inverted.direction = (sulfur_vec3d){0.0, 0.0, 0.0};
    assert_int_equal(sulfur_scene_audio_attach(bridge, room.speaker, room.element, &inverted),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    inverted = emitter;
    inverted.gain = -1.0f;
    assert_int_equal(sulfur_scene_audio_attach(bridge, room.speaker, room.element, &inverted),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_audio_attach(bridge, room.speaker, room.element, &emitter), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_audio_attach(bridge, room.speaker, room.element, &emitter),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_sound *other_sound = steady_mono_sound();
    sulfur_audio_element *other = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(other_sound, &other), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_audio_attach(bridge, room.speaker, other, &emitter), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_scene_audio_set_emitter(bridge, other, &emitter), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_listener listener = sulfur_audio_listener_default();
    listener.loudspeaker_distance = 0.0;
    assert_int_equal(sulfur_scene_audio_update(bridge, &listener), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_audio_update(NULL, &listener), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_audio_destroy(bridge);

#ifdef __linux__
    for (unsigned failure = 1U; failure <= 2U; failure++) {
        bridge = (sulfur_scene_audio *)1;
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_scene_audio_create(room.instance, room.renderer, 1U, &bridge),
                         SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(bridge);
    }
    calloc_failure_countdown = 0U;
#endif
    sulfur_audio_element_destroy(other);
    sulfur_audio_sound_destroy(other_sound);
    close_room(&room);
}

static void test_scene_coordinates(void **state)
{
    (void)state;
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_scene_create(&cartesian, &scene), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_set_unit_meters(scene, 0.01), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node enlarged = sulfur_scene_node_default();
    enlarged.local = sulfur_transform_scale_uniform_f32(2.0f);
    uint32_t occurrence;
    assert_int_equal(sulfur_scene_add_node(scene, &enlarged, &occurrence), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance = NULL;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    listening_room room = open_room();
    sulfur_scene_audio *bridge = NULL;
    assert_int_equal(sulfur_scene_audio_create(instance, room.renderer, 1U, &bridge), SULFUR_STATUS_SUCCESS);
    sulfur_scene_audio_emitter emitter = sulfur_scene_audio_emitter_default();
    emitter.location = (sulfur_vec3d){1.0, 0.0, 0.0};
    emitter.direction = (sulfur_vec3d){0.0, 0.0, -3.0};
    emitter.min_back = 2.0;
    emitter.max_back = 4.0;
    assert_int_equal(sulfur_scene_audio_attach(bridge, occurrence, room.element, &emitter), SULFUR_STATUS_SUCCESS);

    sulfur_scene_camera_pose pose = {.origin = {1.0, 2.0, 3.0}};
    assert_int_equal(sulfur_quatd_from_axis_angle((sulfur_vec3d){0.0, 1.0, 0.0}, SULFUR_MATH_PI_F64 / 2.0,
                                                  &pose.orientation),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_listener listener;
    assert_int_equal(sulfur_scene_audio_listener(bridge, &pose, &listener), SULFUR_STATUS_SUCCESS);
    assert_float_equal(listener.position.z, 3.0, 0.0);
    assert_float_equal(listener.orientation.y, pose.orientation.y, 0.0);
    assert_float_equal(listener.loudspeaker_distance, 100.0, 1e-9);
    assert_int_equal(sulfur_scene_audio_set_loudspeaker_distance(bridge, 2.0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_audio_listener(bridge, &pose, &listener), SULFUR_STATUS_SUCCESS);
    assert_float_equal(listener.loudspeaker_distance, 200.0, 1e-9);
    assert_int_equal(sulfur_scene_audio_update(bridge, &listener), SULFUR_STATUS_SUCCESS);

    sulfur_audio_sound_spatial spatial;
    assert_int_equal(sulfur_audio_sound_get_spatial(room.sound, &spatial), SULFUR_STATUS_SUCCESS);
    assert_float_equal(spatial.position[0], 2.0, 1e-9);
    assert_float_equal(spatial.direction[2], -1.0, 1e-9);
    assert_float_equal(spatial.min_front, 2.0, 1e-9);
    assert_float_equal(spatial.max_front, 20.0, 1e-9);
    assert_float_equal(spatial.min_back, 4.0, 1e-9);
    assert_float_equal(spatial.max_back, 8.0, 1e-9);
    sulfur_audio_polar heard;
    assert_int_equal(sulfur_audio_listener_locate(&listener, (sulfur_vec3d){2.0, 0.0, 0.0}, &heard),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(heard.distance, sqrt(1.0 + 4.0 + 9.0) / 200.0, 1e-9);

    assert_int_equal(sulfur_scene_audio_set_loudspeaker_distance(bridge, 0.0), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_audio_set_loudspeaker_distance(NULL, 1.0), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_camera_pose unoriented = {0};
    assert_int_equal(sulfur_scene_audio_listener(bridge, &unoriented, &listener), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_audio_listener(bridge, NULL, &listener), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_audio_destroy(bridge);
    close_room(&room);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_emitters_hear_through_walls(void **state)
{
    (void)state;
    const sulfur_vec3f corners[4] = {{-2.0f, -5.0f, -5.0f}, {-2.0f, 5.0f, -5.0f}, {-2.0f, 5.0f, 5.0f},
                                     {-2.0f, -5.0f, 5.0f}};
    const uint32_t indices[6] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES, .index_count = 6U, .material = UINT32_MAX};
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_scene_create(&cartesian, &scene), SULFUR_STATUS_SUCCESS);
    sulfur_scene_mesh wall = {.geometry = {.positions = corners,
                                           .vertex_count = 4U,
                                           .indices = indices,
                                           .index_count = 6U,
                                           .sections = &section,
                                           .section_count = 1U,
                                           .bounds.box = {{-2.0f, -5.0f, -5.0f}, {-2.0f, 5.0f, 5.0f}}}};
    sulfur_scene_node node = sulfur_scene_node_default();
    assert_int_equal(sulfur_scene_add_mesh(scene, &wall, &node.mesh), SULFUR_STATUS_SUCCESS);
    uint32_t partition = 0U;
    assert_int_equal(sulfur_scene_add_node(scene, &node, &partition), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node speaker = sulfur_scene_node_default();
    speaker.local = sulfur_transform_translation_f32((sulfur_vec3f){-4.0f, 0.0f, 0.0f});
    uint32_t occurrence = 0U;
    assert_int_equal(sulfur_scene_add_node(scene, &speaker, &occurrence), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance = NULL;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    sulfur_scene_acoustic_geometry *geometry = NULL;
    assert_int_equal(sulfur_scene_acoustic_geometry_create(instance, NULL, &geometry), SULFUR_STATUS_SUCCESS);

    listening_room room = open_room();
    sulfur_scene_audio *bridge = NULL;
    assert_int_equal(sulfur_scene_audio_create(instance, room.renderer, 1U, &bridge), SULFUR_STATUS_SUCCESS);
    sulfur_scene_audio_emitter emitter = sulfur_scene_audio_emitter_default();
    assert_int_equal(sulfur_scene_audio_attach(bridge, occurrence, room.element, &emitter), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_audio_set_acoustics(bridge, geometry, NULL), SULFUR_STATUS_SUCCESS);
    sulfur_audio_listener listener = sulfur_audio_listener_default();
    assert_int_equal(sulfur_scene_audio_update(bridge, &listener), SULFUR_STATUS_SUCCESS);
    float bands[SULFUR_AUDIO_ACOUSTIC_BANDS];
    assert_int_equal(sulfur_audio_renderer_get_element_bands(room.renderer, room.element, bands),
                     SULFUR_STATUS_SUCCESS);
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        assert_float_equal(bands[band], 0.0f, 0.0f);
    }
    listener.position = (sulfur_vec3d){-3.0, 0.0, 0.0};
    assert_int_equal(sulfur_scene_audio_update(bridge, &listener), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_get_element_bands(room.renderer, room.element, bands),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(bands[5], 1.0f, 0.0f);
    listener.position = (sulfur_vec3d){0.0, 0.0, 0.0};
    sulfur_scene_acoustic_occlusion_description broken = sulfur_scene_acoustic_occlusion_description_default();
    broken.probe_count = 0U;
    assert_int_equal(sulfur_scene_audio_set_acoustics(bridge, geometry, &broken), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_audio_update(bridge, &listener), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_audio_set_acoustics(bridge, NULL, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_audio_update(bridge, &listener), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_get_element_bands(room.renderer, room.element, bands),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(bands[0], 1.0f, 0.0f);
    assert_int_equal(sulfur_scene_audio_set_acoustics(NULL, geometry, NULL), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_scene_acoustic_zones *zones = NULL;
    assert_int_equal(sulfur_scene_acoustic_zones_create(instance, 1U, &zones), SULFUR_STATUS_SUCCESS);
    sulfur_scene_acoustic_zone booth = sulfur_scene_acoustic_zone_default();
    booth.occurrence = occurrence;
    booth.shape = (sulfur_sdf_primitived){.type = SULFUR_SDF_SPHERE, .radius = 1.0};
    booth.fade = 0.0;
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        booth.transmission[band] = 0.25f;
    }
    uint32_t zone = 0U;
    assert_int_equal(sulfur_scene_acoustic_zones_add(zones, &booth, &zone), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_audio_set_zones(bridge, zones), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_audio_update(bridge, &listener), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_get_element_bands(room.renderer, room.element, bands),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(bands[2], 0.25f, 1e-6);
    listener.position = (sulfur_vec3d){-4.0, 0.5, 0.0};
    assert_int_equal(sulfur_scene_audio_update(bridge, &listener), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_get_element_bands(room.renderer, room.element, bands),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(bands[2], 1.0f, 1e-6);
    assert_int_equal(sulfur_scene_audio_set_zones(bridge, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_audio_set_zones(NULL, zones), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_acoustic_zones_destroy(zones);
    sulfur_scene_audio_destroy(bridge);
    close_room(&room);
    sulfur_scene_acoustic_geometry_destroy(geometry);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_emitters_follow_occurrences),
        cmocka_unit_test(test_bridge_contract),
        cmocka_unit_test(test_scene_coordinates),
        cmocka_unit_test(test_emitters_hear_through_walls),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}

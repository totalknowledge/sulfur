#include <sulfur/math.h>
#include <sulfur/math/transform.h>
#include <sulfur/scene_acoustics.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <cmocka.h>

enum { WALLS, FLOOR, WINDOW, MATERIALS };

static const sulfur_vec3f room_corners[8] = {
    {0.0f, 0.0f, 0.0f}, {4.0f, 0.0f, 0.0f}, {4.0f, 0.0f, 5.0f}, {0.0f, 0.0f, 5.0f},
    {0.0f, 3.0f, 0.0f}, {4.0f, 3.0f, 0.0f}, {4.0f, 3.0f, 5.0f}, {0.0f, 3.0f, 5.0f},
};

static const uint32_t room_indices[] = {
    0U, 1U, 2U, 0U, 2U, 3U,
    4U, 6U, 5U, 4U, 7U, 6U,
    0U, 4U, 5U, 0U, 5U, 1U, 1U, 5U, 6U, 1U, 6U, 2U, 2U, 6U, 7U, 2U, 7U, 3U,
    3U, 7U, 4U, 3U, 4U, 0U,
};

static const sulfur_mesh_section room_sections[] = {
    {.topology = SULFUR_MESH_TRIANGLES, .first_index = 0U, .index_count = 6U, .material = FLOOR},
    {.topology = SULFUR_MESH_TRIANGLES, .first_index = 6U, .index_count = 6U, .material = WALLS},
    {.topology = SULFUR_MESH_TRIANGLES, .first_index = 12U, .index_count = 18U, .material = WALLS},
    {.topology = SULFUR_MESH_TRIANGLES, .first_index = 30U, .index_count = 6U, .material = WINDOW},
};

static const sulfur_vec3f panel_corners[4] = {
    {1.5f, 1.0f, 2.5f}, {2.5f, 1.0f, 2.5f}, {2.5f, 2.0f, 2.5f}, {1.5f, 2.0f, 2.5f}};
static const uint32_t panel_indices[6] = {0U, 1U, 2U, 0U, 2U, 3U};
static const sulfur_mesh_section panel_section = {
    .topology = SULFUR_MESH_TRIANGLES, .index_count = 6U, .material = WALLS};

static const sulfur_scene_axes right_handed_y_up = {
    SULFUR_SCENE_AXIS_POSITIVE_X, SULFUR_SCENE_AXIS_POSITIVE_Y, SULFUR_SCENE_AXIS_POSITIVE_Z};

typedef struct acoustic_room {
    sulfur_scene *scene;
    sulfur_scene_instance *instance;
    sulfur_scene_acoustic_geometry *geometry;
    uint32_t materials[MATERIALS];
    uint32_t panel;
} acoustic_room;

static void add_shape(acoustic_room *room, const sulfur_vec3f *positions, uint32_t vertex_count,
                      const uint32_t *indices, uint32_t index_count, const sulfur_mesh_section *sections,
                      uint32_t section_count, sulfur_aabbf bounds, uint32_t *occurrence)
{
    sulfur_scene_mesh mesh = {.geometry = {.positions = positions,
                                           .vertex_count = vertex_count,
                                           .indices = indices,
                                           .index_count = index_count,
                                           .sections = sections,
                                           .section_count = section_count,
                                           .material_count = MATERIALS,
                                           .bounds.box = bounds},
                              .shared_materials = room->materials};
    uint32_t resource = 0U;
    assert_int_equal(sulfur_scene_add_mesh(room->scene, &mesh, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = resource;
    assert_int_equal(sulfur_scene_add_node(room->scene, &node, occurrence), SULFUR_STATUS_SUCCESS);
}

static acoustic_room open_room(bool panel, double unit_meters)
{
    acoustic_room room = {.panel = UINT32_MAX};
    assert_int_equal(sulfur_scene_create(NULL, &room.scene), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_set_axes(room.scene, right_handed_y_up, unit_meters),
                     SULFUR_STATUS_SUCCESS);
    for (uint32_t material = 0U; material < MATERIALS; material++) {
        sulfur_mesh_material surface = sulfur_mesh_material_default(SULFUR_SHADING_TRADITIONAL);
        assert_int_equal(sulfur_scene_add_material(room.scene, &surface, NULL, 0U, &room.materials[material]),
                         SULFUR_STATUS_SUCCESS);
    }
    uint32_t shell = 0U;
    add_shape(&room, room_corners, 8U, room_indices, 36U, room_sections, 4U,
              (sulfur_aabbf){{0.0f, 0.0f, 0.0f}, {4.0f, 3.0f, 5.0f}}, &shell);
    if (panel) {
        add_shape(&room, panel_corners, 4U, panel_indices, 6U, &panel_section, 1U,
                  (sulfur_aabbf){{1.5f, 1.0f, 2.5f}, {2.5f, 2.0f, 2.5f}}, &room.panel);
    }
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(room.scene), &room.instance),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(room.instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_geometry_create(room.instance, NULL, &room.geometry),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_acoustic_material carpet;
    sulfur_audio_acoustic_material glass;
    assert_int_equal(sulfur_audio_acoustic_material_get_preset(SULFUR_AUDIO_ACOUSTIC_CARPET, &carpet),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_acoustic_material_get_preset(SULFUR_AUDIO_ACOUSTIC_GLASS, &glass),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_geometry_set_material(room.geometry, room.materials[FLOOR], &carpet),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_geometry_set_material(room.geometry, room.materials[WINDOW], &glass),
                     SULFUR_STATUS_SUCCESS);
    return room;
}

static void close_room(acoustic_room *room)
{
    sulfur_scene_acoustic_geometry_destroy(room->geometry);
    sulfur_scene_instance_destroy(room->instance);
    sulfur_scene_destroy(room->scene);
}

static void test_trace_and_transmission(void **state)
{
    (void)state;
    acoustic_room room = open_room(false, 1.0);
    sulfur_scene_acoustic_hit hit;
    bool found = false;
    sulfur_vec3d centre = {2.0, 1.5, 2.5};
    assert_int_equal(sulfur_scene_acoustic_geometry_trace(room.geometry, centre, (sulfur_vec3d){0.0, -2.0, 0.0},
                                                          INFINITY, &hit, &found),
                     SULFUR_STATUS_SUCCESS);
    assert_true(found);
    assert_float_equal(hit.distance, 1.5, 1e-12);
    assert_float_equal(hit.point.y, 0.0, 1e-12);
    assert_float_equal(hit.normal.y, 1.0, 1e-12);
    assert_int_equal(hit.material, room.materials[FLOOR]);
    assert_float_equal(hit.acoustic.absorption[5], 0.65f, 1e-6);
    assert_int_equal(sulfur_scene_acoustic_geometry_trace(room.geometry, centre, (sulfur_vec3d){-1.0, 0.0, 0.0}, 1.0,
                                                          &hit, &found),
                     SULFUR_STATUS_SUCCESS);
    assert_false(found);
    assert_int_equal(sulfur_scene_acoustic_geometry_trace(room.geometry, centre, (sulfur_vec3d){-1.0, 0.0, 0.0}, 3.0,
                                                          &hit, &found),
                     SULFUR_STATUS_SUCCESS);
    assert_true(found);
    assert_int_equal(hit.material, room.materials[WINDOW]);
    assert_float_equal(hit.normal.x, 1.0, 1e-12);
    assert_int_equal(sulfur_scene_acoustic_geometry_trace(room.geometry, centre, (sulfur_vec3d){0.0, 0.0, 0.0}, 3.0,
                                                          &hit, &found),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    float gains[SULFUR_AUDIO_ACOUSTIC_BANDS];
    assert_int_equal(sulfur_scene_acoustic_geometry_transmission(room.geometry, centre, (sulfur_vec3d){3.0, 1.0, 4.0},
                                                                 gains),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[0], 1.0f, 0.0f);
    assert_int_equal(sulfur_scene_acoustic_geometry_transmission(room.geometry, centre,
                                                                 (sulfur_vec3d){-3.0, 1.5, 2.5}, gains),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[3], sqrtf(0.02f), 1e-6);
    assert_int_equal(sulfur_scene_acoustic_geometry_transmission(room.geometry, centre, (sulfur_vec3d){9.0, 1.5, 2.5},
                                                                 gains),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[3], 0.0f, 0.0f);
    assert_int_equal(sulfur_scene_acoustic_geometry_transmission(room.geometry, centre, (sulfur_vec3d){0.0, 1.5, 0.0},
                                                                 gains),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[0], 1.0f, 0.0f);

    assert_int_equal(sulfur_scene_acoustic_geometry_set_material(room.geometry, room.materials[WINDOW], NULL),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_geometry_transmission(room.geometry, centre,
                                                                 (sulfur_vec3d){-3.0, 1.5, 2.5}, gains),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[3], 0.0f, 0.0f);
    close_room(&room);
}

static void test_room_and_contract(void **state)
{
    (void)state;
    acoustic_room room = open_room(false, 1.0);
    sulfur_audio_acoustic_surface surfaces[MATERIALS + 1U];
    sulfur_scene_acoustic_room estimate;
    assert_int_equal(sulfur_scene_acoustic_geometry_room(room.geometry, surfaces, MATERIALS, &estimate),
                     SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_scene_acoustic_geometry_room(room.geometry, surfaces, MATERIALS + 1U, &estimate),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(estimate.volume, 60.0, 1e-6);
    assert_float_equal(estimate.area, 94.0, 1e-6);
    assert_int_equal(estimate.surface_count, MATERIALS + 1U);
    assert_float_equal(surfaces[room.materials[FLOOR]].area, 20.0, 1e-6);
    assert_float_equal(surfaces[room.materials[WINDOW]].area, 15.0, 1e-6);
    assert_float_equal(surfaces[room.materials[WALLS]].area, 59.0, 1e-6);
    assert_float_equal(surfaces[MATERIALS].area, 0.0, 0.0);
    assert_float_equal(surfaces[room.materials[FLOOR]].material.absorption[5], 0.65f, 1e-6);
    double seconds[SULFUR_AUDIO_ACOUSTIC_BANDS];
    assert_int_equal(sulfur_audio_acoustic_reverberation_time(surfaces, estimate.surface_count, estimate.volume,
                                                              SULFUR_AUDIO_REVERBERATION_EYRING, seconds),
                     SULFUR_STATUS_SUCCESS);
    assert_true(seconds[0] > 0.0 && isfinite(seconds[0]));

    sulfur_audio_acoustic_material broken = sulfur_audio_acoustic_material_default();
    broken.absorption[0] = 2.0f;
    assert_int_equal(sulfur_scene_acoustic_geometry_set_material(room.geometry, 0U, &broken),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_acoustic_geometry_set_material(room.geometry, UINT32_MAX, &broken),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_acoustic_material read;
    assert_int_equal(sulfur_scene_acoustic_geometry_get_material(room.geometry, 40U, &read), SULFUR_STATUS_SUCCESS);
    assert_float_equal(read.absorption[0], 0.1f, 1e-6);
    sulfur_scene_acoustic_geometry *rejected = NULL;
    assert_int_equal(sulfur_scene_acoustic_geometry_create(room.instance, &broken, &rejected),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(rejected);
    assert_int_equal(sulfur_scene_acoustic_geometry_create(NULL, NULL, &rejected), SULFUR_STATUS_INVALID_ARGUMENT);

    assert_int_equal(sulfur_scene_instance_set_local_f64(room.instance, 0U,
                                                         sulfur_transform_translation_f64((sulfur_vec3d){0.0, 10.0,
                                                                                                         0.0})),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(room.instance), SULFUR_STATUS_SUCCESS);
    sulfur_scene_acoustic_hit hit;
    bool found = false;
    assert_int_equal(sulfur_scene_acoustic_geometry_trace(room.geometry, (sulfur_vec3d){2.0, 0.0, 2.5},
                                                          (sulfur_vec3d){0.0, 1.0, 0.0}, INFINITY, &hit, &found),
                     SULFUR_STATUS_SUCCESS);
    assert_true(found);
    assert_float_equal(hit.distance, 10.0, 1e-9);
    close_room(&room);

    acoustic_room centimetres = open_room(false, 0.01);
    assert_int_equal(sulfur_scene_acoustic_geometry_room(centimetres.geometry, surfaces, MATERIALS + 1U, &estimate),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(estimate.volume, 60.0e-6, 1e-12);
    assert_float_equal(estimate.area, 94.0e-4, 1e-10);
    close_room(&centimetres);
}

static void test_occlusion_and_obstruction(void **state)
{
    (void)state;
    sulfur_scene_acoustic_occlusion_description desc = sulfur_scene_acoustic_occlusion_description_default();
    desc.probe_radius = 1.2;
    sulfur_scene_acoustic_occlusion result;
    sulfur_vec3d listener = {2.0, 1.5, 1.0};
    sulfur_vec3d source = {2.0, 1.5, 4.0};
    acoustic_room open = open_room(false, 1.0);
    assert_int_equal(sulfur_scene_acoustic_geometry_occlusion(open.geometry, source, listener, &desc, &result),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(result.obstruction, 0.0f, 0.0f);
    assert_float_equal(result.occlusion, 0.0f, 0.0f);
    assert_float_equal(result.gains[5], 1.0f, 0.0f);
    close_room(&open);

    acoustic_room screened = open_room(true, 1.0);
    assert_int_equal(sulfur_scene_acoustic_geometry_occlusion(screened.geometry, source, listener, &desc, &result),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(result.obstruction, 1.0f, 0.0f);
    assert_float_equal(result.occlusion, 0.5f, 1e-6);
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        assert_float_equal(result.transmission[band], 0.0f, 0.0f);
        assert_float_equal(result.gains[band], 0.5f * desc.detour_gain[band], 1e-6);
    }
    assert_true(result.gains[0] > result.gains[5]);

    assert_int_equal(sulfur_scene_instance_set_visible(screened.instance, screened.panel, false),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(screened.instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_geometry_occlusion(screened.geometry, source, listener, &desc, &result),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(result.obstruction, 0.0f, 0.0f);

    sulfur_vec3d outside = {2.0, 1.5, 10.0};
    assert_int_equal(sulfur_scene_acoustic_geometry_occlusion(screened.geometry, outside,
                                                              (sulfur_vec3d){2.0, 1.5, 4.0}, &desc, &result),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(result.obstruction, 1.0f, 0.0f);
    assert_float_equal(result.occlusion, 1.0f, 0.0f);
    assert_float_equal(result.gains[0], 0.0f, 0.0f);

    desc.probe_count = 0U;
    assert_int_equal(sulfur_scene_acoustic_geometry_occlusion(screened.geometry, source, listener, &desc, &result),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    close_room(&screened);
}

static double tail_energy(const float *energies, size_t first, size_t last)
{
    double sum = 0.0;
    for (size_t bin = first; bin < last; bin++) {
        sum += energies[bin * SULFUR_AUDIO_ACOUSTIC_BANDS + 2U];
    }
    return sum;
}

static void test_ray_traced_energy(void **state)
{
    (void)state;
    acoustic_room room = open_room(false, 1.0);
    sulfur_scene_acoustic_ray_description desc = sulfur_scene_acoustic_ray_description_default();
    desc.ray_count = 512U;
    desc.bin_count = 50U;
    static float energies[50 * SULFUR_AUDIO_ACOUSTIC_BANDS];
    sulfur_vec3d source = {1.0, 1.5, 1.0};
    sulfur_vec3d listener = {3.0, 1.5, 4.0};
    assert_int_equal(sulfur_scene_acoustic_geometry_trace_energy(room.geometry, source, listener, &desc, energies),
                     SULFUR_STATUS_SUCCESS);
    double distance = sqrt(13.0);
    size_t direct_bin = (size_t)floor(distance / desc.speed_of_sound / desc.bin_seconds);
    assert_true(energies[direct_bin * SULFUR_AUDIO_ACOUSTIC_BANDS] >= 0.25f / (4.0f * 13.0f) - 1e-7f);
    for (size_t bin = 0U; bin < direct_bin; bin++) {
        assert_float_equal(energies[bin * SULFUR_AUDIO_ACOUSTIC_BANDS], 0.0f, 0.0f);
    }
    double early = tail_energy(energies, direct_bin + 1U, 20U);
    double late = tail_energy(energies, 30U, 50U);
    assert_true(early > 0.0);
    assert_true(late > 0.0 && late < early);

    sulfur_math_context *math = NULL;
    assert_int_equal(sulfur_math_context_create(&math), SULFUR_STATUS_SUCCESS);
    static float accelerated[50 * SULFUR_AUDIO_ACOUSTIC_BANDS];
    assert_int_equal(sulfur_scene_acoustic_geometry_trace_energy_accelerated(
                         room.geometry, sulfur_math_context_executor(math), source, listener, &desc, accelerated),
                     SULFUR_STATUS_SUCCESS);
    for (size_t index = 0U; index < 50U * SULFUR_AUDIO_ACOUSTIC_BANDS; index++) {
        assert_float_equal(accelerated[index], energies[index], 1e-6);
    }
    sulfur_math_context_destroy(math);

    if (getenv("SULFUR_TEST_AUDIO_VULKAN") != NULL) {
        sulfur_scene_acoustic_ray_description larger = desc;
        larger.ray_count = 65536U;
        larger.max_order = 0U;
        float reference[50 * SULFUR_AUDIO_ACOUSTIC_BANDS];
        assert_int_equal(sulfur_math_context_create(&math), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_scene_acoustic_geometry_trace_energy_accelerated(
                             room.geometry, sulfur_math_context_executor(math), source, listener, &larger, accelerated),
                         SULFUR_STATUS_SUCCESS);
        sulfur_math_diagnostics diagnostics;
        assert_int_equal(sulfur_math_last_diagnostics(math, &diagnostics), SULFUR_STATUS_SUCCESS);
        assert_int_equal(diagnostics.path, SULFUR_MATH_EXECUTION_SCHEDULED);
        printf("Acoustic ray intersections: %.3f ms on Vulkan\n", diagnostics.compute_device_seconds * 1000.0);
        assert_int_equal(sulfur_scene_acoustic_geometry_trace_energy(room.geometry, source, listener, &larger, reference),
                         SULFUR_STATUS_SUCCESS);
        for (size_t index = 0U; index < 50U * SULFUR_AUDIO_ACOUSTIC_BANDS; index++) {
            assert_float_equal(accelerated[index], reference[index], 5e-6);
        }
        sulfur_math_context_destroy(math);
    }

    sulfur_audio_acoustic_material dead = sulfur_audio_acoustic_material_default();
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        dead.absorption[band] = 1.0f;
    }
    sulfur_scene_acoustic_geometry *anechoic = NULL;
    assert_int_equal(sulfur_scene_acoustic_geometry_create(room.instance, &dead, &anechoic), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_geometry_trace_energy(anechoic, source, listener, &desc, energies),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(tail_energy(energies, direct_bin + 1U, 50U), 0.0, 0.0);
    desc.bin_count = 0U;
    assert_int_equal(sulfur_scene_acoustic_geometry_trace_energy(anechoic, source, listener, &desc, energies),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_acoustic_geometry_destroy(anechoic);
    close_room(&room);
}

static void test_acoustic_zones(void **state)
{
    (void)state;
    acoustic_room room = open_room(false, 1.0);
    sulfur_scene_acoustic_zones *zones = NULL;
    assert_int_equal(sulfur_scene_acoustic_zones_create(room.instance, 3U, &zones), SULFUR_STATUS_SUCCESS);
    sulfur_scene_acoustic_zone hall = sulfur_scene_acoustic_zone_default();
    hall.shape = (sulfur_sdf_primitived){.type = SULFUR_SDF_BOX, .p0 = {2.0, 1.5, 2.5}, .p1 = {2.0, 1.5, 2.5}};
    hall.fade = 0.5;
    const float walls[SULFUR_AUDIO_ACOUSTIC_BANDS] = {0.5f, 0.4f, 0.3f, 0.2f, 0.1f, 0.05f};
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        hall.transmission[band] = walls[band];
        hall.reverb.decay_seconds[band] = 0.8;
    }
    sulfur_scene_acoustic_zone booth = sulfur_scene_acoustic_zone_default();
    booth.shape = (sulfur_sdf_primitived){.type = SULFUR_SDF_SPHERE, .p0 = {1.0, 1.5, 1.0}, .radius = 0.5};
    booth.fade = 0.0;
    booth.priority = 1;
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        booth.transmission[band] = 0.5f;
        booth.reverb.decay_seconds[band] = 0.2;
    }
    uint32_t hall_index = UINT32_MAX;
    uint32_t booth_index = UINT32_MAX;
    assert_int_equal(sulfur_scene_acoustic_zones_add(zones, &hall, &hall_index), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_zones_add(zones, &booth, &booth_index), SULFUR_STATUS_SUCCESS);

    float weights[3];
    float outside = 0.0f;
    assert_int_equal(sulfur_scene_acoustic_zones_weights(zones, (sulfur_vec3d){2.0, 1.5, 2.5}, weights, 3U, &outside),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(weights[hall_index], 1.0f, 1e-6);
    assert_float_equal(outside, 0.0f, 1e-6);
    assert_int_equal(sulfur_scene_acoustic_zones_weights(zones, (sulfur_vec3d){2.0, 1.5, 0.25}, weights, 3U, &outside),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(weights[hall_index], 0.5f, 1e-6);
    assert_float_equal(outside, 0.5f, 1e-6);
    assert_int_equal(sulfur_scene_acoustic_zones_weights(zones, (sulfur_vec3d){1.0, 1.5, 1.0}, weights, 3U, &outside),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(weights[booth_index], 1.0f, 0.0f);
    assert_float_equal(weights[hall_index], 0.0f, 0.0f);
    assert_int_equal(sulfur_scene_acoustic_zones_weights(zones, (sulfur_vec3d){9.0, 0.0, 0.0}, weights, 3U, &outside),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(outside, 1.0f, 0.0f);
    assert_int_equal(sulfur_scene_acoustic_zones_weights(zones, (sulfur_vec3d){9.0, 0.0, 0.0}, weights, 2U, &outside),
                     SULFUR_STATUS_INVALID_RANGE);

    sulfur_audio_reverb_description open_air = sulfur_audio_reverb_description_default();
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        open_air.decay_seconds[band] = 2.0;
    }
    sulfur_audio_reverb_description heard;
    assert_int_equal(sulfur_scene_acoustic_zones_reverb(zones, (sulfur_vec3d){2.0, 1.5, 0.25}, &open_air, &heard),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(heard.decay_seconds[3], 1.4, 1e-6);
    assert_float_equal(heard.size, open_air.size, 0.0);
    assert_float_equal(heard.wet, open_air.wet, 1e-6);

    float gains[SULFUR_AUDIO_ACOUSTIC_BANDS];
    assert_int_equal(sulfur_scene_acoustic_zones_transmission(zones, (sulfur_vec3d){2.0, 1.5, 2.5},
                                                              (sulfur_vec3d){9.0, 0.0, 0.0}, gains),
                     SULFUR_STATUS_SUCCESS);
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        assert_float_equal(gains[band], walls[band], 1e-6);
    }
    assert_int_equal(sulfur_scene_acoustic_zones_transmission(zones, (sulfur_vec3d){1.0, 1.5, 1.0},
                                                              (sulfur_vec3d){2.0, 1.5, 2.5}, gains),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[0], 0.5f, 1e-6);

    sulfur_audio_acoustic_surface surfaces[MATERIALS + 1U];
    sulfur_scene_acoustic_room estimate;
    double expected[SULFUR_AUDIO_ACOUSTIC_BANDS];
    assert_int_equal(sulfur_scene_acoustic_geometry_room(room.geometry, surfaces, MATERIALS + 1U, &estimate),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_acoustic_reverberation_time(surfaces, estimate.surface_count, estimate.volume,
                                                              SULFUR_AUDIO_REVERBERATION_SABINE, expected),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_zones_estimate(zones, hall_index, room.geometry,
                                                          SULFUR_AUDIO_REVERBERATION_SABINE),
                     SULFUR_STATUS_SUCCESS);
    sulfur_scene_acoustic_zone estimated;
    assert_int_equal(sulfur_scene_acoustic_zones_get(zones, hall_index, &estimated), SULFUR_STATUS_SUCCESS);
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        assert_float_equal(estimated.reverb.decay_seconds[band], expected[band], 1e-9);
    }
    assert_float_equal(estimated.reverb.wet, hall.reverb.wet, 0.0);
    assert_int_equal(sulfur_scene_acoustic_geometry_room_within(room.geometry, UINT32_MAX, &booth.shape, surfaces,
                                                                MATERIALS + 1U, &estimate),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(estimate.volume, 4.0 / 3.0 * SULFUR_MATH_PI_F64 * 0.125, 1e-9);
    assert_float_equal(estimate.area, 0.0, 0.0);

    sulfur_scene_acoustic_zone attached = hall;
    attached.occurrence = 0U;
    attached.priority = 2;
    attached.shape.p0 = (sulfur_vec3d){10.0, 1.5, 2.5};
    uint32_t attached_index = UINT32_MAX;
    assert_int_equal(sulfur_scene_acoustic_zones_add(zones, &attached, &attached_index), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_zones_add(zones, &attached, &attached_index), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_scene_instance_set_local_f64(room.instance, 0U,
                                                         sulfur_transform_translation_f64((sulfur_vec3d){-8.0, 0.0,
                                                                                                         0.0})),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(room.instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_zones_weights(zones, (sulfur_vec3d){2.0, 1.5, 2.5}, weights, 3U, &outside),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(weights[attached_index], 1.0f, 1e-6);
    assert_float_equal(weights[hall_index], 0.0f, 0.0f);
    assert_int_equal(sulfur_scene_instance_set_visible(room.instance, 0U, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(room.instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_zones_weights(zones, (sulfur_vec3d){2.0, 1.5, 2.5}, weights, 3U, &outside),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(weights[attached_index], 0.0f, 0.0f);
    assert_float_equal(weights[hall_index], 1.0f, 1e-6);

    assert_int_equal(sulfur_scene_acoustic_zones_remove(zones, attached_index), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_zones_remove(zones, attached_index), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_acoustic_zones_get(zones, attached_index, &estimated), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_acoustic_zone broken = hall;
    broken.fade = -1.0;
    assert_int_equal(sulfur_scene_acoustic_zones_set(zones, hall_index, &broken), SULFUR_STATUS_INVALID_ARGUMENT);
    broken = hall;
    broken.transmission[2] = 2.0f;
    assert_int_equal(sulfur_scene_acoustic_zones_add(zones, &broken, &attached_index), SULFUR_STATUS_INVALID_ARGUMENT);
    broken = hall;
    broken.occurrence = 99U;
    assert_int_equal(sulfur_scene_acoustic_zones_add(zones, &broken, &attached_index), SULFUR_STATUS_INVALID_ARGUMENT);
    broken = hall;
    broken.shape.type = 9U;
    assert_int_equal(sulfur_scene_acoustic_zones_add(zones, &broken, &attached_index), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_acoustic_geometry_room_within(room.geometry, UINT32_MAX, &broken.shape, surfaces,
                                                                MATERIALS + 1U, &estimate),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_acoustic_zones *rejected = NULL;
    assert_int_equal(sulfur_scene_acoustic_zones_create(room.instance, 0U, &rejected), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(rejected);
    sulfur_scene_acoustic_zones_destroy(zones);
    sulfur_scene_acoustic_zones_destroy(NULL);
    close_room(&room);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_trace_and_transmission),
        cmocka_unit_test(test_room_and_contract),
        cmocka_unit_test(test_occlusion_and_obstruction),
        cmocka_unit_test(test_ray_traced_energy),
        cmocka_unit_test(test_acoustic_zones),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}

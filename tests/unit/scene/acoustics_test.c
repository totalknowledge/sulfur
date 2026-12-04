#include <sulfur/scene_acoustics.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <cmocka.h>

enum { WALLS, FLOOR, WINDOW, MATERIALS };

static const sulfur_vec3d room_corners[8] = {
    {0.0, 0.0, 0.0}, {4.0, 0.0, 0.0}, {4.0, 0.0, 5.0}, {0.0, 0.0, 5.0},
    {0.0, 3.0, 0.0}, {4.0, 3.0, 0.0}, {4.0, 3.0, 5.0}, {0.0, 3.0, 5.0},
};

static const uint32_t floor_indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
static const uint32_t ceiling_indices[] = {4U, 6U, 5U, 4U, 7U, 6U};
static const uint32_t side_indices[] = {0U, 4U, 5U, 0U, 5U, 1U, 1U, 5U, 6U, 1U, 6U, 2U, 2U, 6U, 7U, 2U, 7U, 3U};
static const uint32_t window_indices[] = {3U, 7U, 4U, 3U, 4U, 0U};

static sulfur_scene_acoustic_geometry *box_room(void)
{
    sulfur_audio_acoustic_material materials[MATERIALS];
    materials[WALLS] = sulfur_audio_acoustic_material_default();
    assert_int_equal(sulfur_audio_acoustic_material_get_preset(SULFUR_AUDIO_ACOUSTIC_CARPET, &materials[FLOOR]),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_acoustic_material_get_preset(SULFUR_AUDIO_ACOUSTIC_GLASS, &materials[WINDOW]),
                     SULFUR_STATUS_SUCCESS);
    sulfur_scene_acoustic_geometry *geometry = NULL;
    assert_int_equal(sulfur_scene_acoustic_geometry_create(materials, MATERIALS, 14U, &geometry),
                     SULFUR_STATUS_SUCCESS);
    const struct {
        const uint32_t *indices;
        size_t count;
        uint32_t material;
    } parts[] = {
        {floor_indices, 6U, FLOOR},
        {ceiling_indices, 6U, WALLS},
        {side_indices, 18U, WALLS},
        {window_indices, 6U, WINDOW},
    };
    for (size_t part = 0U; part < 4U; part++) {
        sulfur_scene_acoustic_mesh mesh = {.positions = room_corners,
                                           .position_count = 8U,
                                           .indices = parts[part].indices,
                                           .index_count = parts[part].count,
                                           .material = parts[part].material};
        assert_int_equal(sulfur_scene_acoustic_geometry_add_mesh(geometry, &mesh, NULL), SULFUR_STATUS_SUCCESS);
    }
    return geometry;
}

static void test_trace_and_transmission(void **state)
{
    (void)state;
    sulfur_scene_acoustic_geometry *geometry = box_room();
    size_t count = 0U;
    assert_int_equal(sulfur_scene_acoustic_geometry_triangle_count(geometry, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 12U);
    sulfur_scene_acoustic_hit hit;
    bool found = false;
    sulfur_vec3d centre = {2.0, 1.5, 2.5};
    assert_int_equal(sulfur_scene_acoustic_geometry_trace(geometry, centre, (sulfur_vec3d){0.0, -2.0, 0.0}, INFINITY,
                                                          &hit, &found),
                     SULFUR_STATUS_SUCCESS);
    assert_true(found);
    assert_float_equal(hit.distance, 1.5, 1e-12);
    assert_float_equal(hit.point.y, 0.0, 1e-12);
    assert_float_equal(hit.normal.y, 1.0, 1e-12);
    assert_int_equal(hit.material, FLOOR);
    assert_int_equal(sulfur_scene_acoustic_geometry_trace(geometry, centre, (sulfur_vec3d){-1.0, 0.0, 0.0}, 1.0,
                                                          &hit, &found),
                     SULFUR_STATUS_SUCCESS);
    assert_false(found);
    assert_int_equal(sulfur_scene_acoustic_geometry_trace(geometry, centre, (sulfur_vec3d){-1.0, 0.0, 0.0}, 3.0,
                                                          &hit, &found),
                     SULFUR_STATUS_SUCCESS);
    assert_true(found);
    assert_int_equal(hit.material, WINDOW);
    assert_float_equal(hit.normal.x, 1.0, 1e-12);
    assert_int_equal(sulfur_scene_acoustic_geometry_trace(geometry, centre, (sulfur_vec3d){0.0, 0.0, 0.0}, 3.0,
                                                          &hit, &found),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    float gains[SULFUR_AUDIO_ACOUSTIC_BANDS];
    assert_int_equal(sulfur_scene_acoustic_geometry_transmission(geometry, centre, (sulfur_vec3d){3.0, 1.0, 4.0},
                                                                 gains),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[0], 1.0f, 0.0f);
    assert_int_equal(sulfur_scene_acoustic_geometry_transmission(geometry, centre, (sulfur_vec3d){-3.0, 1.5, 2.5},
                                                                 gains),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[3], sqrtf(0.02f), 1e-6);
    assert_int_equal(sulfur_scene_acoustic_geometry_transmission(geometry, centre, (sulfur_vec3d){9.0, 1.5, 2.5},
                                                                 gains),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[3], 0.0f, 0.0f);
    sulfur_scene_acoustic_geometry_destroy(geometry);
}

static void test_room_and_contract(void **state)
{
    (void)state;
    sulfur_scene_acoustic_geometry *geometry = box_room();
    sulfur_audio_acoustic_surface surfaces[MATERIALS];
    sulfur_scene_acoustic_room room;
    assert_int_equal(sulfur_scene_acoustic_geometry_room(geometry, surfaces, MATERIALS - 1U, &room),
                     SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_scene_acoustic_geometry_room(geometry, surfaces, MATERIALS, &room), SULFUR_STATUS_SUCCESS);
    assert_float_equal(room.volume, 60.0, 1e-9);
    assert_float_equal(room.area, 94.0, 1e-9);
    assert_int_equal(room.surface_count, MATERIALS);
    assert_float_equal(surfaces[FLOOR].area, 20.0, 1e-9);
    assert_float_equal(surfaces[WINDOW].area, 15.0, 1e-9);
    assert_float_equal(surfaces[WALLS].area, 59.0, 1e-9);
    double seconds[SULFUR_AUDIO_ACOUSTIC_BANDS];
    assert_int_equal(sulfur_audio_acoustic_reverberation_time(surfaces, room.surface_count, room.volume,
                                                              SULFUR_AUDIO_REVERBERATION_EYRING, seconds),
                     SULFUR_STATUS_SUCCESS);
    assert_true(seconds[0] > 0.0 && isfinite(seconds[0]));

    sulfur_scene_acoustic_mesh extra = {.positions = room_corners,
                                        .position_count = 8U,
                                        .indices = floor_indices,
                                        .index_count = 6U,
                                        .material = WALLS};
    assert_int_equal(sulfur_scene_acoustic_geometry_add_mesh(geometry, &extra, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_geometry_add_mesh(geometry, &extra, NULL), SULFUR_STATUS_RESOURCE_BUSY);
    extra.material = MATERIALS;
    assert_int_equal(sulfur_scene_acoustic_geometry_add_mesh(geometry, &extra, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_acoustic_geometry_clear(geometry), SULFUR_STATUS_SUCCESS);
    extra.material = FLOOR;
    extra.index_count = 5U;
    assert_int_equal(sulfur_scene_acoustic_geometry_add_mesh(geometry, &extra, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    extra.index_count = 6U;
    sulfur_mat4d lift = sulfur_transform_translation_f64((sulfur_vec3d){0.0, 10.0, 0.0});
    assert_int_equal(sulfur_scene_acoustic_geometry_add_mesh(geometry, &extra, &lift), SULFUR_STATUS_SUCCESS);
    sulfur_scene_acoustic_hit hit;
    bool found = false;
    assert_int_equal(sulfur_scene_acoustic_geometry_trace(geometry, (sulfur_vec3d){2.0, 0.0, 2.5},
                                                          (sulfur_vec3d){0.0, 1.0, 0.0}, INFINITY, &hit, &found),
                     SULFUR_STATUS_SUCCESS);
    assert_true(found);
    assert_float_equal(hit.distance, 10.0, 1e-9);
    sulfur_scene_acoustic_geometry_destroy(geometry);

    sulfur_audio_acoustic_material broken = sulfur_audio_acoustic_material_default();
    broken.absorption[0] = 2.0f;
    sulfur_scene_acoustic_geometry *rejected = NULL;
    assert_int_equal(sulfur_scene_acoustic_geometry_create(&broken, 1U, 4U, &rejected),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(rejected);
}

static void test_occlusion_and_obstruction(void **state)
{
    (void)state;
    sulfur_scene_acoustic_geometry *geometry = box_room();
    sulfur_scene_acoustic_occlusion_desc desc = sulfur_scene_acoustic_occlusion_desc_default();
    desc.probe_radius = 1.2;
    sulfur_scene_acoustic_occlusion result;
    sulfur_vec3d listener = {2.0, 1.5, 1.0};
    sulfur_vec3d source = {2.0, 1.5, 4.0};
    assert_int_equal(sulfur_scene_acoustic_geometry_occlusion(geometry, source, listener, &desc, &result),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(result.obstruction, 0.0f, 0.0f);
    assert_float_equal(result.occlusion, 0.0f, 0.0f);
    assert_float_equal(result.gains[5], 1.0f, 0.0f);

    const sulfur_vec3d panel[4] = {{1.5, 1.0, 2.5}, {2.5, 1.0, 2.5}, {2.5, 2.0, 2.5}, {1.5, 2.0, 2.5}};
    const uint32_t panel_indices[6] = {0U, 1U, 2U, 0U, 2U, 3U};
    sulfur_scene_acoustic_mesh screen = {.positions = panel,
                                         .position_count = 4U,
                                         .indices = panel_indices,
                                         .index_count = 6U,
                                         .material = WALLS};
    assert_int_equal(sulfur_scene_acoustic_geometry_add_mesh(geometry, &screen, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_acoustic_geometry_occlusion(geometry, source, listener, &desc, &result),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(result.obstruction, 1.0f, 0.0f);
    assert_float_equal(result.occlusion, 0.5f, 1e-6);
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        assert_float_equal(result.transmission[band], 0.0f, 0.0f);
        assert_float_equal(result.gains[band], 0.5f * desc.detour_gain[band], 1e-6);
    }
    assert_true(result.gains[0] > result.gains[5]);

    sulfur_vec3d outside = {2.0, 1.5, 10.0};
    assert_int_equal(sulfur_scene_acoustic_geometry_occlusion(geometry, outside, (sulfur_vec3d){2.0, 1.5, 4.0},
                                                              &desc, &result),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(result.obstruction, 1.0f, 0.0f);
    assert_float_equal(result.occlusion, 1.0f, 0.0f);
    assert_float_equal(result.gains[0], 0.0f, 0.0f);

    desc.probe_count = 0U;
    assert_int_equal(sulfur_scene_acoustic_geometry_occlusion(geometry, source, listener, &desc, &result),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_acoustic_geometry_destroy(geometry);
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
    sulfur_scene_acoustic_geometry *geometry = box_room();
    sulfur_scene_acoustic_ray_desc desc = sulfur_scene_acoustic_ray_desc_default();
    desc.ray_count = 512U;
    desc.bin_count = 50U;
    static float energies[50 * SULFUR_AUDIO_ACOUSTIC_BANDS];
    sulfur_vec3d source = {1.0, 1.5, 1.0};
    sulfur_vec3d listener = {3.0, 1.5, 4.0};
    assert_int_equal(sulfur_scene_acoustic_geometry_trace_energy(geometry, source, listener, &desc, energies),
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
    sulfur_scene_acoustic_geometry_destroy(geometry);

    sulfur_audio_acoustic_material dead = sulfur_audio_acoustic_material_default();
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        dead.absorption[band] = 1.0f;
    }
    sulfur_scene_acoustic_geometry *anechoic = NULL;
    assert_int_equal(sulfur_scene_acoustic_geometry_create(&dead, 1U, 12U, &anechoic), SULFUR_STATUS_SUCCESS);
    sulfur_scene_acoustic_mesh shell = {.positions = room_corners, .position_count = 8U, .material = 0U};
    const uint32_t *parts[] = {floor_indices, ceiling_indices, side_indices, window_indices};
    const size_t counts[] = {6U, 6U, 18U, 6U};
    for (size_t part = 0U; part < 4U; part++) {
        shell.indices = parts[part];
        shell.index_count = counts[part];
        assert_int_equal(sulfur_scene_acoustic_geometry_add_mesh(anechoic, &shell, NULL), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_scene_acoustic_geometry_trace_energy(anechoic, source, listener, &desc, energies),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(tail_energy(energies, direct_bin + 1U, 50U), 0.0, 0.0);
    desc.bin_count = 0U;
    assert_int_equal(sulfur_scene_acoustic_geometry_trace_energy(anechoic, source, listener, &desc, energies),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_acoustic_geometry_destroy(anechoic);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_trace_and_transmission),
        cmocka_unit_test(test_room_and_contract),
        cmocka_unit_test(test_occlusion_and_obstruction),
        cmocka_unit_test(test_ray_traced_energy),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}

#define _POSIX_C_SOURCE 200809L

#include "platform/platform_internal.h"
#ifndef _WIN32
#include <unistd.h>
#endif
#include "examples/graphics/geometry_gallery.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const sulfur_graphics_color card_bg = {.105f, .148f, .214f, 1.f};
static const sulfur_graphics_color card_ink = {.92f, .96f, 1.f, 1.f};
static const sulfur_graphics_color card_muted = {.64f, .74f, .86f, 1.f};

void geom_resolve_external_path(const char *input, char *out, size_t capacity)
{
    if (input[0] == '/') {
        snprintf(out, capacity, "%s", input);
        return;
    }
    const char *working_dir = getenv("BUILD_WORKING_DIRECTORY");
    if (working_dir != NULL && working_dir[0] != '\0') {
        const int n = snprintf(out, capacity, "%s/%s", working_dir, input);
        if (n > 0 && (size_t)n < capacity && access(out, R_OK) == 0) {
            return;
        }
        if (access(input, R_OK) == 0) {
            snprintf(out, capacity, "%s", input);
            return;
        }
        if (n > 0 && (size_t)n < capacity) {
            return;
        }
    }
    snprintf(out, capacity, "%s", input);
}

sulfur_status geom_upload_primitive_view(sulfur_graphics_context *graphics,
    const sulfur_geometry_view *geometry, sulfur_graphics_geometry **out)
{
    const sulfur_graphics_geometry_description desc = {
        .positions = (const float *)geometry->positions,
        .position_components = 3U,
        .vertex_count = geometry->vertex_count,
        .normals = (const float *)geometry->normals,
        .texcoords = (const float *)geometry->texcoords,
        .colors = (const float *)geometry->colors,
        .indices = geometry->indices,
        .index_count = geometry->index_count,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    return sulfur_graphics_geometry_create(graphics, &desc, out);
}

sulfur_mat4f geom_viewport_matrix(float x, float y, float w, float h,
    float total_width, float total_height)
{
    return (sulfur_mat4f){{
        w / total_width, 0.f, 0.f, (2.f * x + w) / total_width - 1.f,
        0.f, h / total_height, 0.f, (2.f * y + h) / total_height - 1.f,
        0.f, 0.f, 1.f, 0.f,
        0.f, 0.f, 0.f, 1.f,
    }};
}

sulfur_status geom_draw_card_box(sulfur_graphics_target *target,
    float x, float y, float w, float h, const char *title, const char *footer)
{
    sulfur_status status = sulfur_graphics_fill_rounded_rect(target, x, y, w, h, 9.f, card_bg);
    if (status == SULFUR_STATUS_SUCCESS && title != NULL) {
        status = sulfur_graphics_draw_text(target, title, x + 10.f, y + 21.f, 14.5f,
            w - 20.f, card_ink);
    }
    if (status == SULFUR_STATUS_SUCCESS && footer != NULL) {
        status = sulfur_graphics_draw_text(target, footer, x + 10.f, y + h - 9.f, 11.5f,
            w - 20.f, card_muted);
    }
    return status;
}

static sulfur_status create_shared_shapes(sulfur_graphics_context *graphics, geom_shared *shared)
{
    sulfur_primitive_mesh *mesh = NULL;
    sulfur_status status = sulfur_primitive_sphere(1.f, 48U, 24U, NULL, &mesh);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0U; i < mesh->geometry.vertex_count; ++i) {
            mesh->texcoords[i] = sulfur_vec2f_sub((sulfur_vec2f){1.f, 1.f}, mesh->texcoords[i]);
        }
        status = geom_upload_primitive_view(graphics, &mesh->geometry, &shared->shapes[0]);
    }
    sulfur_primitive_mesh_destroy(mesh);
    mesh = NULL;

    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_primitive_torus(.72f, .30f, 48U, 24U, NULL, &mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = geom_upload_primitive_view(graphics, &mesh->geometry, &shared->shapes[1]);
        }
        sulfur_primitive_mesh_destroy(mesh);
        mesh = NULL;
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_primitive_box_description box = {1.35f, 1.35f, 1.35f, 2U, 2U, 2U, SULFUR_BOX_ALL_FACES};
        status = sulfur_primitive_box(&box, NULL, &mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = geom_upload_primitive_view(graphics, &mesh->geometry, &shared->shapes[2]);
        }
        sulfur_primitive_mesh_destroy(mesh);
        mesh = NULL;
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_primitive_disk_description disk_desc = {
            .outer_radius = 1.f,
            .radial_segments = 1U,
            .angular_segments = 32U,
            .end_angle = 2.0 * SULFUR_MATH_PI_F32,
        };
        status = sulfur_primitive_disk(&disk_desc, NULL, &mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = geom_upload_primitive_view(graphics, &mesh->geometry, &shared->disk);
        }
        sulfur_primitive_mesh_destroy(mesh);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        static const float recv_pos[] = {-2.f, -1.f, 2.f, -1.f, 2.f, 1.f, -2.f, 1.f};
        static const float normals[] = {0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f};
        static const float uv[] = {0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f, 1.f};
        static const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
        const sulfur_graphics_geometry_description recv_desc = {
            .positions = recv_pos,
            .position_components = 2U,
            .vertex_count = 4U,
            .normals = normals,
            .texcoords = uv,
            .indices = indices,
            .index_count = 6U,
            .topology = SULFUR_GRAPHICS_TRIANGLES,
        };
        status = sulfur_graphics_geometry_create(graphics, &recv_desc, &shared->receiver);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        static const float plane_pos[] = {
            -1.f, -1.f, 0.f, 1.f, -1.f, 0.f, 1.f, 1.f, 0.f, -1.f, 1.f, 0.f,
        };
        static const float normals[] = {
            0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f,
        };
        static const float uv[] = {0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f, 1.f};
        static const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
        const sulfur_graphics_geometry_description plane_desc = {
            .positions = plane_pos,
            .position_components = 3U,
            .vertex_count = 4U,
            .normals = normals,
            .texcoords = uv,
            .indices = indices,
            .index_count = 6U,
        };
        status = sulfur_graphics_geometry_create(graphics, &plane_desc, &shared->plane_3d);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        static const float quad_uv[] = {0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f, 1.f};
        static const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
        const sulfur_graphics_geometry_description quad_desc = {
            .positions = quad_uv,
            .position_components = 2U,
            .vertex_count = 4U,
            .texcoords = quad_uv,
            .indices = indices,
            .index_count = 6U,
        };
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &shared->planar_quad);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        static const float plane[] = {
            -1.f, -1.f, 0.f, 1.f, -1.f, 0.f, 1.f, 1.f, 0.f, -1.f, 1.f, 0.f,
        };
        static const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
        static const sulfur_vec3f face_normals[] = {
            {1.f, 0.f, 0.f}, {-1.f, 0.f, 0.f},
            {0.f, 1.f, 0.f}, {0.f, -1.f, 0.f},
            {0.f, 0.f, 1.f}, {0.f, 0.f, -1.f},
        };
        float cube[36][3];
        float cube_normals[36][3];
        for (size_t face = 0U; face < 6U; ++face) {
            const sulfur_vec3f n = face_normals[face];
            const sulfur_vec3f axis = face == 2U || face == 3U ?
                (sulfur_vec3f){0.f, 0.f, 1.f} : (sulfur_vec3f){0.f, 1.f, 0.f};
            const sulfur_vec3f u = sulfur_vec3f_cross(axis, n);
            const sulfur_vec3f v = sulfur_vec3f_cross(n, u);
            for (size_t i = 0U; i < 6U; ++i) {
                const uint32_t corner = indices[i];
                const sulfur_vec3f p = sulfur_vec3f_add(n, sulfur_vec3f_add(
                    sulfur_vec3f_scale(u, plane[3U * corner]),
                    sulfur_vec3f_scale(v, plane[3U * corner + 1U])));
                const size_t vertex = 6U * face + i;
                cube[vertex][0] = p.x;
                cube[vertex][1] = p.y;
                cube[vertex][2] = p.z;
                cube_normals[vertex][0] = n.x;
                cube_normals[vertex][1] = n.y;
                cube_normals[vertex][2] = n.z;
            }
        }
        const sulfur_graphics_geometry_description cube_desc = {
            .positions = cube[0],
            .normals = cube_normals[0],
            .position_components = 3U,
            .vertex_count = 36U,
        };
        status = sulfur_graphics_geometry_create(graphics, &cube_desc, &shared->cube_non_indexed);
    }
    return status;
}

static sulfur_status create_shared_textures(sulfur_graphics_context *graphics, geom_shared *shared)
{
    enum { EXTENT = 64 };
    uint8_t pixels[EXTENT][EXTENT][4];
    for (size_t map = 0U; map < GEOM_SHARED_MAPS; ++map) {
        for (uint32_t y = 0U; y < EXTENT; ++y) {
            for (uint32_t x = 0U; x < EXTENT; ++x) {
                const bool tile = ((x / 8U + y / 8U) % 2U) != 0U;
                uint8_t *pixel = pixels[y][x];
                if (map == 0U) {
                    pixel[0] = tile ? 230U : 28U;
                    pixel[1] = tile ? 184U : 143U;
                    pixel[2] = tile ? 95U : 143U;
                } else if (map == 1U) {
                    pixel[0] = pixel[1] = pixel[2] = tile ? 255U : 0U;
                } else if (map == 2U) {
                    pixel[0] = pixel[1] = pixel[2] = tile ? 255U : 12U;
                } else if (map == 4U) {
                    pixel[0] = tile ? 255U : 52U;
                    pixel[1] = tile ? 74U : 178U;
                    pixel[2] = tile ? 245U : 25U;
                } else if (map == 5U) {
                    pixel[0] = (uint8_t)(128.f + 90.f * sinf((float)x * .785f));
                    pixel[1] = (uint8_t)(128.f + 55.f * sinf((float)y * .785f));
                    pixel[2] = 235U;
                } else {
                    pixel[0] = pixel[1] = pixel[2] = 255U;
                }
                const bool hole = map == 3U && x % 8U >= 2U && y % 8U >= 2U;
                pixel[3] = hole ? 0U : 255U;
            }
        }
        const sulfur_status status = sulfur_graphics_texture_create(graphics, EXTENT, EXTENT,
            pixels[0][0], &shared->maps[map]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }

    static const uint8_t checker[16] = {
        119U, 133U, 155U, 255U, 150U, 164U, 185U, 255U,
        150U, 164U, 185U, 255U, 119U, 133U, 155U, 255U,
    };
    sulfur_status status = sulfur_graphics_texture_create(graphics, 2U, 2U, checker,
        &shared->checker);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    uint8_t mask[64][64][4];
    for (size_t y = 0U; y < 64U; ++y) {
        for (size_t x = 0U; x < 64U; ++x) {
            const size_t offset = (x + y) % 16U;
            const bool stripe = offset < 5U || (x + 64U - y) % 16U < 5U;
            mask[y][x][0] = 238U;
            mask[y][x][1] = 200U;
            mask[y][x][2] = 102U;
            mask[y][x][3] = stripe ? 255U : 0U;
        }
    }
    return sulfur_graphics_texture_create(graphics, 64U, 64U, mask[0][0], &shared->cutout);
}

sulfur_status geom_shared_init(sulfur_graphics_context *graphics, geom_shared *shared)
{
    if (shared->initialized) {
        return SULFUR_STATUS_SUCCESS;
    }
    *shared = (geom_shared){0};
    sulfur_status status = create_shared_shapes(graphics, shared);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = create_shared_textures(graphics, shared);
    }
    sulfur_graphics_material *m = shared->materials;
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < GEOM_SHARED_MATERIALS; ++i) {
        status = sulfur_graphics_material_init(&m[i],
            i == 0U ? SULFUR_GRAPHICS_SHADING_UNLIT : SULFUR_GRAPHICS_SHADING_TRADITIONAL);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        (void)geom_shared_destroy(shared);
        return status;
    }

    m[0].diffuse = (sulfur_vec3f){.44f, .74f, .94f};
    m[1].diffuse = (sulfur_vec3f){.78f, .38f, .32f};
    m[2] = m[1];
    m[2].properties.traditional.specular = (sulfur_vec3f){.93f, .9f, .84f};
    m[2].properties.traditional.shininess = .15f;
    m[3] = m[2];
    m[3].properties.traditional.shininess = .88f;
    m[4].diffuse = (sulfur_vec3f){.27f, .38f, .68f};
    m[4].properties.traditional.specular = (sulfur_vec3f){1.f, .52f, .38f};
    m[4].properties.traditional.shininess = .28f;
    m[5].diffuse = (sulfur_vec3f){0.f, .2f, .18f};
    m[5].emissive = (sulfur_vec3f){.24f, .82f, .70f};
    m[6].diffuse_map = (sulfur_graphics_material_map){shared->maps[0], SULFUR_GRAPHICS_FILTER_LINEAR};
    m[7] = m[2];
    m[7].diffuse = (sulfur_vec3f){.32f, .43f, .60f};
    m[7].properties.traditional.specular_map =
        (sulfur_graphics_material_map){shared->maps[1], SULFUR_GRAPHICS_FILTER_NEAREST};
    m[8] = m[7];
    m[8].properties.traditional.specular_map = (sulfur_graphics_material_map){0};
    m[8].properties.traditional.shininess = .85f;
    m[8].properties.traditional.shininess_map =
        (sulfur_graphics_material_map){shared->maps[2], SULFUR_GRAPHICS_FILTER_NEAREST};
    m[9].diffuse = (sulfur_vec3f){.92f, .71f, .32f};
    m[9].diffuse_map = (sulfur_graphics_material_map){shared->maps[3], SULFUR_GRAPHICS_FILTER_NEAREST};
    m[9].coverage = SULFUR_GRAPHICS_COVERAGE_MASKED;
    m[9].double_sided = true;
    m[10].diffuse = (sulfur_vec3f){.52f, .82f, 1.f};
    m[10].properties.traditional.specular = (sulfur_vec3f){.9f, .95f, 1.f};
    m[10].coverage = SULFUR_GRAPHICS_COVERAGE_BLENDED;
    m[10].opacity = .55f;
    m[11] = m[4];
    m[11].diffuse = (sulfur_vec3f){.76f, .35f, .40f};

    shared->initialized = true;
    return SULFUR_STATUS_SUCCESS;
}

static void destroy_geom_slot(sulfur_graphics_geometry **slot, sulfur_status *status)
{
    if (*slot != NULL) {
        const sulfur_status end = sulfur_graphics_geometry_destroy(*slot);
        *slot = NULL;
        if (*status == SULFUR_STATUS_SUCCESS) {
            *status = end;
        }
    }
}

static void destroy_tex_slot(sulfur_graphics_texture **slot, sulfur_status *status)
{
    if (*slot != NULL) {
        const sulfur_status end = sulfur_graphics_texture_destroy(*slot);
        *slot = NULL;
        if (*status == SULFUR_STATUS_SUCCESS) {
            *status = end;
        }
    }
}

sulfur_status geom_shared_destroy(geom_shared *shared)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < GEOM_SHARED_SHAPES; ++i) {
        destroy_geom_slot(&shared->shapes[i], &status);
    }
    destroy_geom_slot(&shared->receiver, &status);
    destroy_geom_slot(&shared->plane_3d, &status);
    destroy_geom_slot(&shared->cube_non_indexed, &status);
    destroy_geom_slot(&shared->disk, &status);
    destroy_geom_slot(&shared->planar_quad, &status);
    for (size_t i = 0U; i < GEOM_SHARED_MAPS; ++i) {
        destroy_tex_slot(&shared->maps[i], &status);
    }
    destroy_tex_slot(&shared->checker, &status);
    destroy_tex_slot(&shared->cutout, &status);
    shared->initialized = false;
    return status;
}

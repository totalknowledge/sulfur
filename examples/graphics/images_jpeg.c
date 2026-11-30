#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/images.h"

#include <math.h>
#include <string.h>

static const sulfur_graphics_color white_color = {1.f, 1.f, 1.f, 1.f};

static sulfur_status create_textured_cube(sulfur_graphics_context *graphics,
    sulfur_graphics_geometry **cube)
{
    static const float uv[8] = {0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f, 1.f};
    static const uint32_t corners[6] = {0U, 1U, 2U, 0U, 2U, 3U};
    static const sulfur_vec3f faces[6] = {
        {1.f, 0.f, 0.f}, {-1.f, 0.f, 0.f},
        {0.f, 1.f, 0.f}, {0.f, -1.f, 0.f},
        {0.f, 0.f, 1.f}, {0.f, 0.f, -1.f},
    };
    float positions[24][3];
    float normals[24][3];
    float texcoords[24][2];
    uint32_t indices[36];
    for (uint32_t face = 0U; face < 6U; ++face) {
        const sulfur_vec3f n = faces[face];
        const sulfur_vec3f axis = n.y != 0.f ?
            (sulfur_vec3f){0.f, 0.f, 1.f} : (sulfur_vec3f){0.f, 1.f, 0.f};
        const sulfur_vec3f u = sulfur_vec3f_cross(axis, n);
        const sulfur_vec3f v = sulfur_vec3f_cross(n, u);
        for (uint32_t i = 0U; i < 4U; ++i) {
            const uint32_t vertex = 4U * face + i;
            const sulfur_vec3f p = sulfur_vec3f_add(n, sulfur_vec3f_add(
                sulfur_vec3f_scale(u, 2.f * uv[2U * i] - 1.f),
                sulfur_vec3f_scale(v, 2.f * uv[2U * i + 1U] - 1.f)));
            positions[vertex][0] = p.x;
            positions[vertex][1] = p.y;
            positions[vertex][2] = p.z;
            normals[vertex][0] = n.x;
            normals[vertex][1] = n.y;
            normals[vertex][2] = n.z;
            texcoords[vertex][0] = uv[2U * i];
            texcoords[vertex][1] = 1.f - uv[2U * i + 1U];
        }
        for (uint32_t i = 0U; i < 6U; ++i) {
            indices[6U * face + i] = 4U * face + corners[i];
        }
    }
    const sulfur_graphics_geometry_desc desc = {
        .positions = positions[0],
        .normals = normals[0],
        .position_components = 3U,
        .vertex_count = 24U,
        .texcoords = texcoords[0],
        .indices = indices,
        .index_count = 36U,
    };
    return sulfur_graphics_geometry_create(graphics, &desc, cube);
}

sulfur_status images_jpeg_prepare(sulfur_graphics_context *graphics,
    const images_external_asset *external, images_jpeg_demo *demo)
{
    static const char *const bundled_files[IMAGES_JPEG_SAMPLES] = {
        "examples/graphics/jpeg_baseline.jpg",
        "examples/graphics/jpeg_progressive.jpeg",
        "examples/graphics/jpeg_grayscale.jpg",
    };

    *demo = (images_jpeg_demo){0};
    const bool use_external = external != NULL && external->loaded && external->image != NULL &&
        strcmp(external->format_name, "JPEG") == 0;
    demo->bundled = !use_external;
    demo->sample_count = demo->bundled ? IMAGES_JPEG_SAMPLES : 1U;
    snprintf(demo->format_label, sizeof(demo->format_label), "%s",
        use_external ? external->format_name : "JPEG");

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (use_external) {
        images_jpeg_sample *sample = &demo->samples[0];
        status = sulfur_image_get_info(external->image, &sample->info);
        if (status == SULFUR_STATUS_SUCCESS) {
            sample->has_jpeg_info = sulfur_image_get_jpeg_info(external->image, &sample->jpeg) ==
                SULFUR_STATUS_SUCCESS;
            status = sulfur_graphics_texture_create_from_image(graphics, external->image,
                &sample->texture);
        }
    } else {
        for (size_t i = 0U; i < IMAGES_JPEG_SAMPLES && status == SULFUR_STATUS_SUCCESS; ++i) {
            char resolved[4096];
            images_resolve_bundled_asset(bundled_files[i], resolved, sizeof(resolved));
            sulfur_image *image = NULL;
            status = sulfur_image_load_file(resolved, NULL, &image);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_image_get_jpeg_info(image, &demo->samples[i].jpeg);
                demo->samples[i].has_jpeg_info = status == SULFUR_STATUS_SUCCESS;
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_image_get_info(image, &demo->samples[i].info);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_texture_create_from_image(graphics, image,
                    &demo->samples[i].texture);
            }
            sulfur_image_destroy(image);
        }
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        status = images_create_unit_quad(graphics, &demo->quad);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = create_textured_cube(graphics, &demo->cube);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (demo->bundled) {
            snprintf(demo->subtitle, sizeof(demo->subtitle),
                "Format: JPEG · baseline (%u×%u), progressive (%u scans), grayscale (%uch)",
                demo->samples[0].info.width, demo->samples[0].info.height,
                demo->samples[1].jpeg.scans, demo->samples[2].jpeg.component_count);
        } else if (demo->samples[0].has_jpeg_info) {
            const sulfur_image_jpeg_info *j = &demo->samples[0].jpeg;
            snprintf(demo->subtitle, sizeof(demo->subtitle),
                "Format: JPEG · %s · %u × %u px · %s · %u scan%s · %u ch",
                external->display_name, demo->samples[0].info.width, demo->samples[0].info.height,
                j->progressive ? "progressive" : "baseline",
                j->scans, j->scans == 1U ? "" : "s", j->component_count);
        } else {
            snprintf(demo->subtitle, sizeof(demo->subtitle),
                "Format: %s · %s · %u × %u px",
                demo->format_label, external->display_name,
                demo->samples[0].info.width, demo->samples[0].info.height);
        }
        demo->active = true;
    } else {
        (void)images_jpeg_destroy(demo);
    }
    return status;
}

sulfur_status images_jpeg_destroy(images_jpeg_demo *demo)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < IMAGES_JPEG_SAMPLES; ++i) {
        if (demo->samples[i].texture != NULL) {
            const sulfur_status end = sulfur_graphics_texture_destroy(demo->samples[i].texture);
            demo->samples[i].texture = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    if (demo->cube != NULL) {
        const sulfur_status end = sulfur_graphics_geometry_destroy(demo->cube);
        demo->cube = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (demo->quad != NULL) {
        const sulfur_status end = sulfur_graphics_geometry_destroy(demo->quad);
        demo->quad = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    demo->active = false;
    return status;
}

static sulfur_status draw_jpeg_spatial(sulfur_graphics_target *target, const images_jpeg_demo *demo,
    const images_jpeg_sample *sample, sulfur_graphics_filter filter, bool lit,
    sulfur_mat4f viewport, float aspect, float angle)
{
    sulfur_mat4f perspective;
    sulfur_status status = sulfur_transform_perspective_f32(.72f, aspect, .1f, 20.f, &perspective);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_mat4f model = sulfur_transform_compose_f32(
        sulfur_transform_rotate_y_f32(angle), sulfur_transform_rotate_x_f32(-.36f));
    const sulfur_mat4f camera = sulfur_transform_translation_f32((sulfur_vec3f){0.f, 0.f, -5.4f});
    const sulfur_mat4f projection = sulfur_transform_compose_f32(viewport, perspective);
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    if (!lit) {
        return sulfur_graphics_draw_spatial_textured(target, demo->cube, sample->texture, NULL,
            filter, white_color, model, camera, projection, depth);
    }
    sulfur_graphics_material material;
    status = sulfur_graphics_material_init(&material, SULFUR_GRAPHICS_SHADING_TRADITIONAL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    material.diffuse_map = (sulfur_graphics_material_map){sample->texture, filter};
    const sulfur_graphics_light lights[] = {
        {
            .type = SULFUR_GRAPHICS_LIGHT_AMBIENT,
            .enabled = true,
            .color = {1.f, 1.f, 1.f},
            .intensity = .45f,
        },
        {
            .type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
            .enabled = true,
            .color = {1.f, .96f, .87f},
            .direction = {-.38f, -.5f, -1.f},
            .intensity = .78f,
        },
    };
    return sulfur_graphics_draw_spatial_material_lights(target, demo->cube, &material, lights,
        sizeof(lights) / sizeof(lights[0]), model, camera, projection, depth);
}

sulfur_status images_jpeg_draw(sulfur_graphics_target *target, const images_jpeg_demo *demo,
    const images_view_state *view)
{
    static const struct {
        const char *label;
        size_t sample;
    } cards[9] = {
        {"Natural size", 0U},
        {"Nearest-neighbor scaling", 1U},
        {"Linear scaling", 1U},
        {"Rotation", 0U},
        {"Grayscale & tint", 2U},
        {"43% opacity", 0U},
        {"Texture subregion", 0U},
        {"Rotating spatial texture", 1U},
        {"Diffuse material texture", 0U},
    };
    static const char *const sample_names[IMAGES_JPEG_SAMPLES] = {
        "baseline", "progressive", "grayscale",
    };

    const float top = (float)IMAGES_HEADER_HEIGHT;
    const float avail_w = view->width - 40.f;
    const float avail_h = view->height - top - 16.f;
    const float gap_x = 12.f;
    const float gap_y = 10.f;
    const float card_w = (avail_w - 2.f * gap_x) / 3.f;
    const float card_h = (avail_h - 2.f * gap_y) / 3.f;
    const float inner_w = card_w - 20.f;
    const float inner_h = card_h - 42.f;

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < 9U && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float x = 20.f + (float)(i % 3U) * (card_w + gap_x);
        const float y = top + (float)(i / 3U) * (card_h + gap_y);
        const float inner_x = x + 10.f;
        const float inner_y = y + 32.f;
        const float cx = inner_x + inner_w * .5f;
        const float cy = inner_y + inner_h * .5f;
        const size_t sample_idx = demo->bundled ? cards[i].sample : 0U;
        const images_jpeg_sample *sample = &demo->samples[sample_idx];

        char label[80];
        if (demo->bundled) {
            snprintf(label, sizeof(label), "%s · %s", cards[i].label, sample_names[sample_idx]);
        } else {
            snprintf(label, sizeof(label), "%s", cards[i].label);
        }
        status = images_draw_card_frame(target, x, y, card_w, card_h, label);
        if (status == SULFUR_STATUS_SUCCESS && i == 5U) {
            status = sulfur_graphics_fill_rect(target, inner_x, inner_y, inner_w * .5f, inner_h,
                (sulfur_graphics_color){.71f, .82f, .91f, 1.f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_clip(target, inner_x, inner_y, inner_w, inner_h);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }

        if (i == 4U) {
            const float slot_w = (inner_w - 8.f) * .5f;
            const float fit = fminf(slot_w / (float)sample->info.width,
                inner_h / (float)sample->info.height) * view->zoom_scale;
            const float w = fit * (float)sample->info.width;
            const float h = fit * (float)sample->info.height;
            status = images_draw_planar_quad(target, demo->quad, sample->texture,
                inner_x + slot_w * .5f, cy, w, h, 0.f, NULL, view->filter, white_color);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = images_draw_planar_quad(target, demo->quad, sample->texture,
                    inner_x + inner_w - slot_w * .5f, cy, w, h, 0.f, NULL, view->filter,
                    (sulfur_graphics_color){.72f, .95f, .40f, 1.f});
            }
        } else if (i < 7U) {
            const sulfur_graphics_image_region region = {
                .x = sample->info.width / 4U,
                .y = sample->info.height / 4U,
                .width = (sample->info.width + 1U) / 2U,
                .height = (sample->info.height + 1U) / 2U,
            };
            const float source_w = (float)(i == 6U ? region.width : sample->info.width);
            const float source_h = (float)(i == 6U ? region.height : sample->info.height);
            const float fit = fminf(inner_w / source_w, inner_h / source_h);
            const float scale = (i == 0U ? 1.f : i == 3U ? .72f * fit : fit) * view->zoom_scale;
            const sulfur_graphics_filter filter = i == 1U ? SULFUR_GRAPHICS_FILTER_NEAREST :
                i == 2U ? SULFUR_GRAPHICS_FILTER_LINEAR : view->filter;
            const sulfur_graphics_color tint = i == 5U ?
                (sulfur_graphics_color){1.f, 1.f, 1.f, .43f} : white_color;
            status = images_draw_planar_quad(target, demo->quad, sample->texture,
                cx, cy, scale * source_w, scale * source_h, i == 3U ? -.32f : 0.f,
                i == 6U ? &region : NULL, filter, tint);
        } else {
            const sulfur_mat4f viewport = {{
                inner_w / view->width, 0.f, 0.f, 2.f * cx / view->width - 1.f,
                0.f, inner_h / view->height, 0.f, 2.f * cy / view->height - 1.f,
                0.f, 0.f, 1.f, 0.f,
                0.f, 0.f, 0.f, 1.f,
            }};
            status = draw_jpeg_spatial(target, demo, sample, view->filter, i == 8U,
                viewport, inner_w / inner_h, i == 7U ? view->angle : -.56f);
        }

        const sulfur_status reset = sulfur_graphics_set_clip(target, 0.f, 0.f, view->width, view->height);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = reset;
        }
    }
    return status;
}

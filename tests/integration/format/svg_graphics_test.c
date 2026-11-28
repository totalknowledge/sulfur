#include <sulfur/graphics_svg.h>

#include <stdio.h>

static bool unavailable(sulfur_status status)
{
    return status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
           status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
           status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION;
}

int main(void)
{
    const char *markup =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'>"
        "<circle cx='32' cy='32' r='24' fill='#4488ff' fill-opacity='0.7'/>"
        "</svg>";
    sulfur_svg *svg = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_texture *texture = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_sprite_geometry *sprite = NULL;
    const char *stage = "load";
    sulfur_status status = sulfur_svg_load_string(markup, &svg);
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "graphics context";
        status = sulfur_graphics_context_create(&graphics);
    }
    if (unavailable(status)) {
        puts("SKIP: no Vulkan graphics device is available");
        sulfur_svg_destroy(svg);
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "offscreen target";
        status = sulfur_graphics_offscreen_target_create(graphics, 64U, 64U,
                                                          &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "texture create";
        status = sulfur_graphics_texture_create_from_svg(graphics, svg,
            64U, 64U, &texture);
    }
    const float positions[] = {0.0f, 0.0f, 64.0f, 0.0f, 64.0f, 64.0f, 0.0f, 64.0f};
    const float texcoords[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    sulfur_graphics_geometry_desc quad_desc = {
        .positions = positions, .position_components = 2U,
        .vertex_count = 4U, .texcoords = texcoords,
        .indices = indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "geometry create";
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "begin";
        status = sulfur_graphics_begin(target, 64U, 64U, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "clear";
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.2f, 0.1f, 0.3f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "orthographic";
        status = sulfur_graphics_set_orthographic(target, 0.0f, 64.0f, 0.0f, 64.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "draw textured";
        status = sulfur_graphics_draw_textured(target, quad, texture, NULL,
            SULFUR_GRAPHICS_FILTER_LINEAR,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "end";
        status = sulfur_graphics_end(target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "wait";
        status = sulfur_graphics_target_wait(target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "texture update";
        status = sulfur_graphics_texture_update_from_svg(texture,
            (sulfur_graphics_image_region){.width = 64U, .height = 64U}, svg);
    }
    sulfur_graphics_sprite_settings settings = {
        .alpha_threshold = 100U, .max_error = 0.5f,
        .max_vertices = 256U, .edge_padding = 0.0f,
    };
    uint32_t required_vertices = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "sprite create";
        status = sulfur_graphics_sprite_geometry_create_from_svg(graphics,
            svg, 64U, 64U, &settings, &required_vertices, &sprite);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "sprite mesh";
        sulfur_graphics_sprite_mesh_view mesh = {0};
        status = sulfur_graphics_sprite_geometry_get_mesh(sprite, &mesh);
        if (status == SULFUR_STATUS_SUCCESS && mesh.vertex_count == 0U) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "sprite update";
        bool regenerated = true;
        status = sulfur_graphics_sprite_geometry_update_from_svg(sprite,
            svg, 64U, 64U, &settings, &required_vertices, &regenerated);
        if (status == SULFUR_STATUS_SUCCESS && regenerated) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_graphics_target_destroy(target);
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (sprite != NULL) {
        sulfur_status end = sulfur_graphics_sprite_geometry_destroy(sprite);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (texture != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_svg_destroy(svg);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "SVG Graphics integration failed at %s: %d\n", stage, status);
        return 1;
    }
    return 0;
}

#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/geometry_gallery.h"

#include <math.h>
#include <string.h>

static sulfur_mesh_attribute make_attr(const void *data, size_t bytes, uint32_t count)
{
    return (sulfur_mesh_attribute){.data = data, .byte_count = bytes, .count = count};
}

static sulfur_mesh_material make_mesh_color(sulfur_vec3f color)
{
    const sulfur_mesh_map absent = sulfur_mesh_map_default();
    return (sulfur_mesh_material){
        .diffuse = color,
        .ambient = {.3f, .3f, .3f},
        .shading = SULFUR_MESH_SHADING_DIFFUSE,
        .opacity = 1.f,
        .diffuse_map = absent,
        .opacity_map = absent,
        .bump_map = absent,
    };
}

static sulfur_status build_non_indexed_prism(sulfur_graphics_context *graphics,
    sulfur_graphics_geometry **non_indexed, sulfur_graphics_mesh **indexed)
{
    static const sulfur_vec3f verts[5] = {
        {0.f, .88f, 0.f},
        {-.82f, -.58f, .68f},
        {.82f, -.58f, .68f},
        {.82f, -.58f, -.68f},
        {-.82f, -.58f, -.68f},
    };
    static const uint32_t side_tris[12] = {
        0U, 1U, 2U,
        0U, 2U, 3U,
        0U, 3U, 4U,
        0U, 4U, 1U,
    };
    float raw_positions[12][3];
    float raw_normals[12][3];
    for (uint32_t f = 0U; f < 4U; ++f) {
        const sulfur_vec3f corners[3] = {
            verts[side_tris[3U * f]],
            verts[side_tris[3U * f + 1U]],
            verts[side_tris[3U * f + 2U]],
        };
        sulfur_vec3f normal;
        const sulfur_status ns = sulfur_face_normal_f32(corners, 3U, &normal);
        if (ns != SULFUR_STATUS_SUCCESS) {
            return ns;
        }
        for (uint32_t k = 0U; k < 3U; ++k) {
            const uint32_t idx = 3U * f + k;
            raw_positions[idx][0] = corners[k].x;
            raw_positions[idx][1] = corners[k].y;
            raw_positions[idx][2] = corners[k].z;
            raw_normals[idx][0] = normal.x;
            raw_normals[idx][1] = normal.y;
            raw_normals[idx][2] = normal.z;
        }
    }
    const sulfur_graphics_geometry_description non_idx_desc = {
        .positions = raw_positions[0],
        .normals = raw_normals[0],
        .position_components = 3U,
        .vertex_count = 12U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    sulfur_status status = sulfur_graphics_geometry_create(graphics, &non_idx_desc, non_indexed);
    if (status != SULFUR_STATUS_SUCCESS || indexed == NULL) {
        return status;
    }

    const sulfur_mesh_batch batch = {
        .positions = make_attr(verts, sizeof(verts), 5U),
        .vertices = side_tris,
        .corner_count = 12U,
        .topology = SULFUR_MESH_INPUT_TRIANGLES,
        .material = 0U,
        .group = "IndexedPyramid",
    };
    const sulfur_mesh_build_options opts = {
        .normals = SULFUR_MESH_NORMAL_RECALCULATE_FLAT,
        .crease_radians = 0.2,
    };
    const sulfur_mesh_material mat = make_mesh_color((sulfur_vec3f){.95f, .72f, .34f});
    sulfur_mesh *built = NULL;
    status = sulfur_mesh_build(&batch, &opts, &mat, 1U, NULL, 0U, &built);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_mesh_create(graphics, sulfur_mesh_view(built), indexed);
    }
    sulfur_mesh_destroy(built);
    return status;
}

sulfur_status geom_primitives_prepare(sulfur_graphics_context *graphics, geom_primitives_demo *demo)
{
    *demo = (geom_primitives_demo){.roughness = .34f};
    sulfur_primitive_mesh *mesh = NULL;
    sulfur_status status = sulfur_primitive_ellipsoid((sulfur_vec3f){1.05f, .65f, .82f},
        40U, 20U, NULL, &mesh);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = geom_upload_primitive_view(graphics, &mesh->geometry, &demo->extra_primitives[0]);
    }
    sulfur_primitive_mesh_destroy(mesh);
    mesh = NULL;

    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_primitive_cylinder(.62f, 1.35f, 36U, 2U,
            SULFUR_REVOLVED_ALL_SURFACES, NULL, &mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = geom_upload_primitive_view(graphics, &mesh->geometry,
                &demo->extra_primitives[1]);
        }
        sulfur_primitive_mesh_destroy(mesh);
        mesh = NULL;
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_primitive_cone(.78f, 1.45f, 36U, 2U,
            SULFUR_REVOLVED_SIDE | SULFUR_REVOLVED_BOTTOM, NULL, &mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = geom_upload_primitive_view(graphics, &mesh->geometry,
                &demo->extra_primitives[2]);
        }
        sulfur_primitive_mesh_destroy(mesh);
        mesh = NULL;
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_primitive_frustum_description frustum = {
            .bottom_radius = .82f,
            .top_radius = .38f,
            .height = 1.35f,
            .radial_segments = 32U,
            .vertical_segments = 2U,
            .surfaces = SULFUR_REVOLVED_ALL_SURFACES,
        };
        status = sulfur_primitive_frustum(&frustum, NULL, &mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = geom_upload_primitive_view(graphics, &mesh->geometry,
                &demo->extra_primitives[3]);
        }
        sulfur_primitive_mesh_destroy(mesh);
        mesh = NULL;
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_primitive_plane_description plane = {
            .width = 1.55f,
            .height = 1.20f,
            .x_segments = 4U,
            .y_segments = 3U,
            .normal = {0.f, .35f, .94f},
            .up = {0.f, 1.f, 0.f},
            .double_sided = true,
        };
        status = sulfur_primitive_plane(&plane, NULL, &mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = geom_upload_primitive_view(graphics, &mesh->geometry,
                &demo->extra_primitives[4]);
        }
        sulfur_primitive_mesh_destroy(mesh);
        mesh = NULL;
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_primitive_disk_description ring_disk = {
            .inner_radius = .34f,
            .outer_radius = .94f,
            .radial_segments = 3U,
            .angular_segments = 40U,
            .start_angle = 0.0,
            .end_angle = 1.75 * SULFUR_MATH_PI_F64,
        };
        status = sulfur_primitive_disk(&ring_disk, NULL, &mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = geom_upload_primitive_view(graphics, &mesh->geometry,
                &demo->extra_primitives[5]);
        }
        sulfur_primitive_mesh_destroy(mesh);
        mesh = NULL;
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_primitive_capsule(.46f, .76f, 32U, 10U, NULL, &mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = geom_upload_primitive_view(graphics, &mesh->geometry,
                &demo->extra_primitives[6]);
        }
        sulfur_primitive_mesh_destroy(mesh);
        mesh = NULL;
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        float samples[7 * 7];
        for (uint32_t r = 0U; r < 7U; ++r) {
            for (uint32_t c = 0U; c < 7U; ++c) {
                const float dx = (float)c - 3.f;
                const float dz = (float)r - 3.f;
                samples[r * 7U + c] = cosf(.75f * sqrtf(dx * dx + dz * dz));
            }
        }
        const sulfur_primitive_elevation_description grid = {
            .samples = samples,
            .sample_count = 49U,
            .columns = 7U,
            .rows = 7U,
            .spacing_x = .28f,
            .spacing_z = .28f,
            .height_scale = .46f,
            .diagonal = SULFUR_ELEVATION_DIAGONAL_ALTERNATING,
            .flat_normals = false,
        };
        status = sulfur_primitive_elevation_grid(&grid, NULL, &mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = geom_upload_primitive_view(graphics, &mesh->geometry,
                &demo->extra_primitives[7]);
        }
        sulfur_primitive_mesh_destroy(mesh);
        mesh = NULL;
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        status = build_non_indexed_prism(graphics, &demo->non_indexed_prism, &demo->indexed_prism);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        demo->active = true;
    } else {
        (void)geom_primitives_destroy(demo);
    }
    return status;
}

sulfur_status geom_primitives_destroy(geom_primitives_demo *demo)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < 9U; ++i) {
        if (demo->extra_primitives[i] != NULL) {
            const sulfur_status end = sulfur_graphics_geometry_destroy(demo->extra_primitives[i]);
            demo->extra_primitives[i] = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    if (demo->non_indexed_prism != NULL) {
        const sulfur_status end = sulfur_graphics_geometry_destroy(demo->non_indexed_prism);
        demo->non_indexed_prism = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (demo->indexed_prism != NULL) {
        const sulfur_status end = sulfur_graphics_mesh_destroy(demo->indexed_prism);
        demo->indexed_prism = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    demo->active = false;
    return status;
}

sulfur_status geom_primitives_draw(sulfur_graphics_target *target, const geom_shared *shared,
    const geom_primitives_demo *demo, float width, float height, float yaw, float pitch, float time)
{
    static const char *const titles[GEOM_PRIMITIVE_SLOTS] = {
        "Box (6 sections)",
        "Sphere (48 × 24)",
        "Ellipsoid (analytic)",
        "Cylinder (capped)",
        "Cone (side + base)",
        "Frustum (tapered)",
        "Plane (double-sided)",
        "Disk / annulus sector",
        "Torus (revolved ring)",
        "Capsule (hemispheres)",
        "Elevation grid (7 × 7)",
        "Non-indexed vs indexed",
    };
    static const sulfur_vec3f palette[GEOM_PRIMITIVE_SLOTS] = {
        {.46f, .78f, .96f}, {.95f, .64f, .38f}, {.62f, .88f, .58f}, {.88f, .52f, .72f},
        {.96f, .82f, .42f}, {.52f, .74f, .94f}, {.48f, .88f, .80f}, {.94f, .58f, .48f},
        {.76f, .64f, .96f}, {.58f, .86f, .66f}, {.88f, .76f, .54f}, {.92f, .68f, .42f},
    };

    sulfur_graphics_geometry *const meshes[11] = {
        shared->shapes[2],
        shared->shapes[0],
        demo->extra_primitives[0],
        demo->extra_primitives[1],
        demo->extra_primitives[2],
        demo->extra_primitives[3],
        demo->extra_primitives[4],
        demo->extra_primitives[5],
        shared->shapes[1],
        demo->extra_primitives[6],
        demo->extra_primitives[7],
    };

    const sulfur_graphics_light lights[] = {
        {
            .type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
            .enabled = true,
            .color = {1.f, .95f, .88f},
            .direction = {-.55f, -.68f, -1.f},
            .intensity = 2.1f,
        },
        {
            .type = SULFUR_GRAPHICS_LIGHT_AMBIENT,
            .enabled = true,
            .color = {.68f, .78f, 1.f},
            .intensity = .38f,
        },
        {
            .type = SULFUR_GRAPHICS_LIGHT_POINT,
            .enabled = true,
            .color = {.42f, .76f, 1.f},
            .position = {1.6f, 1.1f, 2.2f},
            .intensity = 2.8f,
        },
    };
    const sulfur_graphics_lighting lighting = {
        .lights = lights,
        .light_count = sizeof(lights) / sizeof(lights[0]),
        .tone_map = SULFUR_GRAPHICS_TONE_MAP_ACES,
    };

    const float top = (float)GEOM_HEADER_HEIGHT;
    const float margin = 18.f;
    const float gap = 10.f;
    const float card_w = (width - 2.f * margin - 3.f * gap) / 4.f;
    const float card_h = (height - top - 16.f - 2.f * gap) / 3.f;
    const sulfur_mat4f view = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){0.f, -.05f, -3.55f}),
        sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(.36f + pitch),
            sulfur_transform_rotate_y_f32(yaw)));

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < GEOM_PRIMITIVE_SLOTS && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float x = margin + (float)(i % 4U) * (card_w + gap);
        const float y = top + (float)(i / 4U) * (card_h + gap);
        const float inner_y = y + 26.f;
        const float inner_h = card_h - 32.f;

        status = geom_draw_card_box(target, x, y, card_w, card_h, titles[i], NULL);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        sulfur_mat4f persp;
        status = sulfur_transform_perspective_f32(.62f, card_w / inner_h, .1f, 20.f, &persp);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        const sulfur_mat4f proj = sulfur_transform_compose_f32(
            geom_viewport_matrix(x, inner_y, card_w, inner_h, width, height), persp);
        const sulfur_mat4f spin = sulfur_transform_compose_f32(
            sulfur_transform_rotate_y_f32(.45f * time + .25f * (float)i),
            sulfur_transform_rotate_x_f32(i == 7U ? .65f : .18f));
        const sulfur_graphics_depth_state depth = {
            .test = true,
            .write = true,
            .cull = (i == 6U || i == 7U) ? SULFUR_GRAPHICS_CULL_NONE : SULFUR_GRAPHICS_CULL_BACK,
        };

        sulfur_graphics_lit_material mat;
        (void)sulfur_graphics_lit_material_init(&mat, demo->shading_mode == 1U ?
            SULFUR_GRAPHICS_SHADING_TRADITIONAL : SULFUR_GRAPHICS_SHADING_PBR);
        mat.surface.diffuse = palette[i];
        mat.surface.double_sided = (i == 6U || i == 7U);
        mat.roughness = demo->roughness;
        mat.metallic = (i % 3U == 0U) ? .45f : .08f;
        mat.surface.properties.traditional.specular = (sulfur_vec3f){.85f, .88f, .92f};
        mat.surface.properties.traditional.shininess = .72f;

        status = sulfur_graphics_set_clip(target, x + 4.f, inner_y, card_w - 8.f, inner_h);
        if (status == SULFUR_STATUS_SUCCESS) {
            if (i < 11U) {
                if (demo->shading_mode == 2U) {
                    status = sulfur_graphics_draw_spatial_normals(target, meshes[i],
                        spin, view, proj, depth);
                } else {
                    status = sulfur_graphics_draw_spatial_lit(target, meshes[i],
                        &mat, &lighting, spin, view, proj, depth);
                }
            } else {
                const sulfur_mat4f left_m = sulfur_transform_compose_f32(
                    sulfur_transform_translation_f32((sulfur_vec3f){-.66f, 0.f, 0.f}),
                    sulfur_transform_compose_f32(spin, sulfur_transform_scale_uniform_f32(.68f)));
                const sulfur_mat4f right_m = sulfur_transform_compose_f32(
                    sulfur_transform_translation_f32((sulfur_vec3f){.66f, 0.f, 0.f}),
                    sulfur_transform_compose_f32(spin, sulfur_transform_scale_uniform_f32(.68f)));
                if (demo->shading_mode == 2U) {
                    status = sulfur_graphics_draw_spatial_normals(target, demo->non_indexed_prism,
                        left_m, view, proj, depth);
                } else {
                    status = sulfur_graphics_draw_spatial_lit(target, demo->non_indexed_prism,
                        &mat, &lighting, left_m, view, proj, depth);
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    const sulfur_graphics_mesh_draw mdraw = {
                        .model = right_m,
                        .view = view,
                        .projection = proj,
                        .depth = depth,
                        .lighting = &lighting,
                    };
                    status = sulfur_graphics_draw_mesh(target, demo->indexed_prism, &mdraw);
                }
            }
        }
        const sulfur_status reset = sulfur_graphics_set_clip(target, 0.f, 0.f, width, height);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = reset;
        }
    }
    return status;
}

static sulfur_status construct_shared_model(unsigned model, sulfur_graphics_context *context,
    const sulfur_mesh_image *texture, sulfur_graphics_mesh *image_owner, sulfur_graphics_mesh **out)
{
    sulfur_mesh_material materials[] = {
        make_mesh_color((sulfur_vec3f){.25f, .8f, .95f}),
        make_mesh_color((sulfur_vec3f){1.f, .54f, .20f}),
    };
    if (model != 0U) {
        materials[0].diffuse = (sulfur_vec3f){.85f, .91f, 1.f};
        materials[0].diffuse_map.image = 0U;
        materials[0].diffuse_map.scale = (sulfur_vec2f){2.f, 2.f};
    }
    sulfur_mesh *mesh = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (model == 0U) {
        static const sulfur_vec3f positions[] = {
            {-1.f, -.8f, 0.f}, {1.f, -.8f, 0.f}, {1.f, .8f, 0.f},
            {0.f, .05f, 0.f}, {-1.f, .8f, 0.f},
        };
        static const sulfur_vec2f coordinates[] = {
            {0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}, {.5f, .6f}, {0.f, 1.f}, {.65f, .6f},
        };
        static const uint32_t sizes[] = {5U};
        static const uint32_t uv[] = {0U, 1U, 2U, 5U, 4U};
        static const sulfur_mesh_vertex_source sources[] = {
            {0U, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0U},
            {1U, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0U},
            {2U, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0U},
            {3U, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0U},
            {4U, UINT32_MAX, UINT32_MAX, UINT32_MAX, 0U},
        };
        sulfur_mesh_batch batch = {
            .positions = make_attr(positions, sizeof(positions), 5U),
            .texcoords = make_attr(coordinates, sizeof(coordinates), 6U),
            .corner_count = 5U,
            .polygon_sizes = sizes,
            .polygon_count = 1U,
            .topology = SULFUR_MESH_INPUT_POLYGONS,
            .material = 0U,
            .group = "Concave",
            .position_sources = sources,
            .position_source_count = 5U,
        };
        batch.texcoords.rate = SULFUR_MESH_ATTRIBUTE_CORNER;
        batch.texcoords.indices = uv;
        batch.texcoords.index_count = 5U;
        const sulfur_mesh_build_options options = {.normals = SULFUR_MESH_NORMAL_MISSING_FLAT};
        sulfur_mesh_builder *builder = NULL;
        status = sulfur_mesh_builder_create(&options, materials, 2U, texture, 1U, &builder);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_builder_append(builder, &batch);
        }
        batch.polygon_sizes = NULL;
        batch.polygon_count = 0U;
        batch.topology = SULFUR_MESH_INPUT_LINE_LOOP;
        batch.material = 1U;
        batch.group = "Outline";
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_builder_append(builder, &batch);
        }
        batch.topology = SULFUR_MESH_INPUT_POINTS;
        batch.group = "Vertices";
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_builder_append(builder, &batch);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_builder_finish(builder, &mesh);
        }
        sulfur_mesh_builder_destroy(builder);
    } else {
        static const sulfur_vec3f positions[] = {
            {-1.f, -.8f, 0.f}, {1.f, -.8f, 0.f}, {1.f, .8f, 0.f},
            {-1.f, .8f, 0.f}, {0.f, -.7f, 1.f}, {0.f, .8f, 1.f},
        };
        static const sulfur_vec2f uv[] = {
            {0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}, {0.f, 1.f}, {.5f, 0.f}, {.6f, 1.f},
        };
        static const uint32_t indices[] = {0U, 4U, 5U, 0U, 5U, 3U, 4U, 1U, 2U, 4U, 2U, 5U};
        static const uint32_t uv_indices[] = {0U, 1U, 2U, 0U, 2U, 3U, 4U, 1U, 2U, 4U, 2U, 5U};
        sulfur_mesh_batch batch = {
            .positions = make_attr(positions, sizeof(positions), 6U),
            .texcoords = make_attr(uv, sizeof(uv), 6U),
            .vertices = indices,
            .corner_count = 12U,
            .material = 0U,
            .group = "Fold",
        };
        batch.texcoords.rate = SULFUR_MESH_ATTRIBUTE_CORNER;
        batch.texcoords.indices = uv_indices;
        batch.texcoords.index_count = 12U;
        const sulfur_mesh_build_options options = {
            .normals = model == 1U ? SULFUR_MESH_NORMAL_RECALCULATE_FLAT :
                SULFUR_MESH_NORMAL_RECALCULATE_SMOOTH,
            .crease_radians = model == 1U ? 0.3 : 1.8,
        };
        status = sulfur_mesh_build(&batch, &options, materials, 2U, texture, 1U, &mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_transform(mesh, sulfur_transform_rotate_x_f32(.3f));
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
        status = image_owner != NULL ?
            sulfur_graphics_mesh_create_with_shared_images(image_owner, asset, out) :
            sulfur_graphics_mesh_create(context, asset, out);
    }
    sulfur_mesh_destroy(mesh);
    return status;
}

sulfur_status geom_construction_prepare(sulfur_graphics_context *graphics,
    geom_construction_demo *demo)
{
    *demo = (geom_construction_demo){.key_intensity = 1.2f};
    static const unsigned char pattern[] =
        "P6\n2 2\n255\n\x13\xbc\xfd\xfd\x99\x1f\xfd\x99\x1f\x26\x4d\x9f";
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_image_decode_memory(pattern, sizeof(pattern) - 1U,
        2U, 4U, &image);
    const sulfur_mesh_image texture = {.image = image};
    for (unsigned i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = construct_shared_model(i, graphics, &texture,
            i != 0U ? demo->meshes[0] : NULL, &demo->meshes[i]);
    }
    sulfur_image_destroy(image);

    if (status == SULFUR_STATUS_SUCCESS) {
        static const char obj[] =
            "o Imported\n"
            "v -.9 -.8 0 1 .75 .3\n"
            "v .9 -.8 0 .3 .7 1\n"
            "v .6 .8 0 .9 .3 .4\n"
            "v -.7 .5 0 .6 1 .3\n"
            "f 1 2 3 4\n";
        sulfur_obj *imported = NULL;
        status = sulfur_obj_load_string(obj, "imported.obj", NULL, NULL, &imported);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_mesh_create(graphics, sulfur_obj_get_mesh(imported),
                &demo->meshes[3]);
        }
        sulfur_obj_destroy(imported);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_primitive_mesh *primitive = NULL;
        const sulfur_primitive_options options = {
            .vertex_colors = true,
            .color = {.9f, .4f, .25f, 1.f},
        };
        status = sulfur_primitive_torus(.66f, .26f, 48U, 24U, &options, &primitive);
        sulfur_mesh_section section;
        sulfur_mesh_asset asset;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_asset_from_primitive(primitive, &section, 1U, &asset);
        }
        const sulfur_mesh_material material = make_mesh_color((sulfur_vec3f){1.f, 1.f, 1.f});
        if (status == SULFUR_STATUS_SUCCESS) {
            section.material = 0U;
            asset.materials = &material;
            asset.material_count = 1U;
            status = sulfur_graphics_mesh_create(graphics, &asset, &demo->meshes[4]);
        }
        sulfur_primitive_mesh_destroy(primitive);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        status = build_non_indexed_prism(graphics, &demo->non_indexed_fan, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        demo->active = true;
    } else {
        (void)geom_construction_destroy(demo);
    }
    return status;
}

sulfur_status geom_construction_destroy(geom_construction_demo *demo)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = GEOM_CONSTRUCTION_MODELS; i != 0U; --i) {
        if (demo->meshes[i - 1U] != NULL) {
            const sulfur_status end = sulfur_graphics_mesh_destroy(demo->meshes[i - 1U]);
            demo->meshes[i - 1U] = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    if (demo->non_indexed_fan != NULL) {
        const sulfur_status end = sulfur_graphics_geometry_destroy(demo->non_indexed_fan);
        demo->non_indexed_fan = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    demo->active = false;
    return status;
}

sulfur_status geom_construction_draw(sulfur_graphics_target *target,
    const geom_construction_demo *demo, float width, float height, float yaw, float time)
{
    static const char *const names[6] = {
        "Concave / mixed topology",
        "Flat / split normals (shared image)",
        "Smooth / UV seams (shared image)",
        "Imported OBJ (vertex colors)",
        "Procedural torus (mesh asset)",
        "Non-indexed triangle stream",
    };

    const sulfur_graphics_light lights[] = {
        {
            .type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
            .intensity = demo->key_intensity,
            .direction = {-.8f, -.2f, -1.f},
            .color = {1.f, .91f, .8f},
            .enabled = true,
        },
        {
            .type = SULFUR_GRAPHICS_LIGHT_AMBIENT,
            .intensity = .4f,
            .color = {.7f, .8f, 1.f},
            .enabled = true,
        },
    };

    const float top = (float)GEOM_HEADER_HEIGHT;
    const float margin = 18.f;
    const float gap = 12.f;
    const float card_w = (width - 2.f * margin - 2.f * gap) / 3.f;
    const float card_h = (height - top - 16.f - gap) / 2.f;
    const sulfur_mat4f cam = sulfur_transform_translation_f32((sulfur_vec3f){0.f, 0.f, -3.7f});
    const float angle = .36f + time * .48f + yaw;

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < 6U && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float x = margin + (float)(i % 3U) * (card_w + gap);
        const float y = top + (float)(i / 3U) * (card_h + gap);
        const float inner_y = y + 28.f;
        const float inner_h = card_h - 36.f;

        status = geom_draw_card_box(target, x, y, card_w, card_h, names[i], NULL);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        sulfur_mat4f persp;
        status = sulfur_transform_perspective_f32(.60f, card_w / inner_h, .1f, 18.f, &persp);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        const sulfur_mat4f proj = sulfur_transform_compose_f32(
            geom_viewport_matrix(x, inner_y, card_w, inner_h, width, height), persp);
        const sulfur_mat4f model = sulfur_transform_rotate_y_f32(i == 0U ? .15f + yaw : angle);

        status = sulfur_graphics_set_clip(target, x + 4.f, inner_y, card_w - 8.f, inner_h);
        if (status == SULFUR_STATUS_SUCCESS) {
            if (i < GEOM_CONSTRUCTION_MODELS) {
                const sulfur_graphics_mesh_draw draw = {
                    .model = model,
                    .view = cam,
                    .projection = proj,
                    .depth = {.test = true, .write = true},
                    .lights = lights,
                    .light_count = 2U,
                    .unlit = demo->unlit,
                    .disabled_maps = demo->disable_color_maps ? SULFUR_GRAPHICS_MESH_MAP_COLORS : 0U,
                };
                status = sulfur_graphics_draw_mesh(target, demo->meshes[i], &draw);
            } else {
                sulfur_graphics_material mat;
                (void)sulfur_graphics_material_init(&mat, demo->unlit ?
                    SULFUR_GRAPHICS_SHADING_UNLIT : SULFUR_GRAPHICS_SHADING_TRADITIONAL);
                mat.diffuse = (sulfur_vec3f){.52f, .86f, .64f};
                mat.properties.traditional.specular = (sulfur_vec3f){.8f, .9f, .85f};
                mat.properties.traditional.shininess = .55f;
                status = sulfur_graphics_draw_spatial_material_lights(target,
                    demo->non_indexed_fan, &mat, lights, 2U, model, cam, proj,
                    (sulfur_graphics_depth_state){.test = true, .write = true});
            }
        }
        const sulfur_status reset = sulfur_graphics_set_clip(target, 0.f, 0.f, width, height);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = reset;
        }
    }
    return status;
}

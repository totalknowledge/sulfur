#include <sulfur/math.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

static bool report(const char *name, sulfur_status status, sulfur_primitive_mesh *mesh)
{
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s generation failed (%d)\n", name, status);
        return false;
    }
    const sulfur_geometry_view *geometry = &mesh->geometry;
    const sulfur_mesh_bounds bounds = geometry->bounds;
    printf("%s  %" PRIu32 " vertices, %" PRIu32 " triangles, %" PRIu32 " sections\n",
           name, geometry->vertex_count, geometry->index_count / 3U, mesh->section_count);
    printf("  AABB [%.3f, %.3f, %.3f] to [%.3f, %.3f, %.3f], sphere radius %.3f\n",
           bounds.box.min.x, bounds.box.min.y, bounds.box.min.z,
           bounds.box.max.x, bounds.box.max.y, bounds.box.max.z, bounds.radius);
    sulfur_primitive_mesh_destroy(mesh);
    return true;
}

int main(void)
{
    const double angle = sulfur_math_deg_to_rad_f64(90.0);
    const sulfur_vec3d x = {1, 0, 0}, y = {0, 1, 0};
    const sulfur_vec3d axis = sulfur_vec3d_cross(x, y);
    sulfur_quatd rotation;
    sulfur_mat4d matrix, inverse;
    sulfur_vec3d rotated, recovered;
    if (sulfur_quatd_from_axis_angle(axis, angle, &rotation) != SULFUR_STATUS_SUCCESS ||
        sulfur_transform_from_quat_f64(rotation, &matrix) != SULFUR_STATUS_SUCCESS ||
        sulfur_transform_point_f64(matrix, x, &rotated) != SULFUR_STATUS_SUCCESS ||
        sulfur_mat4d_inverse(matrix, &inverse) != SULFUR_STATUS_SUCCESS ||
        sulfur_transform_point_f64(inverse, rotated, &recovered) != SULFUR_STATUS_SUCCESS ||
        !sulfur_vec3d_approx_equal(rotated, y, 1e-12, 1e-12) ||
        !sulfur_vec3d_approx_equal(recovered, x, 1e-12, 1e-12)) {
        return EXIT_FAILURE;
    }
    printf("90 degrees = %.6f radians. Cross product axis (%.0f, %.0f, %.0f).\n", angle, axis.x, axis.y, axis.z);
    printf("Quaternion rotation matrix maps +X to (%.0f, %.0f, %.0f). Inverse rotation recovers +X.\n",
           rotated.x, rotated.y, rotated.z);
    const sulfur_rayf ray = {{0,0,-3}, {0,0,1}};
    const sulfur_spheref sphere = {{0,0,0}, 1};
    float distance;
    if (!sulfur_ray_intersect_sphere_f32(ray, sphere, &distance)) {
        return EXIT_FAILURE;
    }
    printf("Ray reaches the unit sphere at distance %.2f.\n", distance);

    const sulfur_primitive_box_description box = {2.f, 1.f, 3.f, 2U, 2U, 3U, SULFUR_BOX_ALL_FACES};
    sulfur_primitive_mesh *mesh = NULL;
    sulfur_status status = sulfur_primitive_box(&box, NULL, &mesh);
    if (!report("Box", status, mesh)) {
        return EXIT_FAILURE;
    }

    status = sulfur_primitive_sphere(1.5f, 48U, 24U, NULL, &mesh);
    if (!report("Sphere", status, mesh)) {
        return EXIT_FAILURE;
    }

    const float heights[] = {0, 1, 0, 1, 2, 1, 0, 1, 0};
    const sulfur_primitive_elevation_description grid = {.samples = heights, .sample_count = 9U, .columns = 3U, .rows = 3U,
        .spacing_x = 1.f, .spacing_z = .75f, .height_scale = .5f, .diagonal = SULFUR_ELEVATION_DIAGONAL_ALTERNATING};
    status = sulfur_primitive_elevation_grid(&grid, NULL, &mesh);
    return report("Elevation grid", status, mesh) ? EXIT_SUCCESS : EXIT_FAILURE;
}

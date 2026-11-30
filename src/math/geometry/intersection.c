#include "intersection_internal.h"

#include <math.h>

bool sulfur_ray_intersect_triangle_f32(sulfur_rayf ray, sulfur_trianglef tri,
                                       float *t_out, float *u_out, float *v_out)
{
    const float eps = 1.0e-6f;
    const sulfur_vec3f e1 = sulfur_vec3f_sub(tri.v1, tri.v0);
    const sulfur_vec3f e2 = sulfur_vec3f_sub(tri.v2, tri.v0);
    const sulfur_vec3f h = sulfur_vec3f_cross(ray.direction, e2);
    const float a = sulfur_vec3f_dot(e1, h);
    if (fabsf(a) <= eps) {
        return false;
    }
    const float f = 1.0f / a;
    const sulfur_vec3f s = sulfur_vec3f_sub(ray.origin, tri.v0);
    const float u = f * sulfur_vec3f_dot(s, h);
    if (u < 0.0f || u > 1.0f) {
        return false;
    }
    const sulfur_vec3f q = sulfur_vec3f_cross(s, e1);
    const float v = f * sulfur_vec3f_dot(ray.direction, q);
    if (v < 0.0f || u + v > 1.0f) {
        return false;
    }
    const float t = f * sulfur_vec3f_dot(e2, q);
    if (!(t > eps)) {
        return false;
    }
    if (t_out != NULL) {
        *t_out = t;
    }
    if (u_out != NULL) {
        *u_out = u;
    }
    if (v_out != NULL) {
        *v_out = v;
    }
    return true;
}

bool sulfur_ray_intersect_triangle_f64(sulfur_rayd ray, sulfur_triangled tri,
                                       double *t_out, double *u_out, double *v_out)
{
    const double eps = 1.0e-12;
    const sulfur_vec3d e1 = sulfur_vec3d_sub(tri.v1, tri.v0);
    const sulfur_vec3d e2 = sulfur_vec3d_sub(tri.v2, tri.v0);
    const sulfur_vec3d h = sulfur_vec3d_cross(ray.direction, e2);
    const double a = sulfur_vec3d_dot(e1, h);
    if (fabs(a) <= eps) {
        return false;
    }
    const double f = 1.0 / a;
    const sulfur_vec3d s = sulfur_vec3d_sub(ray.origin, tri.v0);
    const double u = f * sulfur_vec3d_dot(s, h);
    if (u < 0.0 || u > 1.0) {
        return false;
    }
    const sulfur_vec3d q = sulfur_vec3d_cross(s, e1);
    const double v = f * sulfur_vec3d_dot(ray.direction, q);
    if (v < 0.0 || u + v > 1.0) {
        return false;
    }
    const double t = f * sulfur_vec3d_dot(e2, q);
    if (!(t > eps)) {
        return false;
    }
    if (t_out != NULL) {
        *t_out = t;
    }
    if (u_out != NULL) {
        *u_out = u;
    }
    if (v_out != NULL) {
        *v_out = v;
    }
    return true;
}

static bool sphere_intersection(double ox, double oy, double oz,
                                double dx, double dy, double dz,
                                double cx, double cy, double cz, double radius,
                                double *distance)
{
    if (!isfinite(ox) || !isfinite(oy) || !isfinite(oz) ||
        !isfinite(dx) || !isfinite(dy) || !isfinite(dz) ||
        !isfinite(cx) || !isfinite(cy) || !isfinite(cz) ||
        !isfinite(radius) || radius <= 0.0) {
        return false;
    }
    const double rx = ox - cx;
    const double ry = oy - cy;
    const double rz = oz - cz;
    const double a = dx * dx + dy * dy + dz * dz;
    if (!(a > 0.0)) {
        return false;
    }
    const double half_b = rx * dx + ry * dy + rz * dz;
    const double c = rx * rx + ry * ry + rz * rz - radius * radius;
    const double discriminant = half_b * half_b - a * c;
    if (!(discriminant >= 0.0)) {
        return false;
    }
    const double root = sqrt(discriminant);
    double t = (-half_b - root) / a;
    if (t < 0.0) {
        t = (-half_b + root) / a;
    }
    if (!(t >= 0.0) || !isfinite(t)) {
        return false;
    }
    if (distance != NULL) {
        *distance = t;
    }
    return true;
}

bool sulfur_ray_intersect_sphere_f32(sulfur_rayf ray, sulfur_spheref sphere, float *t_out)
{
    double distance = 0.0;
    const bool hit = sphere_intersection(ray.origin.x, ray.origin.y, ray.origin.z,
                                         ray.direction.x, ray.direction.y, ray.direction.z,
                                         sphere.center.x, sphere.center.y, sphere.center.z,
                                         sphere.radius, &distance);
    if (hit && t_out != NULL) {
        *t_out = (float)distance;
    }
    return hit;
}

bool sulfur_ray_intersect_sphere_f64(sulfur_rayd ray, sulfur_sphered sphere, double *t_out)
{
    return sphere_intersection(ray.origin.x, ray.origin.y, ray.origin.z,
                               ray.direction.x, ray.direction.y, ray.direction.z,
                               sphere.center.x, sphere.center.y, sphere.center.z,
                               sphere.radius, t_out);
}

void sulfur_ray_triangles_native(bool fp64, const void *rays, uint64_t ray_count,
    const void *triangles, uint32_t triangle_count, void *hits)
{
    if (fp64) {
        const sulfur_rayd *r = rays;
        const sulfur_triangled *t = triangles;
        sulfur_ray_hitd *out = hits;
        for (uint64_t i = 0U; i < ray_count; ++i) {
            double best_t = HUGE_VAL;
            double best_u = 0.0;
            double best_v = 0.0;
            uint32_t count = 0U;
            uint32_t closest = UINT32_MAX;
            for (uint32_t j = 0U; j < triangle_count; ++j) {
                double ht = 0.0;
                double hu = 0.0;
                double hv = 0.0;
                if (sulfur_ray_intersect_triangle_f64(r[i], t[j], &ht, &hu, &hv)) {
                    ++count;
                    if (ht < best_t) {
                        best_t = ht;
                        best_u = hu;
                        best_v = hv;
                        closest = j;
                    }
                }
            }
            out[i] = (sulfur_ray_hitd){
                .t = count > 0U ? best_t : 0.0,
                .u = best_u,
                .v = best_v,
                .hit_count = count,
                .closest_triangle = closest,
            };
        }
    } else {
        const sulfur_rayf *r = rays;
        const sulfur_trianglef *t = triangles;
        sulfur_ray_hitf *out = hits;
        for (uint64_t i = 0U; i < ray_count; ++i) {
            float best_t = HUGE_VALF;
            float best_u = 0.0f;
            float best_v = 0.0f;
            uint32_t count = 0U;
            uint32_t closest = UINT32_MAX;
            for (uint32_t j = 0U; j < triangle_count; ++j) {
                float ht = 0.0f;
                float hu = 0.0f;
                float hv = 0.0f;
                if (sulfur_ray_intersect_triangle_f32(r[i], t[j], &ht, &hu, &hv)) {
                    ++count;
                    if (ht < best_t) {
                        best_t = ht;
                        best_u = hu;
                        best_v = hv;
                        closest = j;
                    }
                }
            }
            out[i] = (sulfur_ray_hitf){
                .t = count > 0U ? best_t : 0.0f,
                .u = best_u,
                .v = best_v,
                .hit_count = count,
                .closest_triangle = closest,
            };
        }
    }
}

void sulfur_ray_spheres_native_slice(void *user, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const sphere_native_ctx *c = user;
    if (c->wide) {
        const sulfur_rayd *source_rays = c->rays;
        const sulfur_sphered *source_spheres = c->spheres;
        sulfur_sphere_hitd *destination = c->hits;
        for (uint64_t i = begin; i < end; ++i) {
            sulfur_sphere_hitd result = {.t = -1.0, .closest_sphere = UINT32_MAX};
            for (uint32_t j = 0U; j < c->sphere_count; ++j) {
                double t = 0.0;
                if (sulfur_ray_intersect_sphere_f64(source_rays[i], source_spheres[j], &t)) {
                    ++result.hit_count;
                    if (result.closest_sphere == UINT32_MAX || t < result.t) {
                        result.t = t;
                        result.closest_sphere = j;
                    }
                }
            }
            destination[i] = result;
        }
    } else {
        const sulfur_rayf *source_rays = c->rays;
        const sulfur_spheref *source_spheres = c->spheres;
        sulfur_sphere_hitf *destination = c->hits;
        for (uint64_t i = begin; i < end; ++i) {
            sulfur_sphere_hitf result = {.t = -1.0f, .closest_sphere = UINT32_MAX};
            for (uint32_t j = 0U; j < c->sphere_count; ++j) {
                float t = 0.0f;
                if (sulfur_ray_intersect_sphere_f32(source_rays[i], source_spheres[j], &t)) {
                    ++result.hit_count;
                    if (result.closest_sphere == UINT32_MAX || t < result.t) {
                        result.t = t;
                        result.closest_sphere = j;
                    }
                }
            }
            destination[i] = result;
        }
    }
}

#include <sulfur/math/geometry.h>

#include <math.h>

static bool sdf_prim_valid_f32(const sulfur_sdf_primitivef *prim)
{
    if (!isfinite(prim->p0.x) || !isfinite(prim->p0.y) || !isfinite(prim->p0.z)) {
        return false;
    }
    if (prim->type == SULFUR_SDF_SPHERE) {
        return isfinite(prim->radius) && prim->radius >= 0.0f;
    }
    if (prim->type == SULFUR_SDF_BOX) {
        return isfinite(prim->p1.x) && isfinite(prim->p1.y) && isfinite(prim->p1.z) &&
               prim->p1.x >= 0.0f && prim->p1.y >= 0.0f && prim->p1.z >= 0.0f;
    }
    if (prim->type == SULFUR_SDF_CAPSULE) {
        return isfinite(prim->p1.x) && isfinite(prim->p1.y) && isfinite(prim->p1.z) &&
               isfinite(prim->radius) && prim->radius >= 0.0f;
    }
    return false;
}

static bool sdf_prim_valid_f64(const sulfur_sdf_primitived *prim)
{
    if (!isfinite(prim->p0.x) || !isfinite(prim->p0.y) || !isfinite(prim->p0.z)) {
        return false;
    }
    if (prim->type == SULFUR_SDF_SPHERE) {
        return isfinite(prim->radius) && prim->radius >= 0.0;
    }
    if (prim->type == SULFUR_SDF_BOX) {
        return isfinite(prim->p1.x) && isfinite(prim->p1.y) && isfinite(prim->p1.z) &&
               prim->p1.x >= 0.0 && prim->p1.y >= 0.0 && prim->p1.z >= 0.0;
    }
    if (prim->type == SULFUR_SDF_CAPSULE) {
        return isfinite(prim->p1.x) && isfinite(prim->p1.y) && isfinite(prim->p1.z) &&
               isfinite(prim->radius) && prim->radius >= 0.0;
    }
    return false;
}

static float sdf_eval_one_f32(sulfur_vec3f p, const sulfur_sdf_primitivef *prim)
{
    if (prim->type == SULFUR_SDF_SPHERE) {
        const float dx = p.x - prim->p0.x;
        const float dy = p.y - prim->p0.y;
        const float dz = p.z - prim->p0.z;
        return sqrtf(dx * dx + dy * dy + dz * dz) - prim->radius;
    }
    if (prim->type == SULFUR_SDF_BOX) {
        const float qx = fabsf(p.x - prim->p0.x) - prim->p1.x;
        const float qy = fabsf(p.y - prim->p0.y) - prim->p1.y;
        const float qz = fabsf(p.z - prim->p0.z) - prim->p1.z;
        const float ox = qx > 0.0f ? qx : 0.0f;
        const float oy = qy > 0.0f ? qy : 0.0f;
        const float oz = qz > 0.0f ? qz : 0.0f;
        const float outside = sqrtf(ox * ox + oy * oy + oz * oz);
        const float mxy = qx > qy ? qx : qy;
        const float mxyz = mxy > qz ? mxy : qz;
        const float inside = mxyz < 0.0f ? mxyz : 0.0f;
        return outside + inside;
    }
    const float pax = p.x - prim->p0.x;
    const float pay = p.y - prim->p0.y;
    const float paz = p.z - prim->p0.z;
    const float bax = prim->p1.x - prim->p0.x;
    const float bay = prim->p1.y - prim->p0.y;
    const float baz = prim->p1.z - prim->p0.z;
    const float denom = bax * bax + bay * bay + baz * baz;
    float h = 0.0f;
    if (denom > 0.0f) {
        h = (pax * bax + pay * bay + paz * baz) / denom;
        if (h < 0.0f) {
            h = 0.0f;
        } else if (h > 1.0f) {
            h = 1.0f;
        }
    }
    const float dx = pax - bax * h;
    const float dy = pay - bay * h;
    const float dz = paz - baz * h;
    return sqrtf(dx * dx + dy * dy + dz * dz) - prim->radius;
}

static double sdf_eval_one_f64(sulfur_vec3d p, const sulfur_sdf_primitived *prim)
{
    if (prim->type == SULFUR_SDF_SPHERE) {
        const double dx = p.x - prim->p0.x;
        const double dy = p.y - prim->p0.y;
        const double dz = p.z - prim->p0.z;
        return sqrt(dx * dx + dy * dy + dz * dz) - prim->radius;
    }
    if (prim->type == SULFUR_SDF_BOX) {
        const double qx = fabs(p.x - prim->p0.x) - prim->p1.x;
        const double qy = fabs(p.y - prim->p0.y) - prim->p1.y;
        const double qz = fabs(p.z - prim->p0.z) - prim->p1.z;
        const double ox = qx > 0.0 ? qx : 0.0;
        const double oy = qy > 0.0 ? qy : 0.0;
        const double oz = qz > 0.0 ? qz : 0.0;
        const double outside = sqrt(ox * ox + oy * oy + oz * oz);
        const double mxy = qx > qy ? qx : qy;
        const double mxyz = mxy > qz ? mxy : qz;
        const double inside = mxyz < 0.0 ? mxyz : 0.0;
        return outside + inside;
    }
    const double pax = p.x - prim->p0.x;
    const double pay = p.y - prim->p0.y;
    const double paz = p.z - prim->p0.z;
    const double bax = prim->p1.x - prim->p0.x;
    const double bay = prim->p1.y - prim->p0.y;
    const double baz = prim->p1.z - prim->p0.z;
    const double denom = bax * bax + bay * bay + baz * baz;
    double h = 0.0;
    if (denom > 0.0) {
        h = (pax * bax + pay * bay + paz * baz) / denom;
        if (h < 0.0) {
            h = 0.0;
        } else if (h > 1.0) {
            h = 1.0;
        }
    }
    const double dx = pax - bax * h;
    const double dy = pay - bay * h;
    const double dz = paz - baz * h;
    return sqrt(dx * dx + dy * dy + dz * dz) - prim->radius;
}

float sulfur_sdf_eval_point_f32(sulfur_vec3f point,
                                const sulfur_sdf_primitivef *primitives,
                                uint32_t primitive_count)
{
    if (primitives == NULL || primitive_count == 0U ||
        !isfinite(point.x) || !isfinite(point.y) || !isfinite(point.z)) {
        return NAN;
    }
    for (uint32_t i = 0U; i < primitive_count; ++i) {
        if (!sdf_prim_valid_f32(&primitives[i])) {
            return NAN;
        }
    }
    float best = sdf_eval_one_f32(point, &primitives[0]);
    for (uint32_t i = 1U; i < primitive_count; ++i) {
        const float d = sdf_eval_one_f32(point, &primitives[i]);
        if (d < best) {
            best = d;
        }
    }
    return best;
}

double sulfur_sdf_eval_point_f64(sulfur_vec3d point,
                                 const sulfur_sdf_primitived *primitives,
                                 uint32_t primitive_count)
{
    if (primitives == NULL || primitive_count == 0U ||
        !isfinite(point.x) || !isfinite(point.y) || !isfinite(point.z)) {
        return NAN;
    }
    for (uint32_t i = 0U; i < primitive_count; ++i) {
        if (!sdf_prim_valid_f64(&primitives[i])) {
            return NAN;
        }
    }
    double best = sdf_eval_one_f64(point, &primitives[0]);
    for (uint32_t i = 1U; i < primitive_count; ++i) {
        const double d = sdf_eval_one_f64(point, &primitives[i]);
        if (d < best) {
            best = d;
        }
    }
    return best;
}

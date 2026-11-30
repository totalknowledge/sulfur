#include <sulfur/math.h>

#include <math.h>
#include <stdio.h>

static sulfur_status shear(const double *in, double *out, void *user)
{
    out[0] = in[0];
    out[1] = in[1] + *(const double *)user * in[0] * in[0];
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status unshear(const double *in, double *out, void *user)
{
    out[0] = in[0];
    out[1] = in[1] - *(const double *)user * in[0] * in[0];
    return SULFUR_STATUS_SUCCESS;
}

int main(void)
{
    const double coefficient = .25;
    const sulfur_coordinate_custom mapping = {.dimensions = 2L, .embedding_dimensions = 2L,
        .forward = shear, .inverse = unshear, .user = (void *)&coefficient};
    const sulfur_coordinate_system cart2 = {.kind = SULFUR_COORDINATE_CARTESIAN_2D};
    const struct example {
        const char *name;
        sulfur_coordinate_system system;
        double native[3], expected[3];
    } examples[] = {
        {"Cartesian", {0}, {4, -2, 3}, {4, -2, 3}},
        {"Polar", {.kind = SULFUR_COORDINATE_POLAR}, {2, SULFUR_MATH_PI_F64 / 2}, {0, 2}},
        {"Cylindrical", {.kind = SULFUR_COORDINATE_CYLINDRICAL}, {3, SULFUR_MATH_PI_F64 / 2, 5}, {0, 3, 5}},
        {"Spherical", {.kind = SULFUR_COORDINATE_SPHERICAL}, {3, SULFUR_MATH_PI_F64 / 2, 0}, {3, 0, 0}},
        {"Geodetic", {SULFUR_COORDINATE_GEODETIC, 3396200, 3376200, NULL},
            {SULFUR_MATH_PI_F64 / 2, 0, 20}, {0, 0, 3376220}},
        {"Parabolic shear", {.kind = SULFUR_COORDINATE_CUSTOM, .custom = &mapping}, {4, 2}, {4, 6}},
    };
    for (size_t i = 0U; i < sizeof(examples) / sizeof(*examples); ++i) {
        const struct example *example = &examples[i];
        const size_t count = sulfur_coordinate_dimensions(&example->system);
        double cart[3] = {0}, native[3] = {0}, error = 0.0, round_trip = 0.0;
        const sulfur_coordinate_system *target = count == 2U ? &cart2 : NULL;
        if (sulfur_coordinate_convert_f64(&example->system, target, example->native, cart) != SULFUR_STATUS_SUCCESS ||
            sulfur_coordinate_convert_f64(target, &example->system, cart, native) != SULFUR_STATUS_SUCCESS) {
            return 1;
        }
        for (size_t j = 0U; j < count; ++j) {
            error = fmax(error, fabs(cart[j] - example->expected[j]));
            round_trip = fmax(round_trip, fabs(native[j] - example->native[j]));
        }
        printf("%-16s (%g, %g, %g) → (%g, %g, %g), absolute error %.3g, round trip %.3g\n",
            example->name, example->native[0], example->native[1], example->native[2],
            cart[0], cart[1], cart[2], error, round_trip);
        if (error > 1e-8 || round_trip > 1e-8) {
            return 1;
        }
    }
    return 0;
}

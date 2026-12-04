#include <sulfur/math/arithmetic.h>
#include <sulfur/math/physics.h>

#include <math.h>

static const double hertz_constant = 2.87;
static const double sixty_decibel_log = 6.907755278982137;
static const double free_bar_first_root = 4.730040744862704;

static const sulfur_elastic_material presets[] = {
    [SULFUR_ELASTIC_STEEL] = {200e9, 7850.0, 0.29, 0.0005},
    [SULFUR_ELASTIC_ALUMINIUM] = {69e9, 2700.0, 0.33, 0.0008},
    [SULFUR_ELASTIC_GLASS] = {70e9, 2500.0, 0.22, 0.002},
    [SULFUR_ELASTIC_OAK] = {11e9, 750.0, 0.35, 0.01},
    [SULFUR_ELASTIC_CONCRETE] = {30e9, 2400.0, 0.2, 0.02},
    [SULFUR_ELASTIC_RUBBER] = {0.05e9, 1100.0, 0.49, 0.1},
};

static bool positive(double value)
{
    return isfinite(value) && value > 0.0;
}

static bool valid_material(const sulfur_elastic_material *material)
{
    return material != NULL && positive(material->youngs_modulus) && positive(material->density) &&
           isfinite(material->poisson_ratio) && material->poisson_ratio >= 0.0 && material->poisson_ratio < 0.5 &&
           positive(material->loss_factor);
}

sulfur_status sulfur_elastic_material_get_preset(sulfur_elastic_preset preset, sulfur_elastic_material *material)
{
    if (material == NULL || preset < SULFUR_ELASTIC_STEEL || preset > SULFUR_ELASTIC_RUBBER) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *material = presets[preset];
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_elastic_contact_seconds(const sulfur_elastic_material *body,
                                             const sulfur_elastic_material *striker, double striker_mass,
                                             double striker_radius, double speed, double *seconds)
{
    if (seconds == NULL || !valid_material(body) || !valid_material(striker) || !positive(striker_mass) ||
        !positive(striker_radius) || !positive(speed)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double compliance = (1.0 - body->poisson_ratio * body->poisson_ratio) / body->youngs_modulus +
                        (1.0 - striker->poisson_ratio * striker->poisson_ratio) / striker->youngs_modulus;
    double modulus = 1.0 / compliance;
    *seconds = hertz_constant * pow(striker_mass * striker_mass / (striker_radius * modulus * modulus * speed), 0.2);
    return SULFUR_STATUS_SUCCESS;
}

double sulfur_elastic_contact_spectrum(double frequency, double contact_seconds)
{
    double cycles = frequency * contact_seconds;
    double denominator = 1.0 - 4.0 * cycles * cycles;
    if (fabs(denominator) < 1e-9) {
        return SULFUR_MATH_PI_F64 / 4.0;
    }
    return fabs(cos(SULFUR_MATH_PI_F64 * cycles) / denominator);
}

static void finish_modes(const sulfur_elastic_material *material, uint32_t count, sulfur_vibration_mode *modes)
{
    double total = 0.0;
    for (uint32_t index = 0U; index < count; index++) {
        total += sqrt(modes[0].frequency / modes[index].frequency);
    }
    for (uint32_t index = 0U; index < count; index++) {
        double frequency = modes[index].frequency;
        modes[index].decay_seconds = sixty_decibel_log / (SULFUR_MATH_PI_F64 * frequency * material->loss_factor);
        modes[index].amplitude = sqrt(modes[0].frequency / frequency) / total;
    }
}

sulfur_status sulfur_vibration_modes_bar(const sulfur_elastic_material *material, double length, double thickness,
                                         uint32_t count, sulfur_vibration_mode *modes)
{
    if (modes == NULL || !valid_material(material) || !positive(length) || !positive(thickness) || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double stiffness = sqrt(material->youngs_modulus * thickness * thickness / (12.0 * material->density));
    for (uint32_t index = 0U; index < count; index++) {
        double root = index == 0U ? free_bar_first_root : (2.0 * index + 3.0) * SULFUR_MATH_PI_F64 / 2.0;
        modes[index].frequency = root * root / (2.0 * SULFUR_MATH_PI_F64 * length * length) * stiffness;
    }
    finish_modes(material, count, modes);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vibration_modes_plate(const sulfur_elastic_material *material, double width, double depth,
                                           double thickness, uint32_t count, sulfur_vibration_mode *modes)
{
    if (modes == NULL || !valid_material(material) || !positive(width) || !positive(depth) || !positive(thickness) ||
        count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double rigidity = material->youngs_modulus * thickness * thickness * thickness /
                      (12.0 * (1.0 - material->poisson_ratio * material->poisson_ratio));
    double scale = SULFUR_MATH_PI_F64 / 2.0 * sqrt(rigidity / (material->density * thickness));
    uint32_t filled = 0U;
    for (uint32_t across = 1U; across <= count; across++) {
        for (uint32_t along = 1U; along <= count; along++) {
            double ratio = (double)across / width;
            double other = (double)along / depth;
            double frequency = scale * (ratio * ratio + other * other);
            uint32_t position = filled < count ? filled++ : count;
            if (position == count && frequency >= modes[count - 1U].frequency) {
                continue;
            }
            if (position == count) {
                position--;
            }
            while (position > 0U && modes[position - 1U].frequency > frequency) {
                modes[position].frequency = modes[position - 1U].frequency;
                position--;
            }
            modes[position].frequency = frequency;
        }
    }
    finish_modes(material, count, modes);
    return SULFUR_STATUS_SUCCESS;
}

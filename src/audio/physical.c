#include <sulfur/audio/physical.h>
#include <sulfur/math/arithmetic.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const double hertz_constant = 2.87;
static const double sixty_decibel_log = 6.907755278982137;
static const double free_bar_first_root = 4.730040744862704;
static const double silent_level = 1e-7;
static const double highest_mode_fraction = 0.45;

static const sulfur_audio_elastic_material presets[] = {
    [SULFUR_AUDIO_ELASTIC_STEEL] = {200e9, 7850.0, 0.29, 0.0005},
    [SULFUR_AUDIO_ELASTIC_ALUMINIUM] = {69e9, 2700.0, 0.33, 0.0008},
    [SULFUR_AUDIO_ELASTIC_GLASS] = {70e9, 2500.0, 0.22, 0.002},
    [SULFUR_AUDIO_ELASTIC_OAK] = {11e9, 750.0, 0.35, 0.01},
    [SULFUR_AUDIO_ELASTIC_CONCRETE] = {30e9, 2400.0, 0.2, 0.02},
    [SULFUR_AUDIO_ELASTIC_RUBBER] = {0.05e9, 1100.0, 0.49, 0.1},
};

typedef enum excitation_kind {
    EXCITATION_IMPACT,
    EXCITATION_SCRAPE,
} excitation_kind;

typedef struct physical_event {
    uint64_t frame;
    excitation_kind kind;
    sulfur_audio_physical_body body;
    sulfur_audio_physical_impact impact;
    sulfur_audio_physical_scrape scrape;
} physical_event;

typedef struct resonator {
    double feedback;
    double damping;
    double gain;
    double previous;
    double before_previous;
} resonator;

typedef struct physical_voice {
    resonator modes[SULFUR_AUDIO_PHYSICAL_MAX_MODES];
    uint32_t mode_count;
    uint64_t serial;
    uint64_t scrape_frames;
    double scrape_gain;
    double scrape_pole;
    double scrape_state;
    bool active;
} physical_voice;

struct sulfur_audio_physical_synth {
    sulfur_audio_format format;
    physical_voice *voices;
    size_t voice_count;
    physical_event *events;
    size_t event_capacity;
    size_t first_event;
    size_t event_count;
    uint64_t next;
    uint64_t serial;
    uint32_t noise_state;
};

static bool positive(double value)
{
    return isfinite(value) && value > 0.0;
}

static bool valid_material(const sulfur_audio_elastic_material *material)
{
    return material != NULL && positive(material->youngs_modulus) && positive(material->density) &&
           isfinite(material->poisson_ratio) && material->poisson_ratio >= 0.0 && material->poisson_ratio < 0.5 &&
           positive(material->loss_factor);
}

sulfur_status sulfur_audio_elastic_material_get_preset(sulfur_audio_elastic_preset preset,
                                                       sulfur_audio_elastic_material *material)
{
    if (material == NULL || preset < SULFUR_AUDIO_ELASTIC_STEEL || preset > SULFUR_AUDIO_ELASTIC_RUBBER) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *material = presets[preset];
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_elastic_contact_seconds(const sulfur_audio_elastic_material *body,
                                                   const sulfur_audio_elastic_material *striker, double striker_mass,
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

sulfur_status sulfur_audio_physical_body_validate(const sulfur_audio_physical_body *body)
{
    if (body == NULL || body->mode_count == 0U || body->mode_count > SULFUR_AUDIO_PHYSICAL_MAX_MODES) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t index = 0U; index < body->mode_count; index++) {
        const sulfur_audio_physical_mode *mode = &body->modes[index];
        if (!positive(mode->frequency) || !positive(mode->decay_seconds) || !isfinite(mode->amplitude) ||
            mode->amplitude < 0.0f) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void finish_body(const sulfur_audio_elastic_material *material, const double *frequencies, uint32_t count,
                        sulfur_audio_physical_body *body)
{
    double total = 0.0;
    for (uint32_t index = 0U; index < count; index++) {
        total += sqrt(frequencies[0] / frequencies[index]);
    }
    *body = (sulfur_audio_physical_body){.mode_count = count};
    for (uint32_t index = 0U; index < count; index++) {
        body->modes[index] = (sulfur_audio_physical_mode){
            .frequency = frequencies[index],
            .decay_seconds = sixty_decibel_log / (SULFUR_MATH_PI_F64 * frequencies[index] * material->loss_factor),
            .amplitude = (float)(sqrt(frequencies[0] / frequencies[index]) / total)};
    }
}

sulfur_status sulfur_audio_physical_body_from_bar(const sulfur_audio_elastic_material *material, double length,
                                                  double thickness, uint32_t mode_count,
                                                  sulfur_audio_physical_body *body)
{
    if (body == NULL || !valid_material(material) || !positive(length) || !positive(thickness) || mode_count == 0U ||
        mode_count > SULFUR_AUDIO_PHYSICAL_MAX_MODES) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double stiffness = sqrt(material->youngs_modulus * thickness * thickness / (12.0 * material->density));
    double frequencies[SULFUR_AUDIO_PHYSICAL_MAX_MODES];
    for (uint32_t index = 0U; index < mode_count; index++) {
        double root = index == 0U ? free_bar_first_root : (2.0 * index + 3.0) * SULFUR_MATH_PI_F64 / 2.0;
        frequencies[index] = root * root / (2.0 * SULFUR_MATH_PI_F64 * length * length) * stiffness;
    }
    finish_body(material, frequencies, mode_count, body);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_physical_body_from_plate(const sulfur_audio_elastic_material *material, double width,
                                                    double depth, double thickness, uint32_t mode_count,
                                                    sulfur_audio_physical_body *body)
{
    if (body == NULL || !valid_material(material) || !positive(width) || !positive(depth) || !positive(thickness) ||
        mode_count == 0U || mode_count > SULFUR_AUDIO_PHYSICAL_MAX_MODES) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double rigidity = material->youngs_modulus * thickness * thickness * thickness /
                      (12.0 * (1.0 - material->poisson_ratio * material->poisson_ratio));
    double scale = SULFUR_MATH_PI_F64 / 2.0 * sqrt(rigidity / (material->density * thickness));
    double frequencies[SULFUR_AUDIO_PHYSICAL_MAX_MODES];
    uint32_t count = 0U;
    for (uint32_t across = 1U; across <= mode_count; across++) {
        for (uint32_t along = 1U; along <= mode_count; along++) {
            double ratio = (double)across / width;
            double other = (double)along / depth;
            double frequency = scale * (ratio * ratio + other * other);
            uint32_t position = count < mode_count ? count++ : mode_count;
            if (position == mode_count && frequency >= frequencies[mode_count - 1U]) {
                continue;
            }
            if (position == mode_count) {
                position--;
            }
            while (position > 0U && frequencies[position - 1U] > frequency) {
                frequencies[position] = frequencies[position - 1U];
                position--;
            }
            frequencies[position] = frequency;
        }
    }
    finish_body(material, frequencies, mode_count, body);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_physical_synth_reset(sulfur_audio_physical_synth *synth)
{
    if (synth == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    memset(synth->voices, 0, synth->voice_count * sizeof(*synth->voices));
    synth->first_event = 0U;
    synth->event_count = 0U;
    synth->next = 0U;
    synth->serial = 0U;
    synth->noise_state = 0x2545F491U;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_physical_synth_destroy(sulfur_audio_physical_synth *synth)
{
    if (synth == NULL) {
        return;
    }
    free(synth->events);
    free(synth->voices);
    free(synth);
}

sulfur_status sulfur_audio_physical_synth_create(const sulfur_audio_format *format, size_t voice_count,
                                                 size_t event_capacity, sulfur_audio_physical_synth **synth)
{
    if (synth != NULL) {
        *synth = NULL;
    }
    if (format == NULL || synth == NULL || voice_count == 0U || event_capacity == 0U ||
        sulfur_audio_format_validate(format) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_physical_synth *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->voices = calloc(voice_count, sizeof(*created->voices));
    created->events = calloc(event_capacity, sizeof(*created->events));
    if (created->voices == NULL || created->events == NULL) {
        sulfur_audio_physical_synth_destroy(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->format = *format;
    created->voice_count = voice_count;
    created->event_capacity = event_capacity;
    sulfur_audio_physical_synth_reset(created);
    *synth = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status queue_event(sulfur_audio_physical_synth *synth, const physical_event *event)
{
    if (event->frame < synth->next) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (synth->event_count > 0U) {
        size_t last = (synth->first_event + synth->event_count - 1U) % synth->event_capacity;
        if (event->frame < synth->events[last].frame) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    if (synth->event_count == synth->event_capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    synth->events[(synth->first_event + synth->event_count) % synth->event_capacity] = *event;
    synth->event_count++;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_physical_synth_strike(sulfur_audio_physical_synth *synth, uint64_t frame,
                                                 const sulfur_audio_physical_body *body,
                                                 const sulfur_audio_physical_impact *impact)
{
    if (synth == NULL || impact == NULL || sulfur_audio_physical_body_validate(body) != SULFUR_STATUS_SUCCESS ||
        !isfinite(impact->speed) || impact->speed < 0.0 || !isfinite(impact->contact_seconds) ||
        impact->contact_seconds < 0.0 || !isfinite(impact->gain) || impact->gain < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    physical_event event = {.frame = frame, .kind = EXCITATION_IMPACT, .body = *body, .impact = *impact};
    return queue_event(synth, &event);
}

sulfur_status sulfur_audio_physical_synth_scrape(sulfur_audio_physical_synth *synth, uint64_t frame,
                                                 const sulfur_audio_physical_body *body,
                                                 const sulfur_audio_physical_scrape *scrape)
{
    if (synth == NULL || scrape == NULL || sulfur_audio_physical_body_validate(body) != SULFUR_STATUS_SUCCESS ||
        !positive(scrape->speed) || !positive(scrape->roughness_meters) || !positive(scrape->seconds) ||
        !isfinite(scrape->gain) || scrape->gain < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    physical_event event = {.frame = frame, .kind = EXCITATION_SCRAPE, .body = *body, .scrape = *scrape};
    return queue_event(synth, &event);
}

static physical_voice *claim_voice(sulfur_audio_physical_synth *synth)
{
    physical_voice *oldest = &synth->voices[0];
    for (size_t index = 0U; index < synth->voice_count; index++) {
        if (!synth->voices[index].active) {
            return &synth->voices[index];
        }
        if (synth->voices[index].serial < oldest->serial) {
            oldest = &synth->voices[index];
        }
    }
    return oldest;
}

static double pulse_spectrum(double frequency, double contact_seconds)
{
    double cycles = frequency * contact_seconds;
    double denominator = 1.0 - 4.0 * cycles * cycles;
    if (fabs(denominator) < 1e-9) {
        return SULFUR_MATH_PI_F64 / 4.0;
    }
    return fabs(cos(SULFUR_MATH_PI_F64 * cycles) / denominator);
}

static void start_voice(sulfur_audio_physical_synth *synth, const physical_event *event)
{
    physical_voice *voice = claim_voice(synth);
    double rate = synth->format.sample_rate;
    *voice = (physical_voice){.active = true, .serial = ++synth->serial};
    for (uint32_t index = 0U; index < event->body.mode_count; index++) {
        const sulfur_audio_physical_mode *mode = &event->body.modes[index];
        if (mode->frequency >= highest_mode_fraction * rate) {
            continue;
        }
        double angle = 2.0 * SULFUR_MATH_PI_F64 * mode->frequency / rate;
        double radius = pow(10.0, -3.0 / (mode->decay_seconds * rate));
        double weight = mode->amplitude;
        if (event->kind == EXCITATION_IMPACT) {
            weight *= event->impact.speed * event->impact.gain *
                      pulse_spectrum(mode->frequency, event->impact.contact_seconds);
        }
        voice->modes[voice->mode_count++] = (resonator){.feedback = 2.0 * radius * cos(angle),
                                                        .damping = -radius * radius,
                                                        .gain = weight * sin(angle)};
    }
    if (event->kind == EXCITATION_IMPACT) {
        for (uint32_t index = 0U; index < voice->mode_count; index++) {
            voice->modes[index].previous = voice->modes[index].gain;
        }
        return;
    }
    double texture = event->scrape.speed / event->scrape.roughness_meters;
    voice->scrape_frames = (uint64_t)ceil(event->scrape.seconds * rate);
    voice->scrape_gain = event->scrape.gain * sqrt(event->scrape.speed);
    voice->scrape_pole = exp(-2.0 * SULFUR_MATH_PI_F64 * fmin(texture, highest_mode_fraction * rate) / rate);
}

static double next_noise(sulfur_audio_physical_synth *synth)
{
    synth->noise_state = synth->noise_state * 1664525U + 1013904223U;
    return (double)synth->noise_state / 2147483648.0 - 1.0;
}

static double voice_sample(sulfur_audio_physical_synth *synth, physical_voice *voice)
{
    double drive = 0.0;
    if (voice->scrape_frames > 0U) {
        voice->scrape_state = voice->scrape_pole * voice->scrape_state + (1.0 - voice->scrape_pole) * next_noise(synth);
        drive = voice->scrape_gain * voice->scrape_state;
        voice->scrape_frames--;
    }
    double sum = 0.0;
    double level = 0.0;
    for (uint32_t index = 0U; index < voice->mode_count; index++) {
        resonator *mode = &voice->modes[index];
        double current = mode->previous;
        sum += current;
        double following = mode->feedback * mode->previous + mode->damping * mode->before_previous + mode->gain * drive;
        mode->before_previous = mode->previous;
        mode->previous = following;
        level += fabs(following) + fabs(mode->before_previous);
    }
    if (voice->scrape_frames == 0U && level < silent_level) {
        voice->active = false;
    }
    return sum;
}

sulfur_status sulfur_audio_physical_synth_render(sulfur_audio_physical_synth *synth, uint64_t frame,
                                                 const sulfur_audio_buffer_view *destination)
{
    if (synth == NULL || sulfur_audio_buffer_view_validate(destination) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (destination->format.sample_type != SULFUR_AUDIO_SAMPLE_F32 ||
        destination->format.layout != SULFUR_AUDIO_PLANAR ||
        destination->format.sample_rate != synth->format.sample_rate ||
        destination->format.channel_count != synth->format.channel_count) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (frame < synth->next || destination->frames > UINT64_MAX - frame) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    while (synth->event_count > 0U && synth->events[synth->first_event].frame < frame) {
        synth->first_event = (synth->first_event + 1U) % synth->event_capacity;
        synth->event_count--;
    }
    synth->next = frame;
    for (size_t offset = 0U; offset < destination->frames; offset++) {
        while (synth->event_count > 0U && synth->events[synth->first_event].frame <= synth->next) {
            start_voice(synth, &synth->events[synth->first_event]);
            synth->first_event = (synth->first_event + 1U) % synth->event_capacity;
            synth->event_count--;
        }
        double sample = 0.0;
        for (size_t index = 0U; index < synth->voice_count; index++) {
            if (synth->voices[index].active) {
                sample += voice_sample(synth, &synth->voices[index]);
            }
        }
        for (uint32_t channel = 0U; channel < destination->format.channel_count; channel++) {
            ((float *)destination->planes[channel])[offset] = (float)sample;
        }
        synth->next++;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_physical_synth_generate(void *synth, uint64_t frame,
                                                   const sulfur_audio_buffer_view *destination,
                                                   size_t *frames_generated)
{
    if (frames_generated == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *frames_generated = 0U;
    sulfur_status status = sulfur_audio_physical_synth_render(synth, frame, destination);
    if (status == SULFUR_STATUS_SUCCESS) {
        *frames_generated = destination->frames;
    }
    return status;
}

sulfur_status sulfur_audio_physical_synth_active_voices(const sulfur_audio_physical_synth *synth, size_t *count)
{
    if (synth == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = 0U;
    for (size_t index = 0U; index < synth->voice_count; index++) {
        *count += synth->voices[index].active ? 1U : 0U;
    }
    return SULFUR_STATUS_SUCCESS;
}

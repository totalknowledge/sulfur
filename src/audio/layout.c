#include <sulfur/audio.h>
#include <sulfur/math/arithmetic.h>

#include <math.h>
#include <string.h>

typedef struct standard_layout_speakers {
    sulfur_audio_standard_layout standard;
    uint32_t speaker_count;
    sulfur_audio_speaker speakers[24];
} standard_layout_speakers;

#define LEFT_FRONT {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, 30.0, 0.0}
#define RIGHT_FRONT {SULFUR_AUDIO_CHANNEL_FRONT_RIGHT, -30.0, 0.0}
#define CENTER {SULFUR_AUDIO_CHANNEL_FRONT_CENTER, 0.0, 0.0}
#define LOW_FREQUENCY {SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY, 0.0, 0.0}
#define SIDE_LEFT_90 {SULFUR_AUDIO_CHANNEL_SIDE_LEFT, 90.0, 0.0}
#define SIDE_RIGHT_90 {SULFUR_AUDIO_CHANNEL_SIDE_RIGHT, -90.0, 0.0}
#define BACK_LEFT_135 {SULFUR_AUDIO_CHANNEL_BACK_LEFT, 135.0, 0.0}
#define BACK_RIGHT_135 {SULFUR_AUDIO_CHANNEL_BACK_RIGHT, -135.0, 0.0}
#define TOP_FRONT_LEFT_45 {SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT, 45.0, 30.0}
#define TOP_FRONT_RIGHT_45 {SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT, -45.0, 30.0}
#define TOP_BACK_LEFT_135 {SULFUR_AUDIO_CHANNEL_TOP_BACK_LEFT, 135.0, 30.0}
#define TOP_BACK_RIGHT_135 {SULFUR_AUDIO_CHANNEL_TOP_BACK_RIGHT, -135.0, 30.0}
#define FRONT_LEFT_WIDE {SULFUR_AUDIO_CHANNEL_FRONT_LEFT_WIDE, 60.0, 0.0}
#define FRONT_RIGHT_WIDE {SULFUR_AUDIO_CHANNEL_FRONT_RIGHT_WIDE, -60.0, 0.0}
#define TOP_SIDE_LEFT {SULFUR_AUDIO_CHANNEL_TOP_SIDE_LEFT, 90.0, 30.0}
#define TOP_SIDE_RIGHT {SULFUR_AUDIO_CHANNEL_TOP_SIDE_RIGHT, -90.0, 30.0}
#define TOP_CENTER {SULFUR_AUDIO_CHANNEL_TOP_CENTER, 0.0, 90.0}
#define BOTTOM_FRONT_LEFT {SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_LEFT, 45.0, -30.0}
#define BOTTOM_FRONT_RIGHT {SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_RIGHT, -45.0, -30.0}

static const standard_layout_speakers standard_layouts[] = {
    {SULFUR_AUDIO_LAYOUT_MONO, 1U, {CENTER}},
    {SULFUR_AUDIO_LAYOUT_STEREO, 2U, {LEFT_FRONT, RIGHT_FRONT}},
    {SULFUR_AUDIO_LAYOUT_3_1_2,
     6U,
     {LEFT_FRONT, RIGHT_FRONT, CENTER, LOW_FREQUENCY, {SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT, 45.0, 30.0},
      {SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT, -45.0, 30.0}}},
    {SULFUR_AUDIO_LAYOUT_5_1,
     6U,
     {LEFT_FRONT, RIGHT_FRONT, CENTER, LOW_FREQUENCY, {SULFUR_AUDIO_CHANNEL_SIDE_LEFT, 110.0, 0.0},
      {SULFUR_AUDIO_CHANNEL_SIDE_RIGHT, -110.0, 0.0}}},
    {SULFUR_AUDIO_LAYOUT_5_1_2,
     8U,
     {LEFT_FRONT, RIGHT_FRONT, CENTER, LOW_FREQUENCY, {SULFUR_AUDIO_CHANNEL_SIDE_LEFT, 110.0, 0.0},
      {SULFUR_AUDIO_CHANNEL_SIDE_RIGHT, -110.0, 0.0}, {SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT, 30.0, 30.0},
      {SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT, -30.0, 30.0}}},
    {SULFUR_AUDIO_LAYOUT_5_1_4,
     10U,
     {LEFT_FRONT, RIGHT_FRONT, CENTER, LOW_FREQUENCY, {SULFUR_AUDIO_CHANNEL_SIDE_LEFT, 110.0, 0.0},
      {SULFUR_AUDIO_CHANNEL_SIDE_RIGHT, -110.0, 0.0}, {SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT, 30.0, 30.0},
      {SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT, -30.0, 30.0}, {SULFUR_AUDIO_CHANNEL_TOP_BACK_LEFT, 110.0, 30.0},
      {SULFUR_AUDIO_CHANNEL_TOP_BACK_RIGHT, -110.0, 30.0}}},
    {SULFUR_AUDIO_LAYOUT_7_1,
     8U,
     {LEFT_FRONT, RIGHT_FRONT, CENTER, LOW_FREQUENCY, {SULFUR_AUDIO_CHANNEL_SIDE_LEFT, 90.0, 0.0},
      {SULFUR_AUDIO_CHANNEL_SIDE_RIGHT, -90.0, 0.0}, {SULFUR_AUDIO_CHANNEL_BACK_LEFT, 135.0, 0.0},
      {SULFUR_AUDIO_CHANNEL_BACK_RIGHT, -135.0, 0.0}}},
    {SULFUR_AUDIO_LAYOUT_7_1_2,
     10U,
     {LEFT_FRONT, RIGHT_FRONT, CENTER, LOW_FREQUENCY, {SULFUR_AUDIO_CHANNEL_SIDE_LEFT, 90.0, 0.0},
      {SULFUR_AUDIO_CHANNEL_SIDE_RIGHT, -90.0, 0.0}, {SULFUR_AUDIO_CHANNEL_BACK_LEFT, 135.0, 0.0},
      {SULFUR_AUDIO_CHANNEL_BACK_RIGHT, -135.0, 0.0}, {SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT, 45.0, 30.0},
      {SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT, -45.0, 30.0}}},
    {SULFUR_AUDIO_LAYOUT_7_1_4,
     12U,
     {LEFT_FRONT, RIGHT_FRONT, CENTER, LOW_FREQUENCY, {SULFUR_AUDIO_CHANNEL_SIDE_LEFT, 90.0, 0.0},
      {SULFUR_AUDIO_CHANNEL_SIDE_RIGHT, -90.0, 0.0}, {SULFUR_AUDIO_CHANNEL_BACK_LEFT, 135.0, 0.0},
      {SULFUR_AUDIO_CHANNEL_BACK_RIGHT, -135.0, 0.0}, {SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT, 45.0, 30.0},
      {SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT, -45.0, 30.0}, {SULFUR_AUDIO_CHANNEL_TOP_BACK_LEFT, 135.0, 30.0},
      {SULFUR_AUDIO_CHANNEL_TOP_BACK_RIGHT, -135.0, 30.0}}},
    {SULFUR_AUDIO_LAYOUT_9_1_6,
     16U,
     {FRONT_LEFT_WIDE, FRONT_RIGHT_WIDE, CENTER, LOW_FREQUENCY, BACK_LEFT_135, BACK_RIGHT_135, LEFT_FRONT,
      RIGHT_FRONT, SIDE_LEFT_90, SIDE_RIGHT_90, TOP_FRONT_LEFT_45, TOP_FRONT_RIGHT_45, TOP_BACK_LEFT_135,
      TOP_BACK_RIGHT_135, TOP_SIDE_LEFT, TOP_SIDE_RIGHT}},
    {SULFUR_AUDIO_LAYOUT_7_1_5_4,
     17U,
     {LEFT_FRONT, RIGHT_FRONT, CENTER, LOW_FREQUENCY, SIDE_LEFT_90, SIDE_RIGHT_90, BACK_LEFT_135, BACK_RIGHT_135,
      TOP_FRONT_LEFT_45, TOP_FRONT_RIGHT_45, TOP_CENTER, TOP_BACK_LEFT_135, TOP_BACK_RIGHT_135, BOTTOM_FRONT_LEFT,
      BOTTOM_FRONT_RIGHT, {SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_LEFT, 135.0, -30.0},
      {SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_RIGHT, -135.0, -30.0}}},
    {SULFUR_AUDIO_LAYOUT_22_2,
     24U,
     {FRONT_LEFT_WIDE, FRONT_RIGHT_WIDE, CENTER, LOW_FREQUENCY, BACK_LEFT_135, BACK_RIGHT_135, LEFT_FRONT,
      RIGHT_FRONT, {SULFUR_AUDIO_CHANNEL_BACK_CENTER, 180.0, 0.0}, {SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY_2, 0.0, 0.0},
      SIDE_LEFT_90, SIDE_RIGHT_90, TOP_FRONT_LEFT_45, TOP_FRONT_RIGHT_45,
      {SULFUR_AUDIO_CHANNEL_TOP_FRONT_CENTER, 0.0, 30.0}, TOP_CENTER, TOP_BACK_LEFT_135, TOP_BACK_RIGHT_135,
      TOP_SIDE_LEFT, TOP_SIDE_RIGHT, {SULFUR_AUDIO_CHANNEL_TOP_BACK_CENTER, 180.0, 30.0},
      {SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_CENTER, 0.0, -30.0}, BOTTOM_FRONT_LEFT, BOTTOM_FRONT_RIGHT}},
};

static const sulfur_audio_speaker nominal_directions[] = {
    LEFT_FRONT,
    RIGHT_FRONT,
    CENTER,
    LOW_FREQUENCY,
    {SULFUR_AUDIO_CHANNEL_BACK_LEFT, 135.0, 0.0},
    {SULFUR_AUDIO_CHANNEL_BACK_RIGHT, -135.0, 0.0},
    {SULFUR_AUDIO_CHANNEL_FRONT_LEFT_OF_CENTER, 15.0, 0.0},
    {SULFUR_AUDIO_CHANNEL_FRONT_RIGHT_OF_CENTER, -15.0, 0.0},
    {SULFUR_AUDIO_CHANNEL_BACK_CENTER, 180.0, 0.0},
    {SULFUR_AUDIO_CHANNEL_SIDE_LEFT, 90.0, 0.0},
    {SULFUR_AUDIO_CHANNEL_SIDE_RIGHT, -90.0, 0.0},
    {SULFUR_AUDIO_CHANNEL_TOP_CENTER, 0.0, 90.0},
    {SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT, 45.0, 30.0},
    {SULFUR_AUDIO_CHANNEL_TOP_FRONT_CENTER, 0.0, 30.0},
    {SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT, -45.0, 30.0},
    {SULFUR_AUDIO_CHANNEL_TOP_BACK_LEFT, 135.0, 30.0},
    {SULFUR_AUDIO_CHANNEL_TOP_BACK_CENTER, 180.0, 30.0},
    {SULFUR_AUDIO_CHANNEL_TOP_BACK_RIGHT, -135.0, 30.0},
    {SULFUR_AUDIO_CHANNEL_FRONT_LEFT_WIDE, 60.0, 0.0},
    {SULFUR_AUDIO_CHANNEL_FRONT_RIGHT_WIDE, -60.0, 0.0},
    {SULFUR_AUDIO_CHANNEL_TOP_SIDE_LEFT, 90.0, 30.0},
    {SULFUR_AUDIO_CHANNEL_TOP_SIDE_RIGHT, -90.0, 30.0},
    {SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY_2, 0.0, 0.0},
    {SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_CENTER, 0.0, -30.0},
    BOTTOM_FRONT_LEFT,
    BOTTOM_FRONT_RIGHT,
    {SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_LEFT, 135.0, -30.0},
    {SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_RIGHT, -135.0, -30.0},
};

static const size_t standard_layout_count = sizeof(standard_layouts) / sizeof(standard_layouts[0]);
static const size_t nominal_direction_count = sizeof(nominal_directions) / sizeof(nominal_directions[0]);

static void copy_standard(const standard_layout_speakers *standard, sulfur_audio_layout *layout)
{
    memset(layout, 0, sizeof(*layout));
    layout->speaker_count = standard->speaker_count;
    memcpy(layout->speakers, standard->speakers, standard->speaker_count * sizeof(standard->speakers[0]));
}

sulfur_status sulfur_audio_layout_get_standard(sulfur_audio_standard_layout standard, sulfur_audio_layout *layout)
{
    if (layout == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < standard_layout_count; index++) {
        if (standard_layouts[index].standard == standard) {
            copy_standard(&standard_layouts[index], layout);
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static bool standard_has_channel(const standard_layout_speakers *standard, sulfur_audio_channel channel,
                                 const sulfur_audio_speaker **speaker)
{
    for (uint32_t index = 0U; index < standard->speaker_count; index++) {
        if (standard->speakers[index].channel == channel) {
            *speaker = &standard->speakers[index];
            return true;
        }
    }
    return false;
}

static const standard_layout_speakers *standard_with_same_channels(const sulfur_audio_format *format)
{
    for (size_t index = 0U; index < standard_layout_count; index++) {
        const standard_layout_speakers *standard = &standard_layouts[index];
        if (standard->speaker_count != format->channel_count) {
            continue;
        }
        bool every_channel_present = true;
        for (uint32_t channel = 0U; channel < format->channel_count && every_channel_present; channel++) {
            const sulfur_audio_speaker *speaker = NULL;
            every_channel_present = standard_has_channel(standard, format->channels[channel], &speaker);
        }
        if (every_channel_present) {
            return standard;
        }
    }
    return NULL;
}

static const sulfur_audio_speaker *nominal_direction(sulfur_audio_channel channel)
{
    for (size_t index = 0U; index < nominal_direction_count; index++) {
        if (nominal_directions[index].channel == channel) {
            return &nominal_directions[index];
        }
    }
    return NULL;
}

sulfur_status sulfur_audio_layout_from_format(const sulfur_audio_format *format, sulfur_audio_layout *layout)
{
    if (layout == NULL || sulfur_audio_format_validate(format) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const standard_layout_speakers *standard = standard_with_same_channels(format);
    sulfur_audio_layout converted = {.speaker_count = format->channel_count};
    for (uint32_t channel = 0U; channel < format->channel_count; channel++) {
        const sulfur_audio_speaker *speaker = NULL;
        if (standard == NULL || !standard_has_channel(standard, format->channels[channel], &speaker)) {
            speaker = nominal_direction(format->channels[channel]);
        }
        if (speaker == NULL) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        converted.speakers[channel] = *speaker;
    }
    *layout = converted;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_audio_layout_is_low_frequency(const sulfur_audio_speaker *speaker)
{
    return speaker != NULL && (speaker->channel == SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY ||
                               speaker->channel == SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY_2);
}

sulfur_status sulfur_audio_layout_validate(const sulfur_audio_layout *layout)
{
    if (layout == NULL || layout->speaker_count == 0U || layout->speaker_count > SULFUR_AUDIO_MAX_CHANNELS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool seen[SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_RIGHT + 1] = {0};
    for (uint32_t index = 0U; index < layout->speaker_count; index++) {
        const sulfur_audio_speaker *speaker = &layout->speakers[index];
        if (speaker->channel <= SULFUR_AUDIO_CHANNEL_UNPOSITIONED ||
            speaker->channel > SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_RIGHT || seen[speaker->channel] ||
            !isfinite(speaker->azimuth_degrees) || !isfinite(speaker->elevation_degrees) ||
            speaker->elevation_degrees < -90.0 || speaker->elevation_degrees > 90.0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        seen[speaker->channel] = true;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_layout_fill_format(const sulfur_audio_layout *layout, sulfur_audio_format *format)
{
    if (format == NULL || sulfur_audio_layout_validate(layout) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    format->channel_count = layout->speaker_count;
    for (uint32_t index = 0U; index < layout->speaker_count; index++) {
        format->channels[index] = layout->speakers[index].channel;
    }
    return SULFUR_STATUS_SUCCESS;
}

enum { LAYER_TOLERANCE_DEGREES = 10 };

typedef struct layer_speaker {
    uint32_t index;
    double azimuth;
} layer_speaker;

typedef struct speaker_layer {
    double elevation;
    uint32_t first;
    uint32_t count;
} speaker_layer;

static double wrap_half_turn(double degrees)
{
    return sulfur_math_rad_to_deg_f64(sulfur_math_wrap_angle_f64(sulfur_math_deg_to_rad_f64(degrees)));
}

static double wrap_full_turn(double degrees)
{
    double wrapped = fmod(degrees, 360.0);
    return wrapped < 0.0 ? wrapped + 360.0 : wrapped;
}

static void pan_pair(layer_speaker first, layer_speaker second, double azimuth, double weight, float *gains)
{
    double first_x = cos(sulfur_math_deg_to_rad_f64(first.azimuth));
    double first_y = sin(sulfur_math_deg_to_rad_f64(first.azimuth));
    double second_x = cos(sulfur_math_deg_to_rad_f64(second.azimuth));
    double second_y = sin(sulfur_math_deg_to_rad_f64(second.azimuth));
    double source_x = cos(sulfur_math_deg_to_rad_f64(azimuth));
    double source_y = sin(sulfur_math_deg_to_rad_f64(azimuth));
    double determinant = first_x * second_y - second_x * first_y;
    double first_gain = 0.5;
    double second_gain = 0.5;
    if (fabs(determinant) > 1e-9) {
        first_gain = fmax((source_x * second_y - second_x * source_y) / determinant, 0.0);
        second_gain = fmax((first_x * source_y - source_x * first_y) / determinant, 0.0);
    } else {
        double span = wrap_full_turn(second.azimuth - first.azimuth);
        double fraction = span > 0.0 ? wrap_full_turn(azimuth - first.azimuth) / span : 0.5;
        first_gain = cos(fraction * SULFUR_MATH_PI_F64 / 2.0);
        second_gain = sin(fraction * SULFUR_MATH_PI_F64 / 2.0);
    }
    double power = sqrt(first_gain * first_gain + second_gain * second_gain);
    if (power <= 0.0) {
        first_gain = 1.0;
        power = 1.0;
    }
    gains[first.index] += (float)(weight * first_gain / power);
    gains[second.index] += (float)(weight * second_gain / power);
}

static void sort_by_azimuth(layer_speaker *speakers, uint32_t count)
{
    for (uint32_t index = 1U; index < count; index++) {
        layer_speaker moving = speakers[index];
        uint32_t position = index;
        while (position > 0U && speakers[position - 1U].azimuth > moving.azimuth) {
            speakers[position] = speakers[position - 1U];
            position--;
        }
        speakers[position] = moving;
    }
}

static double clamp_to_arc(double azimuth, double arc_start, double arc_length)
{
    double offset = wrap_full_turn(azimuth - arc_start);
    if (offset <= arc_length) {
        return azimuth;
    }
    double mirrored = 180.0 - azimuth;
    double mirrored_offset = wrap_full_turn(mirrored - arc_start);
    if (mirrored_offset <= arc_length) {
        return mirrored;
    }
    double past_end = offset - arc_length;
    double before_start = 360.0 - offset;
    return past_end < before_start ? arc_start + arc_length : arc_start;
}

static void pan_layer(layer_speaker *speakers, uint32_t count, double azimuth, double weight, float *gains)
{
    if (count == 1U) {
        gains[speakers[0].index] += (float)weight;
        return;
    }
    sort_by_azimuth(speakers, count);
    uint32_t widest_gap_end = 0U;
    double widest_gap = speakers[0].azimuth + 360.0 - speakers[count - 1U].azimuth;
    for (uint32_t index = 1U; index < count; index++) {
        double gap = speakers[index].azimuth - speakers[index - 1U].azimuth;
        if (gap > widest_gap) {
            widest_gap = gap;
            widest_gap_end = index;
        }
    }
    if (widest_gap >= 180.0) {
        double arc_start = speakers[widest_gap_end].azimuth;
        azimuth = clamp_to_arc(azimuth, arc_start, 360.0 - widest_gap);
    }
    double source_offset = wrap_full_turn(azimuth - speakers[widest_gap_end].azimuth);
    for (uint32_t step = 0U; step < count; step++) {
        layer_speaker first = speakers[(widest_gap_end + step) % count];
        layer_speaker second = speakers[(widest_gap_end + step + 1U) % count];
        double first_offset = wrap_full_turn(first.azimuth - speakers[widest_gap_end].azimuth);
        double second_offset = step + 1U == count ? 360.0
                                                  : wrap_full_turn(second.azimuth - speakers[widest_gap_end].azimuth);
        if (source_offset >= first_offset && source_offset <= second_offset) {
            pan_pair(first, second, azimuth, weight, gains);
            return;
        }
    }
    gains[speakers[widest_gap_end].index] += (float)weight;
}

enum {
    FRONTAL_LAYER_HALF_WIDTH_DEGREES = 45,
    POLAR_LAYER_DEGREES = 80,
};

static bool frontal_layer(const layer_speaker *speakers, const speaker_layer *layer)
{
    if (fabs(layer->elevation) >= POLAR_LAYER_DEGREES) {
        return false;
    }
    if (layer->count == 1U) {
        return true;
    }
    double sorted[SULFUR_AUDIO_MAX_CHANNELS];
    for (uint32_t index = 0U; index < layer->count; index++) {
        double azimuth = speakers[layer->first + index].azimuth;
        uint32_t position = index;
        while (position > 0U && sorted[position - 1U] > azimuth) {
            sorted[position] = sorted[position - 1U];
            position--;
        }
        sorted[position] = azimuth;
    }
    double widest_gap = sorted[0] + 360.0 - sorted[layer->count - 1U];
    for (uint32_t index = 1U; index < layer->count; index++) {
        widest_gap = fmax(widest_gap, sorted[index] - sorted[index - 1U]);
    }
    return widest_gap >= 180.0;
}

static double toward_complete_layer(const layer_speaker *speakers, const speaker_layer *layers, uint32_t layer_count,
                                    double azimuth, double elevation)
{
    uint32_t main = 0U;
    for (uint32_t index = 1U; index < layer_count; index++) {
        if (fabs(layers[index].elevation) < fabs(layers[main].elevation)) {
            main = index;
        }
    }
    uint32_t outer = main;
    uint32_t neighbour = main;
    if (elevation > layers[main].elevation && main + 1U < layer_count) {
        outer = main + 1U;
        while (outer + 1U < layer_count && layers[outer].elevation < elevation) {
            outer++;
        }
        neighbour = outer - 1U;
    } else if (elevation < layers[main].elevation && main > 0U) {
        outer = main - 1U;
        while (outer > 0U && layers[outer].elevation > elevation) {
            outer--;
        }
        neighbour = outer + 1U;
    }
    if (outer == main || !frontal_layer(speakers, &layers[outer])) {
        return elevation;
    }
    double off_front = fabs(azimuth) - FRONTAL_LAYER_HALF_WIDTH_DEGREES;
    if (off_front <= 0.0) {
        return elevation;
    }
    double share = off_front / (180.0 - FRONTAL_LAYER_HALF_WIDTH_DEGREES);
    return elevation + (layers[neighbour].elevation - elevation) * share;
}

sulfur_status sulfur_audio_layout_pan(const sulfur_audio_layout *layout, double azimuth_degrees,
                                      double elevation_degrees, float gains[SULFUR_AUDIO_MAX_CHANNELS])
{
    if (gains == NULL || sulfur_audio_layout_validate(layout) != SULFUR_STATUS_SUCCESS ||
        !isfinite(azimuth_degrees) || !isfinite(elevation_degrees)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t index = 0U; index < layout->speaker_count; index++) {
        gains[index] = 0.0f;
    }
    layer_speaker by_elevation[SULFUR_AUDIO_MAX_CHANNELS];
    double elevations[SULFUR_AUDIO_MAX_CHANNELS];
    uint32_t directional_count = 0U;
    for (uint32_t index = 0U; index < layout->speaker_count; index++) {
        const sulfur_audio_speaker *speaker = &layout->speakers[index];
        if (sulfur_audio_layout_is_low_frequency(speaker)) {
            continue;
        }
        uint32_t position = directional_count++;
        while (position > 0U && elevations[position - 1U] > speaker->elevation_degrees) {
            by_elevation[position] = by_elevation[position - 1U];
            elevations[position] = elevations[position - 1U];
            position--;
        }
        by_elevation[position] = (layer_speaker){index, wrap_half_turn(speaker->azimuth_degrees)};
        elevations[position] = speaker->elevation_degrees;
    }
    if (directional_count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    speaker_layer layers[SULFUR_AUDIO_MAX_CHANNELS];
    uint32_t layer_count = 0U;
    for (uint32_t index = 0U; index < directional_count; index++) {
        speaker_layer *current = layer_count > 0U ? &layers[layer_count - 1U] : NULL;
        if (current != NULL && elevations[index] - elevations[current->first] <= LAYER_TOLERANCE_DEGREES) {
            current->count++;
            current->elevation += (elevations[index] - current->elevation) / current->count;
        } else {
            layers[layer_count++] = (speaker_layer){elevations[index], index, 1U};
        }
    }
    double azimuth = wrap_half_turn(azimuth_degrees);
    double elevation = toward_complete_layer(by_elevation, layers, layer_count, azimuth,
                                             fmin(fmax(elevation_degrees, -90.0), 90.0));
    if (elevation <= layers[0].elevation || layer_count == 1U) {
        pan_layer(&by_elevation[layers[0].first], layers[0].count, azimuth, 1.0, gains);
        return SULFUR_STATUS_SUCCESS;
    }
    const speaker_layer *top = &layers[layer_count - 1U];
    if (elevation >= top->elevation) {
        pan_layer(&by_elevation[top->first], top->count, azimuth, 1.0, gains);
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t lower = 0U;
    while (layers[lower + 1U].elevation < elevation) {
        lower++;
    }
    double fraction = (elevation - layers[lower].elevation) / (layers[lower + 1U].elevation - layers[lower].elevation);
    pan_layer(&by_elevation[layers[lower].first], layers[lower].count, azimuth,
              cos(fraction * SULFUR_MATH_PI_F64 / 2.0), gains);
    pan_layer(&by_elevation[layers[lower + 1U].first], layers[lower + 1U].count, azimuth,
              sin(fraction * SULFUR_MATH_PI_F64 / 2.0), gains);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_vec3d front_left_up(double azimuth_degrees, double elevation_degrees, double radius)
{
    double azimuth = sulfur_math_deg_to_rad_f64(azimuth_degrees);
    double elevation = sulfur_math_deg_to_rad_f64(elevation_degrees);
    return sulfur_vec3d_make(radius * cos(elevation) * cos(azimuth), radius * cos(elevation) * sin(azimuth),
                             radius * sin(elevation));
}

static void pan_by_distance(const sulfur_audio_layout *layout, sulfur_vec3d source, float *gains)
{
    for (uint32_t index = 0U; index < layout->speaker_count; index++) {
        const sulfur_audio_speaker *speaker = &layout->speakers[index];
        gains[index] = 0.0f;
        if (!sulfur_audio_layout_is_low_frequency(speaker)) {
            sulfur_vec3d position = front_left_up(speaker->azimuth_degrees, speaker->elevation_degrees, 1.0);
            gains[index] = (float)(1.0 / sulfur_vec3d_distance(source, position));
        }
    }
}

static void normalize_power(float *gains, uint32_t count)
{
    double power = 0.0;
    for (uint32_t index = 0U; index < count; index++) {
        power += (double)gains[index] * gains[index];
    }
    if (power <= 0.0) {
        return;
    }
    double scale = 1.0 / sqrt(power);
    for (uint32_t index = 0U; index < count; index++) {
        gains[index] = (float)(gains[index] * scale);
    }
}

sulfur_status sulfur_audio_layout_pan_position(const sulfur_audio_layout *layout, const sulfur_audio_polar *position,
                                               float gains[SULFUR_AUDIO_MAX_CHANNELS])
{
    if (position == NULL || !isfinite(position->distance) || position->distance < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status =
        sulfur_audio_layout_pan(layout, position->azimuth_degrees, position->elevation_degrees, gains);
    double distance = position->distance;
    if (status != SULFUR_STATUS_SUCCESS || distance >= 1.0) {
        return status;
    }
    double distance_panning_radius = 0.8;
    double distance_panning_share = 0.5 * (1.0 - distance) / 0.1;
    if (distance < 0.5) {
        distance_panning_radius = 0.0;
        distance_panning_share = 1.0 - distance;
    } else if (distance < 0.9) {
        distance_panning_radius = 2.0 * distance - 1.0;
        distance_panning_share = 0.5;
    }
    float by_distance[SULFUR_AUDIO_MAX_CHANNELS];
    pan_by_distance(layout,
                    front_left_up(position->azimuth_degrees, position->elevation_degrees, distance_panning_radius),
                    by_distance);
    normalize_power(by_distance, layout->speaker_count);
    double direction_weight = sqrt(1.0 - distance_panning_share);
    double distance_weight = sqrt(distance_panning_share);
    for (uint32_t index = 0U; index < layout->speaker_count; index++) {
        gains[index] = (float)(direction_weight * gains[index] + distance_weight * by_distance[index]);
    }
    normalize_power(gains, layout->speaker_count);
    return SULFUR_STATUS_SUCCESS;
}

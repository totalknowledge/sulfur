#include <sulfur/audio.h>

#include <math.h>
#include <string.h>

typedef struct standard_layout_speakers {
    sulfur_audio_standard_layout standard;
    uint32_t speaker_count;
    sulfur_audio_speaker speakers[12];
} standard_layout_speakers;

#define LEFT_FRONT {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, 30.0, 0.0}
#define RIGHT_FRONT {SULFUR_AUDIO_CHANNEL_FRONT_RIGHT, -30.0, 0.0}
#define CENTER {SULFUR_AUDIO_CHANNEL_FRONT_CENTER, 0.0, 0.0}
#define LOW_FREQUENCY {SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY, 0.0, 0.0}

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
    bool seen[SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY_2 + 1] = {0};
    for (uint32_t index = 0U; index < layout->speaker_count; index++) {
        const sulfur_audio_speaker *speaker = &layout->speakers[index];
        if (speaker->channel <= SULFUR_AUDIO_CHANNEL_UNPOSITIONED ||
            speaker->channel > SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY_2 || seen[speaker->channel] ||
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

#include <sulfur/audio.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    SYNTH_CHUNK_FRAMES = 256,
    MIDI_CHANNELS = 16,
    PERCUSSION_CHANNEL = 9,
    PITCH_BEND_CENTER = 8192,
};

static const float synth_master_gain = 0.25f;
static const float pitch_bend_range_semitones = 2.0f;

typedef enum waveform {
    WAVEFORM_SINE,
    WAVEFORM_TRIANGLE,
    WAVEFORM_SAW,
    WAVEFORM_SQUARE,
    WAVEFORM_NOISE,
} waveform;

typedef struct instrument {
    waveform wave;
    float attack_seconds;
    float decay_seconds;
    float sustain_level;
    float release_seconds;
    float gain;
} instrument;

static const instrument melodic_families[16] = {
    {WAVEFORM_TRIANGLE, 0.002f, 1.5f, 0.0f, 0.3f, 1.0f},
    {WAVEFORM_SINE, 0.001f, 0.8f, 0.0f, 0.3f, 1.0f},
    {WAVEFORM_SQUARE, 0.01f, 0.05f, 0.9f, 0.05f, 0.5f},
    {WAVEFORM_SAW, 0.002f, 1.2f, 0.0f, 0.2f, 0.6f},
    {WAVEFORM_TRIANGLE, 0.005f, 0.6f, 0.5f, 0.1f, 1.2f},
    {WAVEFORM_SAW, 0.08f, 0.2f, 0.8f, 0.3f, 0.5f},
    {WAVEFORM_SAW, 0.1f, 0.3f, 0.8f, 0.4f, 0.5f},
    {WAVEFORM_SAW, 0.03f, 0.1f, 0.8f, 0.1f, 0.5f},
    {WAVEFORM_SQUARE, 0.03f, 0.1f, 0.8f, 0.1f, 0.4f},
    {WAVEFORM_SINE, 0.05f, 0.1f, 0.9f, 0.15f, 1.0f},
    {WAVEFORM_SQUARE, 0.005f, 0.1f, 0.8f, 0.1f, 0.4f},
    {WAVEFORM_SAW, 0.3f, 0.5f, 0.7f, 0.8f, 0.4f},
    {WAVEFORM_TRIANGLE, 0.2f, 0.5f, 0.6f, 0.6f, 0.8f},
    {WAVEFORM_TRIANGLE, 0.002f, 0.9f, 0.0f, 0.2f, 1.0f},
    {WAVEFORM_SINE, 0.001f, 0.4f, 0.0f, 0.1f, 1.0f},
    {WAVEFORM_NOISE, 0.01f, 0.5f, 0.0f, 0.2f, 0.4f},
};

typedef struct percussion {
    instrument sound;
    float frequency;
} percussion;

typedef struct synth_event {
    uint64_t frame;
    uint8_t status;
    uint8_t data1;
    uint8_t data2;
} synth_event;

typedef struct synth_channel {
    uint8_t program;
    float volume;
    float expression;
    float pan;
    float bend_semitones;
    bool sustain;
} synth_channel;

typedef struct synth_voice {
    bool active;
    bool released;
    bool sustained;
    uint8_t channel;
    uint8_t note;
    float amplitude;
    float release_level;
    float frequency;
    instrument sound;
    double phase;
    uint64_t age;
    uint64_t release_age;
    uint64_t serial;
} synth_voice;

struct sulfur_audio_synth {
    sulfur_audio_format format;
    synth_voice *voices;
    size_t voice_count;
    synth_event *events;
    size_t event_capacity;
    size_t first_event;
    size_t event_count;
    synth_channel channels[MIDI_CHANNELS];
    sulfur_audio_buffer *mix;
    sulfur_audio_buffer_view mix_view;
    float channel_left_gain[SULFUR_AUDIO_MAX_CHANNELS];
    float channel_right_gain[SULFUR_AUDIO_MAX_CHANNELS];
    uint64_t next;
    uint64_t serial;
    uint32_t noise_state;
};

static percussion percussion_for(uint8_t note)
{
    if (note == 35U || note == 36U) {
        return (percussion){{WAVEFORM_SINE, 0.001f, 0.25f, 0.0f, 0.05f, 2.0f}, 55.0f};
    }
    if (note == 38U || note == 40U) {
        return (percussion){{WAVEFORM_NOISE, 0.001f, 0.18f, 0.0f, 0.05f, 1.0f}, 0.0f};
    }
    if (note == 42U || note == 44U) {
        return (percussion){{WAVEFORM_NOISE, 0.001f, 0.05f, 0.0f, 0.02f, 0.5f}, 0.0f};
    }
    if (note == 46U) {
        return (percussion){{WAVEFORM_NOISE, 0.001f, 0.3f, 0.0f, 0.1f, 0.5f}, 0.0f};
    }
    if (note >= 41U && note <= 50U) {
        return (percussion){{WAVEFORM_SINE, 0.001f, 0.3f, 0.0f, 0.05f, 1.5f},
                            440.0f * powf(2.0f, ((float)note - 69.0f) / 12.0f)};
    }
    if (note == 49U || note == 51U || note == 52U || note == 55U || note == 57U || note == 59U) {
        return (percussion){{WAVEFORM_NOISE, 0.001f, 1.0f, 0.0f, 0.3f, 0.4f}, 0.0f};
    }
    return (percussion){{WAVEFORM_NOISE, 0.001f, 0.15f, 0.0f, 0.05f, 0.6f}, 0.0f};
}

static void reset_channels(sulfur_audio_synth *synth)
{
    for (size_t channel = 0U; channel < MIDI_CHANNELS; channel++) {
        synth->channels[channel] = (synth_channel){.volume = 100.0f / 127.0f, .expression = 1.0f, .pan = 0.5f};
    }
}

static void assign_channel_gains(sulfur_audio_synth *synth)
{
    for (uint32_t channel = 0U; channel < synth->format.channel_count; channel++) {
        sulfur_audio_channel position = synth->format.channels[channel];
        float left = 0.5f;
        float right = 0.5f;
        if (synth->format.channel_count == 1U) {
            left = 0.70710678f;
            right = 0.70710678f;
        } else if (position == SULFUR_AUDIO_CHANNEL_FRONT_LEFT) {
            left = 1.0f;
            right = 0.0f;
        } else if (position == SULFUR_AUDIO_CHANNEL_FRONT_RIGHT) {
            left = 0.0f;
            right = 1.0f;
        }
        synth->channel_left_gain[channel] = left;
        synth->channel_right_gain[channel] = right;
    }
}

sulfur_status sulfur_audio_synth_create(const sulfur_audio_format *format, size_t voice_count, size_t event_capacity,
                                        sulfur_audio_synth **synth)
{
    if (synth != NULL) {
        *synth = NULL;
    }
    if (format == NULL || synth == NULL || voice_count == 0U || event_capacity == 0U ||
        sulfur_audio_format_validate(format) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_synth *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->voices = calloc(voice_count, sizeof(*created->voices));
    created->events = created->voices == NULL ? NULL : calloc(event_capacity, sizeof(*created->events));
    sulfur_audio_format mix_format = *format;
    mix_format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    mix_format.layout = SULFUR_AUDIO_PLANAR;
    sulfur_status status = created->events == NULL
                               ? SULFUR_STATUS_ALLOCATION_FAILED
                               : sulfur_audio_buffer_create(&mix_format, SYNTH_CHUNK_FRAMES, &created->mix);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created->events);
        free(created->voices);
        free(created);
        return status;
    }
    sulfur_audio_buffer_get_view(created->mix, &created->mix_view);
    created->format = *format;
    created->voice_count = voice_count;
    created->event_capacity = event_capacity;
    assign_channel_gains(created);
    sulfur_audio_synth_reset(created);
    *synth = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_synth_destroy(sulfur_audio_synth *synth)
{
    if (synth == NULL) {
        return;
    }
    sulfur_audio_buffer_destroy(synth->mix);
    free(synth->events);
    free(synth->voices);
    free(synth);
}

sulfur_status sulfur_audio_synth_reset(sulfur_audio_synth *synth)
{
    if (synth == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    memset(synth->voices, 0, synth->voice_count * sizeof(*synth->voices));
    reset_channels(synth);
    synth->first_event = 0U;
    synth->event_count = 0U;
    synth->next = 0U;
    synth->serial = 0U;
    synth->noise_state = 0x12345678U;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_synth_send(sulfur_audio_synth *synth, uint64_t frame, uint8_t status, uint8_t data1,
                                      uint8_t data2)
{
    if (synth == NULL || status < 0x80U || data1 >= 0x80U || data2 >= 0x80U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status >= 0xF0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (synth->event_count > 0U) {
        size_t last = (synth->first_event + synth->event_count - 1U) % synth->event_capacity;
        if (frame < synth->events[last].frame) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    if (synth->event_count == synth->event_capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    size_t slot = (synth->first_event + synth->event_count) % synth->event_capacity;
    synth->events[slot] = (synth_event){.frame = frame, .status = status, .data1 = data1, .data2 = data2};
    synth->event_count++;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_synth_active_voices(const sulfur_audio_synth *synth, size_t *count)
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

static float envelope_level(const sulfur_audio_synth *synth, const synth_voice *voice, bool *finished)
{
    float rate = (float)synth->format.sample_rate;
    const instrument *sound = &voice->sound;
    if (voice->released) {
        float elapsed = (float)voice->release_age / rate;
        float level = voice->release_level * (1.0f - elapsed / sound->release_seconds);
        *finished = level <= 0.0f;
        return level > 0.0f ? level : 0.0f;
    }
    float elapsed = (float)voice->age / rate;
    *finished = false;
    if (elapsed < sound->attack_seconds) {
        return elapsed / sound->attack_seconds;
    }
    elapsed -= sound->attack_seconds;
    if (elapsed < sound->decay_seconds) {
        return 1.0f - (1.0f - sound->sustain_level) * elapsed / sound->decay_seconds;
    }
    *finished = sound->sustain_level <= 0.0f;
    return sound->sustain_level;
}

static void release_voice(sulfur_audio_synth *synth, synth_voice *voice)
{
    bool finished = false;
    voice->release_level = envelope_level(synth, voice, &finished);
    voice->released = true;
    voice->sustained = false;
    voice->release_age = 0U;
}

static float voice_frequency(const sulfur_audio_synth *synth, const synth_voice *voice)
{
    float bend = synth->channels[voice->channel].bend_semitones;
    return voice->frequency * powf(2.0f, bend / 12.0f);
}

static synth_voice *claim_voice(sulfur_audio_synth *synth)
{
    synth_voice *chosen = NULL;
    for (size_t index = 0U; index < synth->voice_count; index++) {
        synth_voice *voice = &synth->voices[index];
        if (!voice->active) {
            return voice;
        }
        if (chosen == NULL || (voice->released && !chosen->released) ||
            (voice->released == chosen->released && voice->serial < chosen->serial)) {
            chosen = voice;
        }
    }
    return chosen;
}

static void start_note(sulfur_audio_synth *synth, uint8_t channel, uint8_t note, uint8_t velocity)
{
    synth_voice *voice = claim_voice(synth);
    instrument sound = melodic_families[synth->channels[channel].program / 8U];
    float frequency = 440.0f * powf(2.0f, ((float)note - 69.0f) / 12.0f);
    if (channel == PERCUSSION_CHANNEL) {
        percussion drum = percussion_for(note);
        sound = drum.sound;
        frequency = drum.frequency;
    }
    *voice = (synth_voice){
        .active = true,
        .channel = channel,
        .note = note,
        .amplitude = (float)velocity / 127.0f * sound.gain * synth_master_gain,
        .frequency = frequency,
        .sound = sound,
        .serial = ++synth->serial,
    };
}

static void stop_note(sulfur_audio_synth *synth, uint8_t channel, uint8_t note)
{
    for (size_t index = 0U; index < synth->voice_count; index++) {
        synth_voice *voice = &synth->voices[index];
        if (!voice->active || voice->released || voice->channel != channel || voice->note != note) {
            continue;
        }
        if (synth->channels[channel].sustain) {
            voice->sustained = true;
        } else {
            release_voice(synth, voice);
        }
    }
}

static void release_channel(sulfur_audio_synth *synth, uint8_t channel, bool sustained_only)
{
    for (size_t index = 0U; index < synth->voice_count; index++) {
        synth_voice *voice = &synth->voices[index];
        if (voice->active && !voice->released && voice->channel == channel && (!sustained_only || voice->sustained)) {
            release_voice(synth, voice);
        }
    }
}

static void control_change(sulfur_audio_synth *synth, uint8_t channel, uint8_t controller, uint8_t value)
{
    synth_channel *state = &synth->channels[channel];
    if (controller == 7U) {
        state->volume = (float)value / 127.0f;
    } else if (controller == 10U) {
        state->pan = (float)value / 127.0f;
    } else if (controller == 11U) {
        state->expression = (float)value / 127.0f;
    } else if (controller == 64U) {
        state->sustain = value >= 64U;
        if (!state->sustain) {
            release_channel(synth, channel, true);
        }
    } else if (controller == 120U) {
        for (size_t index = 0U; index < synth->voice_count; index++) {
            if (synth->voices[index].channel == channel) {
                synth->voices[index].active = false;
            }
        }
    } else if (controller == 121U) {
        uint8_t program = state->program;
        *state = (synth_channel){.volume = state->volume, .expression = 1.0f, .pan = state->pan,
                                 .program = program};
        release_channel(synth, channel, true);
    } else if (controller == 123U) {
        release_channel(synth, channel, false);
    }
}

static void apply_event(sulfur_audio_synth *synth, const synth_event *event)
{
    uint8_t channel = event->status & 0x0FU;
    switch (event->status & 0xF0U) {
    case 0x90U:
        if (event->data2 > 0U) {
            start_note(synth, channel, event->data1, event->data2);
            break;
        }
        stop_note(synth, channel, event->data1);
        break;
    case 0x80U:
        stop_note(synth, channel, event->data1);
        break;
    case 0xB0U:
        control_change(synth, channel, event->data1, event->data2);
        break;
    case 0xC0U:
        synth->channels[channel].program = event->data1;
        break;
    case 0xE0U: {
        int bend = (int)event->data1 | (int)event->data2 << 7;
        synth->channels[channel].bend_semitones =
            (float)(bend - PITCH_BEND_CENTER) / PITCH_BEND_CENTER * pitch_bend_range_semitones;
        break;
    }
    default:
        break;
    }
}

static void apply_events_before(sulfur_audio_synth *synth, uint64_t frame)
{
    while (synth->event_count > 0U && synth->events[synth->first_event].frame <= frame) {
        apply_event(synth, &synth->events[synth->first_event]);
        synth->first_event = (synth->first_event + 1U) % synth->event_capacity;
        synth->event_count--;
    }
}

static uint64_t next_event_frame(const sulfur_audio_synth *synth, uint64_t end)
{
    if (synth->event_count == 0U || synth->events[synth->first_event].frame >= end) {
        return end;
    }
    return synth->events[synth->first_event].frame;
}

static void age_voice(synth_voice *voice, uint64_t frames)
{
    voice->age += frames;
    if (voice->released) {
        voice->release_age += frames;
    }
}

static void skip_voices(sulfur_audio_synth *synth, uint64_t frames)
{
    for (size_t index = 0U; index < synth->voice_count; index++) {
        synth_voice *voice = &synth->voices[index];
        if (!voice->active) {
            continue;
        }
        double increment = voice_frequency(synth, voice) / synth->format.sample_rate;
        voice->phase = fmod(voice->phase + increment * (double)frames, 1.0);
        age_voice(voice, frames);
        bool finished = false;
        envelope_level(synth, voice, &finished);
        voice->active = !finished;
    }
}

static float next_noise(sulfur_audio_synth *synth)
{
    synth->noise_state = synth->noise_state * 1664525U + 1013904223U;
    return (float)(synth->noise_state >> 8U) / 8388608.0f - 1.0f;
}

static float wave_sample(sulfur_audio_synth *synth, waveform wave, double phase)
{
    switch (wave) {
    case WAVEFORM_SINE:
        return (float)sin(2.0 * 3.14159265358979323846 * phase);
    case WAVEFORM_TRIANGLE:
        return (float)(phase < 0.5 ? 4.0 * phase - 1.0 : 3.0 - 4.0 * phase);
    case WAVEFORM_SAW:
        return (float)(2.0 * phase - 1.0);
    case WAVEFORM_SQUARE:
        return phase < 0.5 ? 1.0f : -1.0f;
    case WAVEFORM_NOISE:
        return next_noise(synth);
    }
    return 0.0f;
}

static void render_voice(sulfur_audio_synth *synth, synth_voice *voice, size_t first_frame, size_t frames)
{
    const synth_channel *channel = &synth->channels[voice->channel];
    float loudness = voice->amplitude * channel->volume * channel->expression;
    float left = cosf(channel->pan * 1.57079633f) * loudness;
    float right = sinf(channel->pan * 1.57079633f) * loudness;
    double increment = voice_frequency(synth, voice) / synth->format.sample_rate;
    for (size_t frame = first_frame; frame < first_frame + frames; frame++) {
        bool finished = false;
        float level = envelope_level(synth, voice, &finished);
        if (finished) {
            voice->active = false;
            return;
        }
        float sample = wave_sample(synth, voice->sound.wave, voice->phase) * level;
        for (uint32_t output = 0U; output < synth->format.channel_count; output++) {
            float *plane = synth->mix_view.planes[output];
            plane[frame] += sample * (left * synth->channel_left_gain[output] + right * synth->channel_right_gain[output]);
        }
        voice->phase += increment;
        voice->phase -= floor(voice->phase);
        age_voice(voice, 1U);
    }
}

static void render_span(sulfur_audio_synth *synth, size_t first_frame, size_t frames)
{
    for (size_t index = 0U; index < synth->voice_count; index++) {
        if (synth->voices[index].active) {
            render_voice(synth, &synth->voices[index], first_frame, frames);
        }
    }
}

static bool matches_timeline(const sulfur_audio_synth *synth, const sulfur_audio_format *format)
{
    return format->sample_rate == synth->format.sample_rate && format->channel_count == synth->format.channel_count &&
           memcmp(format->channels, synth->format.channels, format->channel_count * sizeof(format->channels[0])) == 0;
}

sulfur_status sulfur_audio_synth_advance(sulfur_audio_synth *synth, uint64_t frame)
{
    if (synth == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (frame < synth->next) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    while (synth->next < frame) {
        apply_events_before(synth, synth->next);
        uint64_t boundary = next_event_frame(synth, frame);
        skip_voices(synth, boundary - synth->next);
        synth->next = boundary;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_synth_render(sulfur_audio_synth *synth, uint64_t frame,
                                        const sulfur_audio_buffer_view *destination)
{
    if (synth == NULL || destination == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(destination);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!matches_timeline(synth, &destination->format)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (frame < synth->next || destination->frames > UINT64_MAX - frame) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_audio_synth_advance(synth, frame);
    for (size_t done = 0U; done < destination->frames;) {
        size_t chunk = destination->frames - done < SYNTH_CHUNK_FRAMES ? destination->frames - done
                                                                         : SYNTH_CHUNK_FRAMES;
        sulfur_audio_buffer_view mix;
        sulfur_audio_buffer_view_slice(&synth->mix_view, 0U, chunk, &mix);
        sulfur_audio_buffer_view_silence(&mix);
        uint64_t chunk_end = synth->next + chunk;
        size_t offset = 0U;
        while (offset < chunk) {
            apply_events_before(synth, synth->next);
            uint64_t boundary = next_event_frame(synth, chunk_end);
            size_t span = (size_t)(boundary - synth->next);
            render_span(synth, offset, span);
            offset += span;
            synth->next = boundary;
        }
        sulfur_audio_buffer_view part;
        sulfur_audio_buffer_view_slice(destination, done, chunk, &part);
        sulfur_audio_buffer_view_convert(&mix, &part);
        done += chunk;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_synth_generate(void *synth, uint64_t frame, const sulfur_audio_buffer_view *destination,
                                          size_t *frames_generated)
{
    if (frames_generated != NULL) {
        *frames_generated = 0U;
    }
    if (frames_generated == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_synth_render(synth, frame, destination);
    if (status == SULFUR_STATUS_SUCCESS) {
        *frames_generated = destination->frames;
    }
    return status;
}

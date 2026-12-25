#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>

#include "audio_internal.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static const GUID wasapi_enumerator_class = {
    0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID wasapi_enumerator_iid = {
    0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID wasapi_client_iid = {
    0x1CB9AD4C, 0xDBFA, 0x4c32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
static const GUID wasapi_render_iid = {
    0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}};
static const GUID wasapi_capture_iid = {
    0xC8ADBD64, 0xE71E, 0x48a0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};
static const GUID wasapi_float_subtype = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
static const GUID wasapi_pcm_subtype = {
    0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
static const PROPERTYKEY wasapi_friendly_name = {
    {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};

typedef struct wasapi_endpoint {
    sulfur_audio_device_id id;
    wchar_t *endpoint;
    char name[128];
    char description[256];
    uint32_t directions;
} wasapi_endpoint;

typedef struct wasapi_state {
    wasapi_endpoint *devices;
    size_t count;
    size_t capacity;
} wasapi_state;

typedef struct wasapi_stream {
    sulfur_audio_format format;
    sulfur_audio_format client_format;
    sulfur_audio_device_id device;
    bool capture;
    sulfur_audio_render_fn render;
    sulfur_audio_capture_fn capture_fn;
    sulfur_audio_stream_lost_fn lost;
    void *target;
    HANDLE thread;
    HANDLE wake;
    HANDLE stop;
    HANDLE ready;
    atomic_bool running;
    atomic_bool started;
    sulfur_status open_status;
    void *scratch;
    size_t scratch_frames;
} wasapi_stream;

static uint64_t monotonic_ns(void)
{
    static LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    if (frequency.QuadPart == 0) {
        (void)QueryPerformanceFrequency(&frequency);
    }
    (void)QueryPerformanceCounter(&counter);
    if (frequency.QuadPart == 0) {
        return 0U;
    }
    return (uint64_t)((counter.QuadPart * 1000000000ULL) / (uint64_t)frequency.QuadPart);
}

static sulfur_status com_enter(bool *owned)
{
    HRESULT result = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (SUCCEEDED(result)) {
        *owned = true;
        return SULFUR_STATUS_SUCCESS;
    }
    *owned = false;
    return result == RPC_E_CHANGED_MODE ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INITIALIZATION_FAILED;
}

static void com_leave(bool owned)
{
    if (owned) {
        CoUninitialize();
    }
}

static uint64_t hash_endpoint(const wchar_t *endpoint)
{
    uint64_t hash = 14695981039346656037ULL;
    for (const wchar_t *cursor = endpoint; cursor != NULL && *cursor != 0; ++cursor) {
        hash ^= (uint64_t)*cursor;
        hash *= 1099511628211ULL;
    }
    return hash == 0U ? 1U : hash;
}

static void copy_utf8(char *destination, size_t size, const wchar_t *source)
{
    destination[0] = '\0';
    if (source != NULL) {
        (void)WideCharToMultiByte(CP_UTF8, 0, source, -1, destination, (int)size, NULL, NULL);
        destination[size - 1U] = '\0';
    }
}

static DWORD channel_mask(uint32_t channels)
{
    switch (channels) {
    case 1U: return 0x4U;
    case 2U: return 0x3U;
    case 3U: return 0x7U;
    case 4U: return 0x33U;
    case 5U: return 0x37U;
    case 6U: return 0x3FU;
    case 7U: return 0x13FU;
    case 8U: return 0x63FU;
    default: return 0U;
    }
}

static bool fill_wave_format(const sulfur_audio_format *format, WAVEFORMATEXTENSIBLE *wave)
{
    size_t sample_bytes = 0U;
    if (format->layout != SULFUR_AUDIO_INTERLEAVED ||
        sulfur_audio_sample_size(format->sample_type, &sample_bytes) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    bool floating = format->sample_type == SULFUR_AUDIO_SAMPLE_F32;
    if (!floating && format->sample_type != SULFUR_AUDIO_SAMPLE_S16 &&
        format->sample_type != SULFUR_AUDIO_SAMPLE_S32 && format->sample_type != SULFUR_AUDIO_SAMPLE_U8 &&
        format->sample_type != SULFUR_AUDIO_SAMPLE_S24 && format->sample_type != SULFUR_AUDIO_SAMPLE_S24_32) {
        return false;
    }
    memset(wave, 0, sizeof(*wave));
    wave->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wave->Format.nChannels = (WORD)format->channel_count;
    wave->Format.nSamplesPerSec = format->sample_rate;
    wave->Format.wBitsPerSample = (WORD)(sample_bytes * 8U);
    wave->Format.nBlockAlign = (WORD)(sample_bytes * format->channel_count);
    wave->Format.nAvgBytesPerSec = wave->Format.nSamplesPerSec * wave->Format.nBlockAlign;
    wave->Format.cbSize = 22;
    wave->Samples.wValidBitsPerSample = format->sample_type == SULFUR_AUDIO_SAMPLE_S24_32
        ? 24 : wave->Format.wBitsPerSample;
    wave->dwChannelMask = channel_mask(format->channel_count);
    wave->SubFormat = floating ? wasapi_float_subtype : wasapi_pcm_subtype;
    return true;
}

static bool wave_to_format(const WAVEFORMATEX *wave, sulfur_audio_format *format)
{
    memset(format, 0, sizeof(*format));
    format->layout = SULFUR_AUDIO_INTERLEAVED;
    format->sample_rate = wave->nSamplesPerSec;
    format->channel_count = wave->nChannels;
    if (wave->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && wave->wBitsPerSample == 32) {
        format->sample_type = SULFUR_AUDIO_SAMPLE_F32;
    } else if (wave->wFormatTag == WAVE_FORMAT_PCM && wave->wBitsPerSample == 16) {
        format->sample_type = SULFUR_AUDIO_SAMPLE_S16;
    } else if (wave->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        const WAVEFORMATEXTENSIBLE *extensible = (const WAVEFORMATEXTENSIBLE *)wave;
        if (IsEqualGUID(&extensible->SubFormat, &wasapi_float_subtype) && wave->wBitsPerSample == 32) {
            format->sample_type = SULFUR_AUDIO_SAMPLE_F32;
        } else if (IsEqualGUID(&extensible->SubFormat, &wasapi_pcm_subtype) && wave->wBitsPerSample == 16) {
            format->sample_type = SULFUR_AUDIO_SAMPLE_S16;
        } else if (IsEqualGUID(&extensible->SubFormat, &wasapi_pcm_subtype) && wave->wBitsPerSample == 32) {
            format->sample_type = extensible->Samples.wValidBitsPerSample == 24
                ? SULFUR_AUDIO_SAMPLE_S24_32 : SULFUR_AUDIO_SAMPLE_S32;
        } else {
            return false;
        }
    } else {
        return false;
    }
    for (uint32_t channel = 0U; channel < format->channel_count; ++channel) {
        format->channels[channel] = channel == 0U ? SULFUR_AUDIO_CHANNEL_FRONT_LEFT
            : channel == 1U ? SULFUR_AUDIO_CHANNEL_FRONT_RIGHT : SULFUR_AUDIO_CHANNEL_UNPOSITIONED;
    }
    return format->channel_count > 0U && format->channel_count <= SULFUR_AUDIO_MAX_CHANNELS;
}

static sulfur_audio_format interleaved_format(const sulfur_audio_format *format)
{
    sulfur_audio_format converted = *format;
    converted.layout = SULFUR_AUDIO_INTERLEAVED;
    return converted;
}

static void endpoints_clear(wasapi_state *state)
{
    for (size_t index = 0U; index < state->count; ++index) {
        free(state->devices[index].endpoint);
    }
    free(state->devices);
    state->devices = NULL;
    state->count = 0U;
    state->capacity = 0U;
}

static sulfur_status endpoints_append(wasapi_state *state, IMMDevice *device, uint32_t directions)
{
    wchar_t *endpoint = NULL;
    if (FAILED(IMMDevice_GetId(device, &endpoint)) || endpoint == NULL) {
        return SULFUR_STATUS_ENUMERATION_FAILED;
    }
    if (state->count == state->capacity) {
        size_t capacity = state->capacity == 0U ? 8U : state->capacity * 2U;
        wasapi_endpoint *devices = realloc(state->devices, capacity * sizeof(*devices));
        if (devices == NULL) {
            CoTaskMemFree(endpoint);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        state->devices = devices;
        state->capacity = capacity;
    }
    wasapi_endpoint *entry = &state->devices[state->count];
    memset(entry, 0, sizeof(*entry));
    entry->id = hash_endpoint(endpoint);
    entry->endpoint = endpoint;
    entry->directions = directions;
    copy_utf8(entry->name, sizeof(entry->name), endpoint);
    IPropertyStore *properties = NULL;
    if (SUCCEEDED(IMMDevice_OpenPropertyStore(device, STGM_READ, &properties))) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(IPropertyStore_GetValue(properties, &wasapi_friendly_name, &value)) &&
            value.vt == VT_LPWSTR) {
            copy_utf8(entry->description, sizeof(entry->description), value.pwszVal);
        }
        PropVariantClear(&value);
        IPropertyStore_Release(properties);
    }
    if (entry->description[0] == '\0') {
        memcpy(entry->description, entry->name, sizeof(entry->name));
    }
    ++state->count;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status refresh_endpoints(wasapi_state *state, IMMDeviceEnumerator *enumerator)
{
    endpoints_clear(state);
    const EDataFlow flows[] = {eRender, eCapture};
    const uint32_t directions[] = {SULFUR_AUDIO_DEVICE_PLAYBACK, SULFUR_AUDIO_DEVICE_CAPTURE};
    for (size_t flow = 0U; flow < 2U; ++flow) {
        IMMDeviceCollection *collection = NULL;
        if (FAILED(IMMDeviceEnumerator_EnumAudioEndpoints(enumerator, flows[flow], DEVICE_STATE_ACTIVE,
                                                          &collection))) {
            return SULFUR_STATUS_ENUMERATION_FAILED;
        }
        UINT count = 0U;
        HRESULT counted = IMMDeviceCollection_GetCount(collection, &count);
        sulfur_status status = SUCCEEDED(counted) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_ENUMERATION_FAILED;
        for (UINT index = 0U; status == SULFUR_STATUS_SUCCESS && index < count; ++index) {
            IMMDevice *device = NULL;
            if (FAILED(IMMDeviceCollection_Item(collection, index, &device))) {
                status = SULFUR_STATUS_ENUMERATION_FAILED;
                break;
            }
            status = endpoints_append(state, device, directions[flow]);
            IMMDevice_Release(device);
        }
        IMMDeviceCollection_Release(collection);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static const wasapi_endpoint *find_endpoint(const wasapi_state *state, sulfur_audio_device_id id,
                                            uint32_t direction)
{
    for (size_t index = 0U; index < state->count; ++index) {
        if (state->devices[index].id == id && (state->devices[index].directions & direction) != 0U) {
            return &state->devices[index];
        }
    }
    return NULL;
}

static sulfur_status default_endpoint_id(IMMDeviceEnumerator *enumerator, EDataFlow flow,
                                         sulfur_audio_device_id *id)
{
    IMMDevice *device = NULL;
    wchar_t *endpoint = NULL;
    *id = 0U;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, flow, eConsole, &device))) {
        return SULFUR_STATUS_SUCCESS;
    }
    HRESULT named = IMMDevice_GetId(device, &endpoint);
    IMMDevice_Release(device);
    if (FAILED(named) || endpoint == NULL) {
        return SULFUR_STATUS_ENUMERATION_FAILED;
    }
    *id = hash_endpoint(endpoint);
    CoTaskMemFree(endpoint);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status wasapi_initialize(void *user, void **state)
{
    (void)user;
    wasapi_state *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *state = created;
    return SULFUR_STATUS_SUCCESS;
}

static void wasapi_shutdown(void *opaque)
{
    wasapi_state *state = opaque;
    if (state != NULL) {
        endpoints_clear(state);
        free(state);
    }
}

static sulfur_status wasapi_enumerate_devices(void *opaque, sulfur_audio_device_report_fn report, void *target)
{
    wasapi_state *state = opaque;
    bool owned = false;
    sulfur_status status = com_enter(&owned);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    IMMDeviceEnumerator *enumerator = NULL;
    if (FAILED(CoCreateInstance(&wasapi_enumerator_class, NULL, CLSCTX_ALL, &wasapi_enumerator_iid,
                                (void **)&enumerator))) {
        com_leave(owned);
        return SULFUR_STATUS_ENUMERATION_FAILED;
    }
    status = refresh_endpoints(state, enumerator);
    sulfur_audio_device_id default_playback = 0U;
    sulfur_audio_device_id default_capture = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = default_endpoint_id(enumerator, eRender, &default_playback);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = default_endpoint_id(enumerator, eCapture, &default_capture);
    }
    for (size_t index = 0U; status == SULFUR_STATUS_SUCCESS && index < state->count; ++index) {
        const wasapi_endpoint *device = &state->devices[index];
        uint32_t defaults = 0U;
        if (device->id == default_playback) {
            defaults |= SULFUR_AUDIO_DEVICE_PLAYBACK;
        }
        if (device->id == default_capture) {
            defaults |= SULFUR_AUDIO_DEVICE_CAPTURE;
        }
        const sulfur_audio_device_information info = {
            .id = device->id,
            .name = device->name,
            .description = device->description,
            .directions = device->directions,
            .default_directions = defaults & device->directions,
        };
        status = report(target, &info);
    }
    IMMDeviceEnumerator_Release(enumerator);
    com_leave(owned);
    return status;
}

static sulfur_status initialize_client(IMMDevice *device, IAudioClient **client,
                                       const sulfur_audio_format *requested, sulfur_audio_format *actual)
{
    WAVEFORMATEXTENSIBLE wave;
    sulfur_audio_format interleaved = interleaved_format(requested);
    DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                  AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    REFERENCE_TIME duration = 400000;
    if (fill_wave_format(&interleaved, &wave) &&
        SUCCEEDED(IAudioClient_Initialize(*client, AUDCLNT_SHAREMODE_SHARED, flags, duration, 0,
                                          &wave.Format, NULL))) {
        *actual = interleaved;
        return SULFUR_STATUS_SUCCESS;
    }
    IAudioClient_Release(*client);
    *client = NULL;
    if (FAILED(IMMDevice_Activate(device, &wasapi_client_iid, CLSCTX_ALL, NULL, (void **)client))) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    WAVEFORMATEX *mix = NULL;
    if (FAILED(IAudioClient_GetMixFormat(*client, &mix)) || mix == NULL) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    bool converted = wave_to_format(mix, actual);
    HRESULT initialized = converted
        ? IAudioClient_Initialize(*client, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                  duration, 0, mix, NULL)
        : E_FAIL;
    CoTaskMemFree(mix);
    return SUCCEEDED(initialized) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
}

static bool ensure_scratch(wasapi_stream *stream, size_t frames)
{
    if (stream->scratch != NULL && stream->scratch_frames >= frames) {
        return true;
    }
    size_t sample_bytes = 0U;
    if (sulfur_audio_sample_size(stream->client_format.sample_type, &sample_bytes) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    size_t bytes = frames * sample_bytes * stream->client_format.channel_count;
    void *scratch = realloc(stream->scratch, bytes);
    if (scratch == NULL) {
        return false;
    }
    stream->scratch = scratch;
    stream->scratch_frames = frames;
    return true;
}

static void process_playback(wasapi_stream *stream, IAudioClient *client, IAudioRenderClient *render,
                             UINT32 buffer_frames)
{
    UINT32 padding = 0U;
    if (FAILED(IAudioClient_GetCurrentPadding(client, &padding))) {
        if (stream->lost != NULL) {
            stream->lost(stream->target);
        }
        atomic_store_explicit(&stream->running, false, memory_order_release);
        return;
    }
    UINT32 available = buffer_frames > padding ? buffer_frames - padding : 0U;
    if (available == 0U) {
        return;
    }
    BYTE *data = NULL;
    if (FAILED(IAudioRenderClient_GetBuffer(render, available, &data))) {
        if (stream->lost != NULL) {
            stream->lost(stream->target);
        }
        atomic_store_explicit(&stream->running, false, memory_order_release);
        return;
    }
    sulfur_audio_buffer_view view = {
        .format = stream->client_format,
        .frames = available,
        .planes = {data},
    };
    stream->render(stream->target, &view, monotonic_ns());
    (void)IAudioRenderClient_ReleaseBuffer(render, available, 0);
}

static void process_capture(wasapi_stream *stream, IAudioCaptureClient *capture)
{
    UINT32 packet = 0U;
    while (SUCCEEDED(IAudioCaptureClient_GetNextPacketSize(capture, &packet)) && packet > 0U) {
        BYTE *data = NULL;
        UINT32 frames = 0U;
        DWORD flags = 0U;
        if (FAILED(IAudioCaptureClient_GetBuffer(capture, &data, &frames, &flags, NULL, NULL))) {
            if (stream->lost != NULL) {
                stream->lost(stream->target);
            }
            atomic_store_explicit(&stream->running, false, memory_order_release);
            return;
        }
        if (frames > 0U && ensure_scratch(stream, frames)) {
            sulfur_audio_buffer_view view = {
                .format = stream->client_format,
                .frames = frames,
                .planes = {stream->scratch},
            };
            size_t sample_bytes = 0U;
            (void)sulfur_audio_sample_size(stream->client_format.sample_type, &sample_bytes);
            size_t bytes = (size_t)frames * sample_bytes * stream->client_format.channel_count;
            if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0U || data == NULL) {
                memset(stream->scratch, 0, bytes);
            } else {
                memcpy(stream->scratch, data, bytes);
            }
            stream->capture_fn(stream->target, &view, monotonic_ns());
        }
        (void)IAudioCaptureClient_ReleaseBuffer(capture, frames);
    }
}

static DWORD WINAPI wasapi_thread(LPVOID parameter)
{
    wasapi_stream *stream = parameter;
    bool owned = false;
    IMMDeviceEnumerator *enumerator = NULL;
    IMMDevice *device = NULL;
    IAudioClient *client = NULL;
    IAudioRenderClient *render = NULL;
    IAudioCaptureClient *capture = NULL;
    HANDLE event = NULL;
    UINT32 buffer_frames = 0U;
    sulfur_status status = com_enter(&owned);

    if (status != SULFUR_STATUS_SUCCESS) {
        stream->open_status = status;
        SetEvent(stream->ready);
        return 0;
    }
    if (FAILED(CoCreateInstance(&wasapi_enumerator_class, NULL, CLSCTX_ALL, &wasapi_enumerator_iid,
                                (void **)&enumerator))) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
        goto ready;
    }
    if (stream->device == SULFUR_AUDIO_DEFAULT_DEVICE) {
        EDataFlow flow = stream->capture ? eCapture : eRender;
        if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, flow, eConsole, &device))) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
            goto ready;
        }
    } else {
        wasapi_state local = {0};
        status = refresh_endpoints(&local, enumerator);
        const wasapi_endpoint *endpoint = status == SULFUR_STATUS_SUCCESS
            ? find_endpoint(&local, stream->device,
                            stream->capture ? SULFUR_AUDIO_DEVICE_CAPTURE : SULFUR_AUDIO_DEVICE_PLAYBACK)
            : NULL;
        if (endpoint == NULL ||
            FAILED(IMMDeviceEnumerator_GetDevice(enumerator, endpoint->endpoint, &device))) {
            endpoints_clear(&local);
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
            goto ready;
        }
        endpoints_clear(&local);
    }
    if (FAILED(IMMDevice_Activate(device, &wasapi_client_iid, CLSCTX_ALL, NULL, (void **)&client))) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
        goto ready;
    }
    status = initialize_client(device, &client, &stream->format, &stream->client_format);
    if (status != SULFUR_STATUS_SUCCESS || FAILED(IAudioClient_GetBufferSize(client, &buffer_frames))) {
        status = status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INITIALIZATION_FAILED : status;
        goto ready;
    }
    if (stream->capture) {
        if (FAILED(IAudioClient_GetService(client, &wasapi_capture_iid, (void **)&capture))) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
            goto ready;
        }
    } else if (FAILED(IAudioClient_GetService(client, &wasapi_render_iid, (void **)&render))) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
        goto ready;
    }
    event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (event == NULL || FAILED(IAudioClient_SetEventHandle(client, event))) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
        goto ready;
    }

    status = SULFUR_STATUS_SUCCESS;
    stream->open_status = status;
    SetEvent(stream->ready);

    bool client_started = false;
    while (atomic_load_explicit(&stream->running, memory_order_acquire)) {
        HANDLE waits[3] = {stream->stop, stream->wake, event};
        DWORD woke = WaitForMultipleObjects(3, waits, FALSE, 200);
        if (woke == WAIT_OBJECT_0) {
            break;
        }
        bool want_started = atomic_load_explicit(&stream->started, memory_order_acquire);
        if (want_started && !client_started) {
            if (FAILED(IAudioClient_Start(client))) {
                if (stream->lost != NULL) {
                    stream->lost(stream->target);
                }
                break;
            }
            client_started = true;
        } else if (!want_started && client_started) {
            (void)IAudioClient_Stop(client);
            client_started = false;
            continue;
        }
        if (!client_started) {
            continue;
        }
        if (stream->capture) {
            process_capture(stream, capture);
        } else {
            process_playback(stream, client, render, buffer_frames);
        }
    }

    if (client != NULL) {
        (void)IAudioClient_Stop(client);
    }
    goto cleanup;

ready:
    stream->open_status = status;
    SetEvent(stream->ready);
cleanup:
    if (event != NULL) {
        CloseHandle(event);
    }
    if (capture != NULL) {
        IAudioCaptureClient_Release(capture);
    }
    if (render != NULL) {
        IAudioRenderClient_Release(render);
    }
    if (client != NULL) {
        IAudioClient_Release(client);
    }
    if (device != NULL) {
        IMMDevice_Release(device);
    }
    if (enumerator != NULL) {
        IMMDeviceEnumerator_Release(enumerator);
    }
    com_leave(owned);
    return 0;
}

static sulfur_status open_stream(void *state, sulfur_audio_device_id device, bool capture,
                                 const sulfur_audio_format *format, sulfur_audio_render_fn render,
                                 sulfur_audio_capture_fn capture_fn, sulfur_audio_stream_lost_fn lost,
                                 void *target, void **result)
{
    (void)state;
    *result = NULL;
    if (format == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    wasapi_stream *stream = calloc(1U, sizeof(*stream));
    if (stream == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    stream->format = *format;
    stream->device = device;
    stream->capture = capture;
    stream->render = render;
    stream->capture_fn = capture_fn;
    stream->lost = lost;
    stream->target = target;
    stream->open_status = SULFUR_STATUS_INITIALIZATION_FAILED;
    atomic_init(&stream->running, true);
    atomic_init(&stream->started, false);
    stream->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    stream->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    stream->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (stream->wake == NULL || stream->stop == NULL || stream->ready == NULL) {
        if (stream->wake != NULL) {
            CloseHandle(stream->wake);
        }
        if (stream->stop != NULL) {
            CloseHandle(stream->stop);
        }
        if (stream->ready != NULL) {
            CloseHandle(stream->ready);
        }
        free(stream);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    stream->thread = CreateThread(NULL, 0, wasapi_thread, stream, 0, NULL);
    if (stream->thread == NULL || WaitForSingleObject(stream->ready, 5000) != WAIT_OBJECT_0 ||
        stream->open_status != SULFUR_STATUS_SUCCESS) {
        sulfur_status status = stream->thread == NULL ? SULFUR_STATUS_INITIALIZATION_FAILED : stream->open_status;
        atomic_store_explicit(&stream->running, false, memory_order_release);
        SetEvent(stream->stop);
        if (stream->thread != NULL) {
            (void)WaitForSingleObject(stream->thread, 2000);
            CloseHandle(stream->thread);
        }
        CloseHandle(stream->wake);
        CloseHandle(stream->stop);
        CloseHandle(stream->ready);
        free(stream->scratch);
        free(stream);
        return status;
    }
    *result = stream;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status wasapi_open_playback(void *state, const sulfur_audio_playback_description *desc,
                                          sulfur_audio_render_fn render, sulfur_audio_stream_lost_fn lost,
                                          void *target, void **result)
{
    if (desc == NULL || render == NULL || result == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return open_stream(state, desc->device, false, &desc->format, render, NULL, lost, target, result);
}

static sulfur_status wasapi_open_capture(void *state, const sulfur_audio_capture_description *desc,
                                         sulfur_audio_capture_fn capture, sulfur_audio_stream_lost_fn lost,
                                         void *target, void **result)
{
    if (desc == NULL || capture == NULL || result == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return open_stream(state, desc->device, true, &desc->format, NULL, capture, lost, target, result);
}

static sulfur_status wasapi_start_stream(void *opaque)
{
    wasapi_stream *stream = opaque;
    atomic_store_explicit(&stream->started, true, memory_order_release);
    SetEvent(stream->wake);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status wasapi_stop_stream(void *opaque)
{
    wasapi_stream *stream = opaque;
    atomic_store_explicit(&stream->started, false, memory_order_release);
    SetEvent(stream->wake);
    return SULFUR_STATUS_SUCCESS;
}

static void wasapi_close_stream(void *opaque)
{
    wasapi_stream *stream = opaque;
    atomic_store_explicit(&stream->running, false, memory_order_release);
    SetEvent(stream->stop);
    (void)WaitForSingleObject(stream->thread, 2000);
    CloseHandle(stream->thread);
    CloseHandle(stream->wake);
    CloseHandle(stream->stop);
    CloseHandle(stream->ready);
    free(stream->scratch);
    free(stream);
}

static const sulfur_audio_backend wasapi_backend = {
    .initialize = wasapi_initialize,
    .shutdown = wasapi_shutdown,
    .enumerate_devices = wasapi_enumerate_devices,
    .open_playback = wasapi_open_playback,
    .open_capture = wasapi_open_capture,
    .start_stream = wasapi_start_stream,
    .stop_stream = wasapi_stop_stream,
    .close_stream = wasapi_close_stream,
};

const sulfur_audio_backend *sulfur_audio_wasapi_backend(void)
{
    return &wasapi_backend;
}

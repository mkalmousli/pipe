// WASAPI shared, event-driven playback. All COM references belong to the audio worker.
#define COBJMACROS
#include "audio.h"

#ifdef _WIN32
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <wchar.h>

bool audio_running(const AudioOut *a);
unsigned audio_controls(const AudioOut *a);
void audio_timing(AudioOut *a, int rate, i64 latency);
void audio_supply(AudioOut *a, float *out, int frames, int rate);
void audio_silent_tick(AudioOut *a);
void audio_silent_reset(AudioOut *a);

// Local GUIDs keep this module independent of MinGW's UUID library.
static const GUID enumerator_class = {0xbcde0395,0xe52f,0x467c,{0x8e,0x3d,0xc4,0x57,0x92,0x91,0x69,0x2e}};
static const GUID enumerator_iid = {0xa95664d2,0x9614,0x4f35,{0xa7,0x46,0xde,0x8d,0xb6,0x36,0x17,0xe6}};
static const GUID client_iid = {0x1cb9ad4c,0xdbfa,0x4c32,{0xb1,0x78,0xc2,0xf5,0x68,0xa7,0x03,0xb2}};
static const GUID render_iid = {0xf294acfc,0x3146,0x4483,{0xa7,0xbf,0xad,0xdc,0xa7,0xc2,0x60,0xe2}};

typedef struct Wasapi {
    IAudioClient *client;
    IAudioRenderClient *render;
    WCHAR *id;
    HANDLE event;
    UINT32 capacity, target;
    unsigned control;
    int rate;
    i64 device_us;
    bool started;
} Wasapi;

static void disconnect(Wasapi *d)
{
    if (d->started)
        IAudioClient_Stop(d->client);
    if (d->render)
        IAudioRenderClient_Release(d->render);
    if (d->client)
        IAudioClient_Release(d->client);
    if (d->event)
        CloseHandle(d->event);
    CoTaskMemFree(d->id);
    *d = (Wasapi){0};
}

static bool connect_device(Wasapi *d, IMMDevice *device)
{
    if (FAILED(IMMDevice_Activate(device, &client_iid, CLSCTX_INPROC_SERVER, NULL, (void **)&d->client)))
        return false;
    WAVEFORMATEX *mix = NULL;
    if (FAILED(IAudioClient_GetMixFormat(d->client, &mix)))
        return false;
    DWORD rate = mix->nSamplesPerSec;
    CoTaskMemFree(mix);
    if (rate == 0 || rate > 768000)
        return false;
    d->rate = (int)rate;
    WAVEFORMATEX stereo = {
        .wFormatTag = WAVE_FORMAT_IEEE_FLOAT, .nChannels = 2,
        .nSamplesPerSec = rate, .nAvgBytesPerSec = rate * 8,
        .nBlockAlign = 8, .wBitsPerSample = 32
    };
    DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                  AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | AUDCLNT_STREAMFLAGS_NOPERSIST;
    if (FAILED(IAudioClient_Initialize(d->client, AUDCLNT_SHAREMODE_SHARED, flags, 800000, 0, &stereo, NULL)))
        return false;
    d->event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!d->event || FAILED(IAudioClient_SetEventHandle(d->client, d->event)) ||
        FAILED(IAudioClient_GetBufferSize(d->client, &d->capacity)) ||
        FAILED(IAudioClient_GetService(d->client, &render_iid, (void **)&d->render)))
        return false;
    REFERENCE_TIME engine = 0, period = 0;
    if (SUCCEEDED(IAudioClient_GetStreamLatency(d->client, &engine)) &&
        SUCCEEDED(IAudioClient_GetDevicePeriod(d->client, &period, NULL)))
        d->device_us = CLAMP(engine - period, 0, 1000000) / 10;
    d->target = MIN(d->capacity, rate * 70 / 1000);
    return d->target > 0;
}

static void default_device(Wasapi *d, IMMDeviceEnumerator *enumerator)
{
    IMMDevice *device = NULL;
    WCHAR *id = NULL;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eMultimedia, &device)))
        goto done;
    if (FAILED(IMMDevice_GetId(device, &id)))
        goto done;
    if (d->id && wcscmp(d->id, id) == 0)
        goto done;
    disconnect(d);
    if (connect_device(d, device)) {
        d->id = id;
        id = NULL;
    } else {
        disconnect(d);
    }
done:
    CoTaskMemFree(id);
    if (device)
        IMMDevice_Release(device);
}

static bool render(Wasapi *d, AudioOut *a)
{
    UINT32 padding;
    if (FAILED(IAudioClient_GetCurrentPadding(d->client, &padding)) || padding > d->capacity)
        return false;
    audio_timing(a, d->rate, d->device_us + (i64)padding * 1000000 / d->rate);
    UINT32 count = d->target - MIN(d->target, padding);
    if (!count)
        return true;
    BYTE *data;
    if (FAILED(IAudioRenderClient_GetBuffer(d->render, count, &data)))
        return false;
    audio_supply(a, (float *)data, (int)count, d->rate);
    return SUCCEEDED(IAudioRenderClient_ReleaseBuffer(d->render, count, 0));
}

static bool tick(Wasapi *d, AudioOut *a, bool event)
{
    unsigned control = audio_controls(a);
    bool flush = (control ^ d->control) & ~1u;
    d->control = control;
    if ((flush || (control & 1)) && d->started) {
        if (FAILED(IAudioClient_Stop(d->client)))
            return false;
        d->started = false;
    }
    if (flush && FAILED(IAudioClient_Reset(d->client)))
        return false;
    if (control & 1) {
        audio_timing(a, d->rate, 0);
        return true;
    }
    if (!d->started) {
        if (!render(d, a) || FAILED(IAudioClient_Start(d->client)))
            return false;
        d->started = true;
        return true;
    }
    return !event || render(d, a);
}

void audio_device_run(AudioOut *a)
{
    Wasapi d = {0};
    IMMDeviceEnumerator *enumerator = NULL;
    bool com = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
    u64 retry = 0;
    while (audio_running(a)) {
        u64 now = now_ns();
        if (com && now >= retry) {
            retry = now + 250000000;
            if (!enumerator)
                CoCreateInstance(&enumerator_class, NULL, CLSCTX_INPROC_SERVER, &enumerator_iid,
                                 (void **)&enumerator);
            if (enumerator)
                default_device(&d, enumerator);
        }
        if (!d.client) {
            audio_silent_tick(a);
            sleep_ns(2000000);
            continue;
        }
        audio_silent_reset(a);
        DWORD wait = WaitForSingleObject(d.event, 5);
        if (wait == WAIT_FAILED || !tick(&d, a, wait == WAIT_OBJECT_0))
            disconnect(&d);
        else if (!d.started)
            sleep_ns(2000000);
    }
    disconnect(&d);
    if (enumerator)
        IMMDeviceEnumerator_Release(enumerator);
    if (com)
        CoUninitialize();
}
#endif

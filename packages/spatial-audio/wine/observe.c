/* SPDX-License-Identifier: MIT
 * Observe a native endpoint without assuming our Wine implementation is right.
 * Build with the Windows SDK: cl observe.c ole32.lib uuid.lib advapi32.lib
 * Run with a spatial provider enabled and retain stdout plus the endpoint and
 * provider settings. Exit 77 means unavailable, not a conformance pass.
 */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mmdeviceapi.h>
#include <spatialaudioclient.h>
#include <spatialaudiohrtf.h>
#include <spatialaudiometadata.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

_Static_assert(sizeof(SpatialAudioObjectRenderStreamActivationParams2) == (sizeof(void *) == 8 ? 44 : 32),
    "Client2 SDK packing");
_Static_assert(
    sizeof(SpatialAudioHrtfActivationParams) == (sizeof(void *) == 8 ? 72 : 44), "HRTF SDK packing");
_Static_assert(
    sizeof(SpatialAudioHrtfActivationParams2) == (sizeof(void *) == 8 ? 76 : 48), "HRTF2 SDK packing");

static HRESULT result(const char *operation, HRESULT hr)
{
    printf("{\"operation\":\"%s\",\"hr\":\"%08lx\"}\n", operation, (unsigned long)hr);
    return hr;
}
static void string(const char *key, const WCHAR *value)
{
    const WCHAR *p;
    printf("{\"%s\":\"", key);
    for (p = value; *p; ++p)
    {
        if (*p >= 32 && *p < 127 && *p != '\\' && *p != '"')
            putchar(*p);
        else
            printf("\\u%04x", *p);
    }
    puts("\"}");
}
static void metadata_formats(ISpatialAudioClient *client)
{
    PROPVARIANT info = { 0 };
    result("Metadata availability without format",
        ISpatialAudioClient_IsSpatialAudioStreamAvailable(
            client, &IID_ISpatialAudioObjectRenderStreamForMetadata, NULL));
    info.vt = VT_CLSID;
    info.puuid = (GUID *)&IID_IUnknown;
    result("Metadata unknown format",
        ISpatialAudioClient_IsSpatialAudioStreamAvailable(
            client, &IID_ISpatialAudioObjectRenderStreamForMetadata, &info));
    info.puuid = (GUID *)&GUID_NULL;
    result("Metadata null GUID",
        ISpatialAudioClient_IsSpatialAudioStreamAvailable(
            client, &IID_ISpatialAudioObjectRenderStreamForMetadata, &info));
}
static void services(ISpatialAudioObjectRenderStream *stream)
{
    IAudioClock *clock = NULL;
    IAudioClock2 *clock2 = NULL;
    IAudioStreamVolume *volume = NULL;
    UINT64 frequency = 0, position = 0, qpc = 0;
    UINT32 channels = 0;
    if (SUCCEEDED(result("clock service",
            ISpatialAudioObjectRenderStream_GetService(stream, &IID_IAudioClock, (void **)&clock))))
    {
        result("clock frequency", IAudioClock_GetFrequency(clock, &frequency));
        printf("{\"clock_frequency\":%llu}\n", frequency);
        IAudioClock_Release(clock);
    }
    if (SUCCEEDED(result("clock2 service",
            ISpatialAudioObjectRenderStream_GetService(stream, &IID_IAudioClock2, (void **)&clock2))))
    {
        result("clock2 position before start", IAudioClock2_GetDevicePosition(clock2, &position, &qpc));
        printf("{\"clock_position\":%llu,\"clock_qpc\":%llu}\n", position, qpc);
        IAudioClock2_Release(clock2);
    }
    if (SUCCEEDED(result("volume service",
            ISpatialAudioObjectRenderStream_GetService(stream, &IID_IAudioStreamVolume, (void **)&volume))))
    {
        result("volume channel count", IAudioStreamVolume_GetChannelCount(volume, &channels));
        printf("{\"volume_channels\":%u}\n", channels);
        IAudioStreamVolume_Release(volume);
    }
}
struct notification
{
    ISpatialAudioObjectRenderStreamNotify iface;
    LONG references, calls;
};
static HRESULT WINAPI notification_query(ISpatialAudioObjectRenderStreamNotify *iface, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_ISpatialAudioObjectRenderStreamNotify))
        return E_NOINTERFACE;
    *out = iface;
    ISpatialAudioObjectRenderStreamNotify_AddRef(iface);
    return S_OK;
}
static ULONG WINAPI notification_addref(ISpatialAudioObjectRenderStreamNotify *iface)
{
    struct notification *self = (struct notification *)iface;
    return InterlockedIncrement(&self->references);
}
static ULONG WINAPI notification_release(ISpatialAudioObjectRenderStreamNotify *iface)
{
    struct notification *self = (struct notification *)iface;
    ULONG references = InterlockedDecrement(&self->references);
    if (!references)
        free(self);
    return references;
}
static HRESULT WINAPI notification_changed(ISpatialAudioObjectRenderStreamNotify *iface,
    ISpatialAudioObjectRenderStreamBase *stream, LONGLONG deadline, UINT32 available)
{
    struct notification *self = (struct notification *)iface;
    (void)stream;
    InterlockedIncrement(&self->calls);
    printf("{\"notification_deadline\":%lld,\"notification_available\":%u}\n", deadline, available);
    return S_OK;
}
static const ISpatialAudioObjectRenderStreamNotifyVtbl notification_vtable
    = { notification_query, notification_addref, notification_release, notification_changed };

static void resources(ISpatialAudioClient *client, const WAVEFORMATEX *format, UINT32 maximum)
{
    SpatialAudioObjectRenderStreamActivationParams params = { 0 };
    PROPVARIANT activation = { 0 };
    ISpatialAudioObjectRenderStream *first = NULL, *second = NULL;
    struct notification *notify = calloc(1, sizeof(*notify));
    HANDLE events[2] = { CreateEventW(NULL, FALSE, FALSE, NULL), CreateEventW(NULL, FALSE, FALSE, NULL) };
    UINT32 count = 0;
    if (!notify)
        goto done;
    notify->iface.lpVtbl = &notification_vtable;
    notify->references = 1;
    if (!events[0] || !events[1])
        goto done;
    params.ObjectFormat = format;
    params.MinDynamicObjectCount = params.MaxDynamicObjectCount = maximum;
    params.Category = AudioCategory_GameEffects;
    params.EventHandle = events[0];
    params.NotifyObject = &notify->iface;
    activation.vt = VT_BLOB;
    activation.blob.cbSize = sizeof(params);
    activation.blob.pBlobData = (BYTE *)&params;
    if (FAILED(result("reserve advertised capacity",
            ISpatialAudioClient_ActivateSpatialAudioStream(
                client, &activation, &IID_ISpatialAudioObjectRenderStream, (void **)&first))))
        goto done;
    result("start capacity reservation", ISpatialAudioObjectRenderStream_Start(first));
    result("endpoint capacity while reserved", ISpatialAudioClient_GetMaxDynamicObjectCount(client, &count));
    printf("{\"capacity_while_reserved\":%u}\n", count);
    result("available while reserved",
        ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(first, &count));
    printf("{\"available_while_reserved\":%u}\n", count);
    params.EventHandle = events[1];
    params.MinDynamicObjectCount = params.MaxDynamicObjectCount = 1;
    result("second stream minimum one while reserved",
        ISpatialAudioClient_ActivateSpatialAudioStream(
            client, &activation, &IID_ISpatialAudioObjectRenderStream, (void **)&second));
    if (second)
    {
        ISpatialAudioObjectRenderStream_Release(second);
        second = NULL;
    }
    params.MinDynamicObjectCount = 0;
    result("second stream optional object while reserved",
        ISpatialAudioClient_ActivateSpatialAudioStream(
            client, &activation, &IID_ISpatialAudioObjectRenderStream, (void **)&second));
    if (second)
        result("start optional stream", ISpatialAudioObjectRenderStream_Start(second));
    ISpatialAudioObjectRenderStream_Stop(first);
    ISpatialAudioObjectRenderStream_Release(first);
    first = NULL;
    /* Give the provider a bounded chance to report changed availability. This
     * records notifications; zero calls is not interpreted as a pass or failure. */
    Sleep(100);
    if (second)
    {
        result("available after releasing reservation",
            ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(second, &count));
        printf("{\"available_after_reservation\":%u}\n", count);
    }
    printf("{\"resource_notifications\":%ld}\n", InterlockedCompareExchange(&notify->calls, 0, 0));
done:
    if (second)
    {
        ISpatialAudioObjectRenderStream_Stop(second);
        ISpatialAudioObjectRenderStream_Release(second);
    }
    if (first)
    {
        ISpatialAudioObjectRenderStream_Stop(first);
        ISpatialAudioObjectRenderStream_Release(first);
    }
    if (notify)
        ISpatialAudioObjectRenderStreamNotify_Release(&notify->iface);
    if (events[0])
        CloseHandle(events[0]);
    if (events[1])
        CloseHandle(events[1]);
}
static void hrtf(ISpatialAudioClient *client, const WAVEFORMATEX *format, HANDLE event)
{
    SpatialAudioHrtfActivationParams params = { 0 };
    PROPVARIANT activation = { 0 };
    ISpatialAudioObjectRenderStreamForHrtf *stream = NULL;
    ISpatialAudioObjectForHrtf *object = NULL;
    SpatialAudioHrtfOrientation orientation = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    SpatialAudioHrtfDistanceDecay decay = { SpatialAudioHrtfDistanceDecay_NaturalDecay, 12, -96, 1, 100 };
    SpatialAudioHrtfDirectivityUnion directivity = { 0 };
    UINT32 available, frames, bytes;
    BYTE *buffer;
    params.ObjectFormat = format;
    params.MinDynamicObjectCount = 1;
    params.MaxDynamicObjectCount = 1;
    params.Category = AudioCategory_GameEffects;
    params.EventHandle = event;
    activation.vt = VT_BLOB;
    activation.blob.cbSize = sizeof(params);
    activation.blob.pBlobData = (BYTE *)&params;
    result("HRTF availability",
        ISpatialAudioClient_IsSpatialAudioStreamAvailable(
            client, &IID_ISpatialAudioObjectRenderStreamForHrtf, NULL));
    if (FAILED(result("HRTF activate",
            ISpatialAudioClient_ActivateSpatialAudioStream(
                client, &activation, &IID_ISpatialAudioObjectRenderStreamForHrtf, (void **)&stream))))
        return;
    if (FAILED(result("HRTF object",
            ISpatialAudioObjectRenderStreamForHrtf_ActivateSpatialAudioObjectForHrtf(
                stream, AudioObjectType_Dynamic, &object))))
        goto done;
    result(
        "HRTF orientation outside update", ISpatialAudioObjectForHrtf_SetOrientation(object, &orientation));
    if (FAILED(result("HRTF start", ISpatialAudioObjectRenderStreamForHrtf_Start(stream))))
        goto done;
    if (WaitForSingleObject(event, 2000) != WAIT_OBJECT_0)
        goto done;
    if (FAILED(result("HRTF begin",
            ISpatialAudioObjectRenderStreamForHrtf_BeginUpdatingAudioObjects(stream, &available, &frames))))
        goto done;
    result("HRTF identity orientation", ISpatialAudioObjectForHrtf_SetOrientation(object, &orientation));
    orientation[0] = 2;
    result("HRTF nonrigid orientation", ISpatialAudioObjectForHrtf_SetOrientation(object, &orientation));
    orientation[0] = 1;
    ISpatialAudioObjectForHrtf_SetOrientation(object, &orientation);
    result("HRTF gain under default decay", ISpatialAudioObjectForHrtf_SetGain(object, -6));
    /* The Spatial Audio example uses linear limits; HrtfApoApi documents dB.
     * Record both instead of importing a related API's units by assumption. */
    result("HRTF natural decay dB limits", ISpatialAudioObjectForHrtf_SetDistanceDecay(object, &decay));
    decay.MaxGain = 3.98f;
    decay.MinGain = .00001585f;
    result("HRTF natural decay sample limits", ISpatialAudioObjectForHrtf_SetDistanceDecay(object, &decay));
    decay.Type = SpatialAudioHrtfDistanceDecay_CustomDecay;
    result("HRTF custom decay", ISpatialAudioObjectForHrtf_SetDistanceDecay(object, &decay));
    result("HRTF custom gain -6 dB", ISpatialAudioObjectForHrtf_SetGain(object, -6));
    result("HRTF custom gain NaN", ISpatialAudioObjectForHrtf_SetGain(object, NAN));
    directivity.Cardiod.directivity.Type = SpatialAudioHrtfDirectivity_Cardioid;
    directivity.Cardiod.directivity.Scaling = 1;
    directivity.Cardiod.Order = 1;
    result("HRTF cardioid", ISpatialAudioObjectForHrtf_SetDirectivity(object, &directivity));
    result("HRTF outdoors",
        ISpatialAudioObjectForHrtf_SetEnvironment(object, SpatialAudioHrtfEnvironment_Outdoors));
    result("HRTF invalid environment",
        ISpatialAudioObjectForHrtf_SetEnvironment(object, (SpatialAudioHrtfEnvironmentType)5));
    if (SUCCEEDED(ISpatialAudioObjectForHrtf_GetBuffer(object, &buffer, &bytes)))
        memset(buffer, 0, bytes);
    result("HRTF EOS", ISpatialAudioObjectForHrtf_SetEndOfStream(object, 0));
    result("HRTF end", ISpatialAudioObjectRenderStreamForHrtf_EndUpdatingAudioObjects(stream));
done:
    if (object)
        ISpatialAudioObjectForHrtf_Release(object);
    ISpatialAudioObjectRenderStreamForHrtf_Stop(stream);
    ISpatialAudioObjectRenderStreamForHrtf_Release(stream);
}
int main(void)
{
    IMMDeviceEnumerator *enumerator = NULL;
    IMMDevice *device = NULL;
    ISpatialAudioClient *client = NULL;
    ISpatialAudioClient2 *client2 = NULL;
    IAudioFormatEnumerator *formats = NULL;
    ISpatialAudioObjectRenderStream *stream = NULL;
    ISpatialAudioObject *object = NULL;
    SpatialAudioObjectRenderStreamActivationParams params = { 0 };
    PROPVARIANT activation = { 0 };
    WAVEFORMATEX *format = NULL;
    WCHAR *id = NULL, build[128] = { 0 };
    DWORD bytes = sizeof(build), type = 0;
    UINT32 maximum = 0, count = 0, frames = 0, available = 0, length = 0, i;
    BYTE *data = NULL;
    BOOL active = FALSE, offload = FALSE;
    LARGE_INTEGER frequency, start, end;
    HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
    HRESULT hr;
    int status = 77;
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    printf("{\"implementation\":\"%s\"}\n",
        ntdll && GetProcAddress(ntdll, "wine_get_version") ? "wine" : "windows");
    printf("{\"pointer_bits\":%u}\n", (unsigned)(sizeof(void *) * 8));
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
            L"CurrentBuildNumber", RRF_RT_REG_SZ, &type, build, &bytes))
        string("windows_build", build);
    if (FAILED(result("CoInitializeEx", CoInitializeEx(NULL, COINIT_MULTITHREADED))))
        return 1;
    if (FAILED(result("enumerator",
            CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator,
                (void **)&enumerator))))
        goto done;
    if (FAILED(result("default endpoint",
            IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device))))
        goto done;
    if (SUCCEEDED(IMMDevice_GetId(device, &id)))
        string("endpoint_id", id);
    if (FAILED(result("activate client",
            IMMDevice_Activate(device, &IID_ISpatialAudioClient, CLSCTX_ALL, NULL, (void **)&client))))
        goto done;
    result("maximum objects", ISpatialAudioClient_GetMaxDynamicObjectCount(client, &maximum));
    printf("{\"maximum_objects\":%u}\n", maximum);
    if (FAILED(
            result("formats", ISpatialAudioClient_GetSupportedAudioObjectFormatEnumerator(client, &formats))))
        goto done;
    result("format count", IAudioFormatEnumerator_GetCount(formats, &count));
    for (i = 0; i < count; ++i)
    {
        WAVEFORMATEX *candidate = NULL;
        if (SUCCEEDED(IAudioFormatEnumerator_GetFormat(formats, i, &candidate)))
        {
            printf("{\"format\":%u,\"tag\":%u,\"channels\":%u,\"rate\":%lu,\"bits\":%u}\n", i,
                candidate->wFormatTag, candidate->nChannels, (unsigned long)candidate->nSamplesPerSec,
                candidate->wBitsPerSample);
            if (!format && candidate->nChannels == 1 && candidate->nSamplesPerSec == 48000
                && candidate->wBitsPerSample == 32)
                format = candidate;
        }
    }
    if (SUCCEEDED(result("Client2",
            ISpatialAudioClient_QueryInterface(client, &IID_ISpatialAudioClient2, (void **)&client2))))
    {
        result("offload capability",
            ISpatialAudioClient2_IsOffloadCapable(client2, AudioCategory_GameEffects, &offload));
        printf("{\"offload\":%s}\n", offload ? "true" : "false");
        if (format)
            result("category frame count",
                ISpatialAudioClient2_GetMaxFrameCountForCategory(
                    client2, AudioCategory_GameEffects, FALSE, format, &frames));
        printf("{\"category_frames\":%u}\n", frames);
        result("invalid category",
            ISpatialAudioClient2_IsOffloadCapable(client2, (AUDIO_STREAM_CATEGORY)-1, &offload));
    }
    if (!format || !maximum)
    {
        puts("{\"skip\":\"No dynamic spatial endpoint or 48 kHz float format\"}");
        goto done;
    }
    params.ObjectFormat = format;
    params.MinDynamicObjectCount = 1;
    params.MaxDynamicObjectCount = maximum < 16 ? maximum : 16;
    params.Category = AudioCategory_GameEffects;
    params.EventHandle = event;
    activation.vt = VT_BLOB;
    activation.blob.cbSize = sizeof(params);
    activation.blob.pBlobData = (BYTE *)&params;
    if (FAILED(result("activate stream",
            ISpatialAudioClient_ActivateSpatialAudioStream(
                client, &activation, &IID_ISpatialAudioObjectRenderStream, (void **)&stream))))
        goto done;
    hr = result("object before start",
        ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &object));
    if (FAILED(hr))
        goto done;
    services(stream);
    result("position outside update", ISpatialAudioObject_SetPosition(object, 1, 0, 0));
    if (FAILED(result("start", ISpatialAudioObjectRenderStream_Start(stream))))
        goto done;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    for (i = 0; i < 100; ++i)
    {
        DWORD waited = WaitForSingleObject(event, 2000);
        if (waited != WAIT_OBJECT_0)
        {
            printf("{\"wait\":%lu}\n", (unsigned long)waited);
            break;
        }
        hr = ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &available, &frames);
        if (FAILED(hr))
        {
            result("begin", hr);
            break;
        }
        if (i < 5)
            printf("{\"update\":%u,\"frames\":%u,\"available\":%u}\n", i, frames, available);
        if (!i)
        {
            result("NaN position", ISpatialAudioObject_SetPosition(object, NAN, 0, 0));
            result("NaN volume", ISpatialAudioObject_SetVolume(object, NAN));
            result("volume above one", ISpatialAudioObject_SetVolume(object, 1.01f));
            result("negative EOS", ISpatialAudioObject_SetEndOfStream(object, frames + 1));
        }
        hr = ISpatialAudioObject_GetBuffer(object, &data, &length);
        if (SUCCEEDED(hr))
            memset(data, 0, length);
        else
            result("buffer", hr);
        if (i == 99)
            result("explicit EOS", ISpatialAudioObject_SetEndOfStream(object, frames / 2));
        hr = ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream);
        if (FAILED(hr))
        {
            result("end", hr);
            break;
        }
    }
    QueryPerformanceCounter(&end);
    printf("{\"updates\":%u,\"elapsed_seconds\":%.9f}\n", i,
        (double)(end.QuadPart - start.QuadPart) / frequency.QuadPart);
    result("active after EOS", ISpatialAudioObject_IsActive(object, &active));
    printf("{\"active\":%s}\n", active ? "true" : "false");
    result("buffer after EOS", ISpatialAudioObject_GetBuffer(object, &data, &length));
    result("stop", ISpatialAudioObjectRenderStream_Stop(stream));
    result("reset", ISpatialAudioObjectRenderStream_Reset(stream));
    result("active after reset", ISpatialAudioObject_IsActive(object, &active));
    ISpatialAudioObject_Release(object);
    object = NULL;
    ISpatialAudioObjectRenderStream_Release(stream);
    stream = NULL;
    metadata_formats(client);
    hrtf(client, format, event);
    resources(client, format, maximum);
    status = 0;
done:
    if (object)
        ISpatialAudioObject_Release(object);
    if (stream)
        ISpatialAudioObjectRenderStream_Release(stream);
    if (client2)
        ISpatialAudioClient2_Release(client2);
    if (formats)
        IAudioFormatEnumerator_Release(formats);
    if (client)
        ISpatialAudioClient_Release(client);
    if (device)
        IMMDevice_Release(device);
    if (enumerator)
        IMMDeviceEnumerator_Release(enumerator);
    CoTaskMemFree(id);
    CloseHandle(event);
    CoUninitialize();
    printf("{\"observation_exit\":%d}\n", status);
    return status;
}

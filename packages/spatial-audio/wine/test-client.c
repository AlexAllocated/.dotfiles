/* SPDX-License-Identifier: MIT
 * Synthetic Windows spatial audio client. Activate through IMMDevice, not a
 * private renderer API. Its output and HRESULT checks are independently tested.
 */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mmdeviceapi.h>
#include <spatialaudioclient.h>
#include <spatialaudiometadata.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

_Static_assert(sizeof(SpatialAudioObjectRenderStreamActivationParams2) == (sizeof(void *) == 8 ? 44 : 32),
    "Client2 activation must match the packed Windows SDK layout");

#define CHECK(call)                                                                                          \
    do                                                                                                       \
    {                                                                                                        \
        HRESULT h_ = (call);                                                                                 \
        if (FAILED(h_))                                                                                      \
        {                                                                                                    \
            fprintf(stdout, "FAIL line %d hr=%08lx: %s\n", __LINE__, (long)h_, #call);                       \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)
#define EXPECT(call, expected)                                                                               \
    do                                                                                                       \
    {                                                                                                        \
        HRESULT h_ = (call);                                                                                 \
        if (h_ != (expected))                                                                                \
        {                                                                                                    \
            fprintf(                                                                                         \
                stdout, "FAIL line %d got=%08lx expected=%08lx\n", __LINE__, (long)h_, (long)(expected));    \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)
#define REQUIRE(test)                                                                                        \
    do                                                                                                       \
    {                                                                                                        \
        if (!(test))                                                                                         \
        {                                                                                                    \
            fprintf(stdout, "FAIL line %d: %s\n", __LINE__, #test);                                          \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)

int main(int argc, char **argv)
{
    IMMDeviceEnumerator *devices;
    IMMDevice *device;
    ISpatialAudioClient *client;
    ISpatialAudioClient2 *client2;
    UINT32 period, category_period;
    BOOL offload;
    IAudioFormatEnumerator *formats;
    ISpatialAudioObjectRenderStream *stream;
    IAudioClock *clock;
    IAudioClock2 *clock2;
    IAudioStreamVolume *stream_volume;
    ISpatialAudioObject *object, *bed, *extra, *slots[16];
    SpatialAudioObjectRenderStreamActivationParams2 params = { 0 };
    PROPVARIANT activation = { 0 };
    WAVEFORMATEX *format;
    UINT32 maximum, available, frames, bytes, n, i, total = 0;
    BYTE *data;
    BOOL active;
    HANDLE event = CreateEventA(NULL, FALSE, FALSE, NULL);
    LARGE_INTEGER frequency, begin, end;
    const char *report = getenv("SPATIAL_TEST_LOG");
    (void)argv;
    if (report && !freopen(report, "w", stdout))
        return 1;
    if (report)
    {
        setvbuf(stdout, NULL, _IONBF, 0);
    }
    CHECK(CoInitializeEx(NULL, COINIT_MULTITHREADED));
    CHECK(CoCreateInstance(
        &CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&devices));
    CHECK(IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, eRender, eConsole, &device));
    CHECK(IMMDevice_Activate(device, &IID_ISpatialAudioClient, CLSCTX_ALL, NULL, (void **)&client));
    CHECK(ISpatialAudioClient_GetMaxDynamicObjectCount(client, &maximum));
    printf("capacity=%u\n", maximum);
    if (argc > 1)
        return maximum == 0 ? 0 : 2;
    REQUIRE(maximum == 16);
    {
        PROPVARIANT query = { 0 };
        SpatialAudioObjectRenderStreamForMetadataActivationParams metadata = { 0 };
        ISpatialAudioObjectRenderStreamForMetadata *metadata_stream = (void *)1;
        _Static_assert(sizeof(metadata) == (sizeof(void *) == 8 ? 66 : 50), "Metadata SDK packing");
        _Static_assert(sizeof(SpatialAudioObjectRenderStreamForMetadataActivationParams2)
                == (sizeof(void *) == 8 ? 72 : 56),
            "Metadata2 SDK packing");
        EXPECT(ISpatialAudioClient_IsSpatialAudioStreamAvailable(client, &IID_IUnknown, NULL),
            SPTLAUDCLNT_E_STREAM_NOT_AVAILABLE);
        EXPECT(ISpatialAudioClient_IsSpatialAudioStreamAvailable(
                   client, &IID_ISpatialAudioObjectRenderStreamForMetadata, NULL),
            SPTLAUDCLNT_E_STREAM_NOT_AVAILABLE);
        query.vt = VT_CLSID;
        query.puuid = (GUID *)&IID_IUnknown;
        EXPECT(ISpatialAudioClient_IsSpatialAudioStreamAvailable(
                   client, &IID_ISpatialAudioObjectRenderStreamForMetadata, &query),
            SPTLAUDCLNT_E_METADATA_FORMAT_NOT_SUPPORTED);
        query.vt = VT_I4;
        EXPECT(ISpatialAudioClient_IsSpatialAudioStreamAvailable(
                   client, &IID_ISpatialAudioObjectRenderStreamForMetadata, &query),
            E_INVALIDARG);
        query.vt = VT_BLOB;
        query.blob.cbSize = sizeof(metadata);
        query.blob.pBlobData = (BYTE *)&metadata;
        metadata.MetadataFormatId = IID_IUnknown;
        EXPECT(ISpatialAudioClient_ActivateSpatialAudioStream(client, &query,
                   &IID_ISpatialAudioObjectRenderStreamForMetadata, (void **)&metadata_stream),
            SPTLAUDCLNT_E_METADATA_FORMAT_NOT_SUPPORTED);
        REQUIRE(metadata_stream == NULL);
    }
    CHECK(ISpatialAudioClient_GetSupportedAudioObjectFormatEnumerator(client, &formats));
    CHECK(IAudioFormatEnumerator_GetFormat(formats, 0, &format));
    REQUIRE(format->nSamplesPerSec == 48000 && format->nChannels == 1 && format->wBitsPerSample == 32);
    CHECK(ISpatialAudioClient_QueryInterface(client, &IID_ISpatialAudioClient2, (void **)&client2));
    CHECK(ISpatialAudioClient_GetMaxFrameCount(client, format, &period));
    CHECK(ISpatialAudioClient2_IsOffloadCapable(client2, AudioCategory_GameEffects, &offload));
    REQUIRE(!offload);
    CHECK(ISpatialAudioClient2_GetMaxFrameCountForCategory(
        client2, AudioCategory_GameEffects, TRUE, format, &category_period));
    REQUIRE(period == category_period);
    EXPECT(ISpatialAudioClient2_IsOffloadCapable(client2, (AUDIO_STREAM_CATEGORY)-1, &offload), E_INVALIDARG);
    ISpatialAudioClient2_Release(client2);
    params.ObjectFormat = format;
    params.StaticObjectTypeMask = AudioObjectType_FrontCenter;
    params.MinDynamicObjectCount = 1;
    params.MaxDynamicObjectCount = 16;
    params.Category = AudioCategory_GameEffects;
    params.EventHandle = event;
    activation.vt = VT_BLOB;
    activation.blob.cbSize = sizeof(params);
    activation.blob.pBlobData = (BYTE *)&params;
    CHECK(ISpatialAudioClient_ActivateSpatialAudioStream(
        client, &activation, &IID_ISpatialAudioObjectRenderStream, (void **)&stream));
    {
        IUnknown *unsupported = (void *)1;
        UINT64 frequency, position, qpc;
        UINT32 channels;
        EXPECT(ISpatialAudioObjectRenderStream_GetService(stream, &IID_IAudioClock, NULL), E_POINTER);
        EXPECT(ISpatialAudioObjectRenderStream_GetService(stream, &IID_IUnknown, (void **)&unsupported),
            E_NOINTERFACE);
        REQUIRE(!unsupported);
        CHECK(ISpatialAudioObjectRenderStream_GetService(stream, &IID_IAudioClock, (void **)&clock));
        CHECK(ISpatialAudioObjectRenderStream_GetService(stream, &IID_IAudioClock2, (void **)&clock2));
        CHECK(IAudioClock_GetFrequency(clock, &frequency));
        REQUIRE(frequency > 0);
        CHECK(IAudioClock2_GetDevicePosition(clock2, &position, &qpc));
        CHECK(ISpatialAudioObjectRenderStream_GetService(
            stream, &IID_IAudioStreamVolume, (void **)&stream_volume));
        CHECK(IAudioStreamVolume_GetChannelCount(stream_volume, &channels));
        REQUIRE(channels > 0);
    }
    CHECK(
        ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &object));
    CHECK(ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(
        stream, AudioObjectType_FrontCenter, &bed));
    EXPECT(ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(
               stream, AudioObjectType_FrontCenter, &extra),
        SPTLAUDCLNT_E_OBJECT_ALREADY_ACTIVE);
    EXPECT(ISpatialAudioObject_GetBuffer(object, &data, &bytes), SPTLAUDCLNT_E_OUT_OF_ORDER);
    EXPECT(ISpatialAudioObject_SetPosition(object, 1, 0, 0), SPTLAUDCLNT_E_OUT_OF_ORDER);
    for (i = 0; i < 15; i++)
        CHECK(ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(
            stream, AudioObjectType_Dynamic, &slots[i]));
    EXPECT(
        ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &extra),
        SPTLAUDCLNT_E_NO_MORE_OBJECTS);
    for (i = 0; i < 15; i++)
        ISpatialAudioObject_Release(slots[i]);
    CHECK(ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(stream, &available));
    REQUIRE(available == 15);
    CHECK(ISpatialAudioObjectRenderStream_Start(stream));
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&begin);
    for (n = 0; n < 600;)
    {
        REQUIRE(WaitForSingleObject(event, 2000) == WAIT_OBJECT_0);
        CHECK(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &available, &frames));
        if (!frames)
        {
            CHECK(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream));
            continue;
        }
        REQUIRE(available == 15);
        REQUIRE(frames == period);
        if (!n)
        {
            UINT32 a, f;
            EXPECT(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &a, &f),
                SPTLAUDCLNT_E_OUT_OF_ORDER);
            EXPECT(ISpatialAudioObject_SetPosition(bed, 1, 0, 0), SPTLAUDCLNT_E_PROPERTY_NOT_SUPPORTED);
            EXPECT(ISpatialAudioObject_SetVolume(object, NAN), E_INVALIDARG);
            EXPECT(ISpatialAudioObject_SetPosition(object, NAN, 0, 0), E_INVALIDARG);
            EXPECT(ISpatialAudioObject_SetEndOfStream(object, frames + 1), E_INVALIDARG);
        }
        /* One-second stationary positions; last second continuously moves. */
        {
            float x = 0, y = 0, z = -1;
            if (n < 100)
            {
                x = -1;
                z = 0;
            }
            else if (n < 200)
            {
                x = 1;
                z = 0;
            }
            else if (n < 300)
            {
                y = 1;
                z = 0;
            }
            else if (n < 400)
            {
                z = 1;
            }
            else if (n >= 500)
            {
                x = sinf(n * 0.062831853f);
                z = -cosf(n * 0.062831853f);
            }
            CHECK(ISpatialAudioObject_SetPosition(object, x, y, z));
        }
        CHECK(ISpatialAudioObject_SetVolume(object, n >= 400 && n < 450 ? 0 : 1));
        CHECK(ISpatialAudioObject_GetBuffer(object, &data, &bytes));
        REQUIRE(bytes == frames * sizeof(float));
        /* Repeated impulses have broadband energy for direction analysis. */
        for (i = 0; i < frames; i++)
            ((float *)data)[i] = (total + i) % 2400 == 0 ? 0.3f : 0;
        CHECK(ISpatialAudioObject_GetBuffer(bed, &data, &bytes));
        for (i = 0; i < frames; i++)
            ((float *)data)[i] = n >= 450 && n < 500 ? 0.03f * sinf((total + i) * 0.057595865f) : 0;
        if (n == 599)
            CHECK(ISpatialAudioObject_SetEndOfStream(object, frames / 2));
        CHECK(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream));
        total += frames;
        n++;
    }
    QueryPerformanceCounter(&end);
    CHECK(ISpatialAudioObject_IsActive(object, &active));
    REQUIRE(!active);
    EXPECT(ISpatialAudioObject_GetBuffer(object, &data, &bytes), SPTLAUDCLNT_E_RESOURCES_INVALIDATED);
    ISpatialAudioObject_Release(object);
    CHECK(ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(stream, &available));
    REQUIRE(available == 16);
    CHECK(
        ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &extra));
    REQUIRE(WaitForSingleObject(event, 2000) == WAIT_OBJECT_0);
    CHECK(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &available, &frames));
    REQUIRE(frames > 0);
    CHECK(ISpatialAudioObject_GetBuffer(extra, &data, &bytes));
    ((float *)data)[0] = 0.2f;
    CHECK(ISpatialAudioObject_SetEndOfStream(extra, 1));
    CHECK(ISpatialAudioObject_IsActive(extra, &active));
    REQUIRE(!active);
    ISpatialAudioObject_Release(extra);
    /* Releasing after EOS must not discard this final submitted impulse. */
    CHECK(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream));
    CHECK(
        ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &extra));
    REQUIRE(WaitForSingleObject(event, 2000) == WAIT_OBJECT_0);
    CHECK(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &available, &frames));
    REQUIRE(frames > 0);
    /* An object that has never obtained a buffer has not started. */
    CHECK(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream));
    CHECK(ISpatialAudioObject_IsActive(extra, &active));
    REQUIRE(active);
    REQUIRE(WaitForSingleObject(event, 2000) == WAIT_OBJECT_0);
    CHECK(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &available, &frames));
    CHECK(ISpatialAudioObject_GetBuffer(extra, &data, &bytes));
    CHECK(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream));
    REQUIRE(WaitForSingleObject(event, 2000) == WAIT_OBJECT_0);
    CHECK(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &available, &frames));
    CHECK(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream));
    CHECK(ISpatialAudioObject_IsActive(extra, &active));
    REQUIRE(!active);
    ISpatialAudioObject_Release(extra);
    EXPECT(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream), SPTLAUDCLNT_E_OUT_OF_ORDER);
    CHECK(ISpatialAudioObjectRenderStream_Stop(stream));
    CHECK(ISpatialAudioObjectRenderStream_Reset(stream));
    CHECK(ISpatialAudioObject_IsActive(bed, &active));
    REQUIRE(!active);
    ISpatialAudioObject_Release(bed);
    /* Abandoning an update must not leave a released object holding the stream
     * alive forever. No application references remain after these releases. */
    CHECK(
        ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &extra));
    CHECK(ISpatialAudioObjectRenderStream_Start(stream));
    REQUIRE(WaitForSingleObject(event, 2000) == WAIT_OBJECT_0);
    CHECK(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &available, &frames));
    CHECK(ISpatialAudioObject_GetBuffer(extra, &data, &bytes));
    REQUIRE(ISpatialAudioObject_Release(extra) == 0);
    REQUIRE(ISpatialAudioObjectRenderStream_Release(stream) == 0);
    {
        UINT64 frequency;
        UINT32 channels;
        /* Returned services own the underlying client, not the spatial stream.
         * Destroying the stream must stop it without invalidating these refs. */
        CHECK(IAudioClock_GetFrequency(clock, &frequency));
        CHECK(IAudioStreamVolume_GetChannelCount(stream_volume, &channels));
        IAudioClock_Release(clock);
        IAudioClock2_Release(clock2);
        IAudioStreamVolume_Release(stream_volume);
    }
    IAudioFormatEnumerator_Release(formats);
    ISpatialAudioClient_Release(client);
    IMMDevice_Release(device);
    IMMDeviceEnumerator_Release(devices);
    CloseHandle(event);
    CoUninitialize();
    printf("PASS frames=%u audio_seconds=%.6f wall_seconds=%.6f\n", total, total / 48000.,
        (double)(end.QuadPart - begin.QuadPart) / frequency.QuadPart);
    return 0;
}

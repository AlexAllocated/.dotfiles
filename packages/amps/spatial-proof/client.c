/* SPDX-License-Identifier: MIT
 * Synthetic Windows spatial audio client. Activate through IMMDevice, not a
 * private renderer API. Its output and HRESULT checks are independently tested.
 */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mmdeviceapi.h>
#include <spatialaudioclient.h>
#include <stdio.h>
#include <math.h>

#define CHECK(call) do { HRESULT h_ = (call); if (FAILED(h_)) { \
    fprintf(stderr, "FAIL line %d hr=%08lx: %s\n", __LINE__, (long)h_, #call); return 1; } } while (0)
#define EXPECT(call, expected) do { HRESULT h_ = (call); if (h_ != (expected)) { \
    fprintf(stderr, "FAIL line %d got=%08lx expected=%08lx\n", __LINE__, (long)h_, (long)(expected)); return 1; } } while (0)
#define REQUIRE(test) do { if (!(test)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #test); return 1; } } while (0)

int main(int argc, char **argv)
{
    IMMDeviceEnumerator *devices;
    IMMDevice *device;
    ISpatialAudioClient *client;
    IAudioFormatEnumerator *formats;
    ISpatialAudioObjectRenderStream *stream;
    ISpatialAudioObject *object, *bed, *extra, *slots[16];
    SpatialAudioObjectRenderStreamActivationParams params = {0};
    PROPVARIANT activation = {0};
    WAVEFORMATEX *format;
    UINT32 maximum, available, frames, bytes, n, i, total = 0;
    BYTE *data;
    BOOL active;
    HANDLE event = CreateEventA(NULL, FALSE, FALSE, NULL);
    LARGE_INTEGER frequency, begin, end;
    (void)argv;
    CHECK(CoInitializeEx(NULL, COINIT_MULTITHREADED));
    CHECK(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                          &IID_IMMDeviceEnumerator, (void **)&devices));
    CHECK(IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, eRender, eConsole, &device));
    CHECK(IMMDevice_Activate(device, &IID_ISpatialAudioClient, CLSCTX_ALL, NULL, (void **)&client));
    CHECK(ISpatialAudioClient_GetMaxDynamicObjectCount(client, &maximum));
    printf("capacity=%u\n", maximum);
    if (argc > 1) return maximum == 0 ? 0 : 2;
    REQUIRE(maximum == 16);
    CHECK(ISpatialAudioClient_GetSupportedAudioObjectFormatEnumerator(client, &formats));
    CHECK(IAudioFormatEnumerator_GetFormat(formats, 0, &format));
    REQUIRE(format->nSamplesPerSec == 48000 && format->nChannels == 1 && format->wBitsPerSample == 32);
    params.ObjectFormat = format;
    params.StaticObjectTypeMask = AudioObjectType_FrontCenter;
    params.MinDynamicObjectCount = 1;
    params.MaxDynamicObjectCount = 16;
    params.Category = AudioCategory_GameEffects;
    params.EventHandle = event;
    activation.vt = VT_BLOB;
    activation.blob.cbSize = sizeof(params);
    activation.blob.pBlobData = (BYTE *)&params;
    CHECK(ISpatialAudioClient_ActivateSpatialAudioStream(client, &activation,
          &IID_ISpatialAudioObjectRenderStream, (void **)&stream));
    CHECK(ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &object));
    CHECK(ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_FrontCenter, &bed));
    EXPECT(ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_FrontCenter, &extra), SPTLAUDCLNT_E_OBJECT_ALREADY_ACTIVE);
    EXPECT(ISpatialAudioObject_GetBuffer(object, &data, &bytes), SPTLAUDCLNT_E_OUT_OF_ORDER);
    EXPECT(ISpatialAudioObject_SetPosition(object, 1, 0, 0), SPTLAUDCLNT_E_OUT_OF_ORDER);
    for (i = 0; i < 15; i++) CHECK(ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &slots[i]));
    EXPECT(ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &extra), SPTLAUDCLNT_E_NO_MORE_OBJECTS);
    for (i = 0; i < 15; i++) ISpatialAudioObject_Release(slots[i]);
    CHECK(ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(stream, &available));
    REQUIRE(available == 15);
    CHECK(ISpatialAudioObjectRenderStream_Start(stream));
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&begin);
    for (n = 0; n < 600; ) {
        REQUIRE(WaitForSingleObject(event, 2000) == WAIT_OBJECT_0);
        CHECK(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &available, &frames));
        if (!frames) { CHECK(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream)); continue; }
        REQUIRE(available == 15);
        if (!n) {
            UINT32 a, f;
            EXPECT(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &a, &f), SPTLAUDCLNT_E_OUT_OF_ORDER);
            EXPECT(ISpatialAudioObject_SetPosition(bed, 1, 0, 0), SPTLAUDCLNT_E_PROPERTY_NOT_SUPPORTED);
            EXPECT(ISpatialAudioObject_SetVolume(object, NAN), E_INVALIDARG);
            EXPECT(ISpatialAudioObject_SetPosition(object, NAN, 0, 0), E_INVALIDARG);
            EXPECT(ISpatialAudioObject_SetEndOfStream(object, frames+1), E_INVALIDARG);
        }
        /* One-second stationary positions; last second continuously moves. */
        {
            float x = 0, y = 0, z = -1;
            if (n < 100) { x = -1; z = 0; }
            else if (n < 200) { x = 1; z = 0; }
            else if (n < 300) { y = 1; z = 0; }
            else if (n < 400) { z = 1; }
            else if (n >= 500) { x = sinf(n*0.062831853f); z = -cosf(n*0.062831853f); }
            CHECK(ISpatialAudioObject_SetPosition(object, x, y, z));
        }
        CHECK(ISpatialAudioObject_SetVolume(object, n >= 400 && n < 450 ? 0 : 1));
        CHECK(ISpatialAudioObject_GetBuffer(object, &data, &bytes));
        REQUIRE(bytes == frames*sizeof(float));
        /* Repeated impulses have broadband energy for direction analysis. */
        for (i = 0; i < frames; i++) ((float *)data)[i] = (total+i)%2400 == 0 ? 0.3f : 0;
        CHECK(ISpatialAudioObject_GetBuffer(bed, &data, &bytes));
        for (i = 0; i < frames; i++) ((float *)data)[i] = n >= 450 && n < 500 ? 0.03f*sinf((total+i)*0.057595865f) : 0;
        if (n == 599) CHECK(ISpatialAudioObject_SetEndOfStream(object, frames/2));
        CHECK(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream));
        total += frames;
        n++;
    }
    QueryPerformanceCounter(&end);
    CHECK(ISpatialAudioObject_IsActive(object, &active)); REQUIRE(!active);
    EXPECT(ISpatialAudioObject_GetBuffer(object, &data, &bytes), SPTLAUDCLNT_E_RESOURCES_INVALIDATED);
    ISpatialAudioObject_Release(object);
    CHECK(ISpatialAudioObjectRenderStream_GetAvailableDynamicObjectCount(stream, &available)); REQUIRE(available == 16);
    CHECK(ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &extra));
    REQUIRE(WaitForSingleObject(event, 2000) == WAIT_OBJECT_0);
    CHECK(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &available, &frames));
    REQUIRE(frames > 0);
    CHECK(ISpatialAudioObject_GetBuffer(extra, &data, &bytes));
    ((float *)data)[0] = 0.2f;
    CHECK(ISpatialAudioObject_SetEndOfStream(extra, 1));
    CHECK(ISpatialAudioObject_IsActive(extra, &active)); REQUIRE(!active);
    ISpatialAudioObject_Release(extra);
    /* Releasing after EOS must not discard this final submitted impulse. */
    CHECK(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream));
    CHECK(ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &extra));
    REQUIRE(WaitForSingleObject(event, 2000) == WAIT_OBJECT_0);
    CHECK(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &available, &frames));
    REQUIRE(frames > 0);
    /* Omitted GetBuffer implicitly ends both remaining objects. */
    CHECK(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream));
    CHECK(ISpatialAudioObject_IsActive(extra, &active)); REQUIRE(!active);
    ISpatialAudioObject_Release(extra);
    EXPECT(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream), SPTLAUDCLNT_E_OUT_OF_ORDER);
    CHECK(ISpatialAudioObjectRenderStream_Stop(stream));
    CHECK(ISpatialAudioObjectRenderStream_Reset(stream));
    CHECK(ISpatialAudioObject_IsActive(bed, &active)); REQUIRE(!active);
    ISpatialAudioObject_Release(bed);
    ISpatialAudioObjectRenderStream_Release(stream);
    IAudioFormatEnumerator_Release(formats);
    ISpatialAudioClient_Release(client);
    IMMDevice_Release(device);
    IMMDeviceEnumerator_Release(devices);
    CloseHandle(event);
    CoUninitialize();
    printf("PASS frames=%u audio_seconds=%.6f wall_seconds=%.6f\n", total, total/48000., (double)(end.QuadPart-begin.QuadPart)/frequency.QuadPart);
    return 0;
}

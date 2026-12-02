/* SPDX-License-Identifier: MIT
 * Local implementation regression, not native Windows conformance evidence.
 */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mmdeviceapi.h>
#include <spatialaudiohrtf.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#define REQUIRE(test)                                                                                        \
    do                                                                                                       \
    {                                                                                                        \
        if (!(test))                                                                                         \
        {                                                                                                    \
            printf("FAIL line %d: %s\n", __LINE__, #test);                                                   \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)
#define CHECK(call) REQUIRE((call) == S_OK)
#define EXPECT(call, hr) REQUIRE((call) == (hr))
_Static_assert(
    sizeof(SpatialAudioHrtfActivationParams2) == (sizeof(void *) == 8 ? 76 : 48), "HRTF SDK packing");

int main(void)
{
    IMMDeviceEnumerator *enumerator;
    IMMDevice *device;
    ISpatialAudioClient *client;
    IAudioFormatEnumerator *formats;
    ISpatialAudioObjectRenderStreamForHrtf *stream;
    ISpatialAudioObjectForHrtf *object;
    IUnknown *unknown, *base;
    ISpatialAudioObject *ordinary;
    SpatialAudioHrtfActivationParams2 params = { 0 };
    SpatialAudioHrtfOrientation orientation = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    SpatialAudioHrtfDirectivityUnion directivity = { 0 };
    SpatialAudioHrtfDistanceDecay decay
        = { SpatialAudioHrtfDistanceDecay_CustomDecay, 3.98f, .00001585f, 1, 100 };
    SpatialAudioHrtfEnvironmentType environment = SpatialAudioHrtfEnvironment_Outdoors;
    PROPVARIANT activation = { 0 };
    WAVEFORMATEX *format;
    HANDLE event = CreateEventA(NULL, FALSE, FALSE, NULL);
    UINT32 capacity, available, frames, bytes, block, i;
    BYTE *data;
    BOOL active;
    const char *report = getenv("SPATIAL_TEST_LOG");
    if (report && !freopen(report, "w", stdout))
        return 1;
    setvbuf(stdout, NULL, _IONBF, 0);
    CHECK(CoInitializeEx(NULL, COINIT_MULTITHREADED));
    CHECK(CoCreateInstance(
        &CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&enumerator));
    CHECK(IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device));
    CHECK(IMMDevice_Activate(device, &IID_ISpatialAudioClient, CLSCTX_ALL, NULL, (void **)&client));
    CHECK(ISpatialAudioClient_GetMaxDynamicObjectCount(client, &capacity));
    printf("capacity=%u\n", capacity);
    CHECK(ISpatialAudioClient_IsSpatialAudioStreamAvailable(
        client, &IID_ISpatialAudioObjectRenderStreamForHrtf, NULL));
    CHECK(ISpatialAudioClient_GetSupportedAudioObjectFormatEnumerator(client, &formats));
    CHECK(IAudioFormatEnumerator_GetFormat(formats, 0, &format));
    params.ObjectFormat = format;
    params.MinDynamicObjectCount = 1;
    params.MaxDynamicObjectCount = 16;
    params.Category = AudioCategory_GameEffects;
    params.EventHandle = event;
    params.Environment = &environment;
    params.Orientation = &orientation;
    activation.vt = VT_BLOB;
    activation.blob.cbSize = sizeof(params);
    activation.blob.pBlobData = (BYTE *)&params;
    params.Options = SPATIAL_AUDIO_STREAM_OPTIONS_OFFLOAD;
    EXPECT(ISpatialAudioClient_ActivateSpatialAudioStream(
               client, &activation, &IID_ISpatialAudioObjectRenderStreamForHrtf, (void **)&stream),
        AUDCLNT_E_ENDPOINT_OFFLOAD_NOT_CAPABLE);
    params.Options = SPATIAL_AUDIO_STREAM_OPTIONS_NONE;
    CHECK(ISpatialAudioClient_ActivateSpatialAudioStream(
        client, &activation, &IID_ISpatialAudioObjectRenderStreamForHrtf, (void **)&stream));
    /* Activation must copy defaults, not retain the application's pointers. */
    orientation[0] = NAN;
    environment = (SpatialAudioHrtfEnvironmentType)99;
    CHECK(ISpatialAudioObjectRenderStreamForHrtf_QueryInterface(stream, &IID_IUnknown, (void **)&unknown));
    CHECK(ISpatialAudioObjectRenderStreamForHrtf_QueryInterface(
        stream, &IID_ISpatialAudioObjectRenderStreamBase, (void **)&base));
    REQUIRE(unknown == base && unknown == (IUnknown *)stream);
    IUnknown_Release(base);
    IUnknown_Release(unknown);
    CHECK(ISpatialAudioObjectRenderStreamForHrtf_ActivateSpatialAudioObjectForHrtf(
        stream, AudioObjectType_Dynamic, &object));
    EXPECT(ISpatialAudioObjectForHrtf_QueryInterface(object, &IID_ISpatialAudioObject, (void **)&ordinary),
        E_NOINTERFACE);
    CHECK(ISpatialAudioObjectForHrtf_QueryInterface(object, &IID_ISpatialAudioObjectBase, (void **)&base));
    REQUIRE(base == (IUnknown *)object);
    IUnknown_Release(base);
    EXPECT(ISpatialAudioObjectForHrtf_SetGain(object, -6), SPTLAUDCLNT_E_OUT_OF_ORDER);
    CHECK(ISpatialAudioObjectRenderStreamForHrtf_Start(stream));
    for (block = 0; block < 300; ++block)
    {
        REQUIRE(WaitForSingleObject(event, 2000) == WAIT_OBJECT_0);
        CHECK(ISpatialAudioObjectRenderStreamForHrtf_BeginUpdatingAudioObjects(stream, &available, &frames));
        REQUIRE(frames && frames <= 1024 && available == 15);
        if (!block)
        {
            EXPECT(ISpatialAudioObjectForHrtf_SetGain(object, -6), SPTLAUDCLNT_E_PROPERTY_NOT_SUPPORTED);
            EXPECT(ISpatialAudioObjectForHrtf_SetOrientation(object, &orientation), E_INVALIDARG);
            EXPECT(ISpatialAudioObjectForHrtf_SetOrientation(object, NULL), E_POINTER);
            CHECK(ISpatialAudioObjectForHrtf_SetDistanceDecay(object, &decay));
            EXPECT(ISpatialAudioObjectForHrtf_SetGain(object, NAN), E_INVALIDARG);
            CHECK(ISpatialAudioObjectForHrtf_SetGain(object, -6));
            EXPECT(ISpatialAudioObjectForHrtf_SetEnvironment(object, environment), E_INVALIDARG);
            CHECK(ISpatialAudioObjectForHrtf_SetEnvironment(object, SpatialAudioHrtfEnvironment_Small));
            directivity.Cardiod.directivity.Type = SpatialAudioHrtfDirectivity_Cardioid;
            directivity.Cardiod.directivity.Scaling = 1;
            directivity.Cardiod.Order = 1;
            CHECK(ISpatialAudioObjectForHrtf_SetDirectivity(object, &directivity));
        }
        orientation[0] = orientation[8] = -1;
        CHECK(ISpatialAudioObjectForHrtf_SetOrientation(object, &orientation));
        CHECK(ISpatialAudioObjectForHrtf_SetPosition(object, sinf(block * .02f), 0, -1));
        CHECK(ISpatialAudioObjectForHrtf_GetBuffer(object, &data, &bytes));
        REQUIRE(bytes == frames * sizeof(float));
        for (i = 0; i < frames; ++i)
            ((float *)data)[i] = i == 0 ? .2f : 0;
        CHECK(ISpatialAudioObjectRenderStreamForHrtf_EndUpdatingAudioObjects(stream));
    }
    REQUIRE(WaitForSingleObject(event, 2000) == WAIT_OBJECT_0);
    CHECK(ISpatialAudioObjectRenderStreamForHrtf_BeginUpdatingAudioObjects(stream, &available, &frames));
    CHECK(ISpatialAudioObjectForHrtf_GetBuffer(object, &data, &bytes));
    CHECK(ISpatialAudioObjectForHrtf_SetEndOfStream(object, 1));
    CHECK(ISpatialAudioObjectForHrtf_IsActive(object, &active));
    REQUIRE(!active);
    REQUIRE(ISpatialAudioObjectForHrtf_Release(object) == 0);
    CHECK(ISpatialAudioObjectRenderStreamForHrtf_EndUpdatingAudioObjects(stream));
    CHECK(ISpatialAudioObjectRenderStreamForHrtf_Stop(stream));
    CHECK(ISpatialAudioObjectRenderStreamForHrtf_Reset(stream));
    REQUIRE(ISpatialAudioObjectRenderStreamForHrtf_Release(stream) == 0);
    /* Original packed activation, without Client2 options, remains usable. */
    activation.blob.cbSize = sizeof(SpatialAudioHrtfActivationParams);
    params.Orientation = NULL;
    params.Environment = NULL;
    CHECK(ISpatialAudioClient_ActivateSpatialAudioStream(
        client, &activation, &IID_ISpatialAudioObjectRenderStreamForHrtf, (void **)&stream));
    REQUIRE(ISpatialAudioObjectRenderStreamForHrtf_Release(stream) == 0);
    IAudioFormatEnumerator_Release(formats);
    ISpatialAudioClient_Release(client);
    IMMDevice_Release(device);
    IMMDeviceEnumerator_Release(enumerator);
    CloseHandle(event);
    CoUninitialize();
    puts("PASS: HRTF activation, COM identity, copied defaults, gain, decay, directivity, environment, "
         "lifetime");
    return 0;
}

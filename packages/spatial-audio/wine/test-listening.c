/* SPDX-License-Identifier: MIT
 * A nonperiodic static reference alongside a moving spatial object. The
 * isolated Linux integration test compares capture against the source PCM.
 */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mmdeviceapi.h>
#include <spatialaudioclient.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#define CHECK(call)                                                                                          \
    do                                                                                                       \
    {                                                                                                        \
        HRESULT hr = (call);                                                                                 \
        if (FAILED(hr))                                                                                      \
        {                                                                                                    \
            fprintf(stderr, "%s: %08lx\n", #call, (long)hr);                                                 \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)

int main(void)
{
    IMMDeviceEnumerator *devices;
    IMMDevice *device;
    ISpatialAudioClient *client;
    IAudioFormatEnumerator *formats;
    ISpatialAudioObjectRenderStream *stream;
    ISpatialAudioObject *object, *bed;
    WAVEFORMATEX *format;
    SpatialAudioObjectRenderStreamActivationParams params = { 0 };
    PROPVARIANT activation = { 0 };
    HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
    uint32_t random = 1, total = 0;
    UINT32 available, frames, bytes, i;
    BYTE *buffer;
    CHECK(CoInitializeEx(NULL, COINIT_MULTITHREADED));
    CHECK(CoCreateInstance(
        &CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&devices));
    CHECK(IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, eRender, eConsole, &device));
    CHECK(IMMDevice_Activate(device, &IID_ISpatialAudioClient, CLSCTX_ALL, NULL, (void **)&client));
    CHECK(ISpatialAudioClient_GetSupportedAudioObjectFormatEnumerator(client, &formats));
    CHECK(IAudioFormatEnumerator_GetFormat(formats, 0, &format));
    params.ObjectFormat = format;
    params.StaticObjectTypeMask = AudioObjectType_LowFrequency;
    params.MinDynamicObjectCount = params.MaxDynamicObjectCount = 1;
    params.Category = AudioCategory_GameEffects;
    params.EventHandle = event;
    activation.vt = VT_BLOB;
    activation.blob.cbSize = sizeof(params);
    activation.blob.pBlobData = (BYTE *)&params;
    CHECK(ISpatialAudioClient_ActivateSpatialAudioStream(
        client, &activation, &IID_ISpatialAudioObjectRenderStream, (void **)&stream));
    CHECK(
        ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(stream, AudioObjectType_Dynamic, &object));
    CHECK(ISpatialAudioObjectRenderStream_ActivateSpatialAudioObject(
        stream, AudioObjectType_LowFrequency, &bed));
    CHECK(ISpatialAudioObjectRenderStream_Start(stream));
    while (total < 48000 * 30)
    {
        if (WaitForSingleObject(event, 2000) != WAIT_OBJECT_0)
            return 2;
        CHECK(ISpatialAudioObjectRenderStream_BeginUpdatingAudioObjects(stream, &available, &frames));
        if (frames)
        {
            const float angle = total / 48000.f;
            CHECK(ISpatialAudioObject_SetPosition(object, sinf(angle), .2f, -cosf(angle)));
            CHECK(ISpatialAudioObject_GetBuffer(object, &buffer, &bytes));
            for (i = 0; i < frames; ++i)
                ((float *)buffer)[i] = .02f * sinf((total + i) * .057595865f);
            CHECK(ISpatialAudioObject_GetBuffer(bed, &buffer, &bytes));
            for (i = 0; i < frames; ++i)
            {
                random = random * 1664525u + 1013904223u;
                ((float *)buffer)[i] = ((int)(random >> 16) - 32768) / 1048576.f;
            }
        }
        CHECK(ISpatialAudioObjectRenderStream_EndUpdatingAudioObjects(stream));
        total += frames;
    }
    CHECK(ISpatialAudioObjectRenderStream_Stop(stream));
    ISpatialAudioObject_Release(bed);
    ISpatialAudioObject_Release(object);
    ISpatialAudioObjectRenderStream_Release(stream);
    IAudioFormatEnumerator_Release(formats);
    ISpatialAudioClient_Release(client);
    IMMDevice_Release(device);
    IMMDeviceEnumerator_Release(devices);
    CloseHandle(event);
    CoUninitialize();
    return 0;
}

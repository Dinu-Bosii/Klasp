#pragma once
#include "platform/windows/devices.hpp"
#include "platform/windows/priority.hpp"
#include <ks.h>
#include <ksmedia.h>

inline bool isStereo48kFloat(const WAVEFORMATEX& f) {
    if (f.nChannels != 2 || f.nSamplesPerSec != 48000 || f.wBitsPerSample != 32)
        return false;
    if (f.wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (f.wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        f.cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
        return IsEqualGUID(reinterpret_cast<const WAVEFORMATEXTENSIBLE&>(f).SubFormat,
                           KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
    }
    return false;
}

struct Event {
    HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Event() { if (!handle) throw HRESULT_FROM_WIN32(GetLastError()); }
    Event(const Event&) = delete;
    ~Event() { CloseHandle(handle); }
};

struct Stream {
    Event ready;
    ComPtr<IAudioClient> client;
    UINT32 capacity{};
    UINT32 periodFrames{};
    bool lowLatencyActive = false;
    explicit Stream(IMMDevice* device, bool lowLatency = false) {
        if (lowLatency) {
            ComPtr<IAudioClient3> client3;
            if (SUCCEEDED(device->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr,
                                           reinterpret_cast<void**>(client3.GetAddressOf()))) && client3) {
                WAVEFORMATEX* mix = nullptr;
                if (SUCCEEDED(client3->GetMixFormat(&mix)) && mix) {
                    struct MixGuard { WAVEFORMATEX* p; ~MixGuard() { CoTaskMemFree(p); } } guard{mix};
                    UINT32 defPeriod = 0, fundPeriod = 0, minPeriod = 0, maxPeriod = 0;
                    if (isStereo48kFloat(*mix) &&
                        SUCCEEDED(client3->GetSharedModeEnginePeriod(mix, &defPeriod, &fundPeriod, &minPeriod, &maxPeriod)) &&
                        minPeriod > 0 && minPeriod < defPeriod &&
                        SUCCEEDED(client3->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, minPeriod, mix, nullptr))) {
                        client = client3;
                        periodFrames = minPeriod;
                        lowLatencyActive = true;
                    }
                }
            }
        }
        if (!lowLatencyActive) {
            check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                   reinterpret_cast<void**>(client.GetAddressOf())));
            WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 384000, 8, 32, 0};
            DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                          AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, &format, nullptr));
        }
        check(client->SetEventHandle(ready.handle));
        check(client->GetBufferSize(&capacity));
    }
    ~Stream() { client->Stop(); }
};

template<class Submit>
inline void capture(IAudioCaptureClient* source, Submit&& submit) {
    UINT32 frames;
    check(source->GetNextPacketSize(&frames));
    while (frames) {
        BYTE* bytes;
        DWORD flags;
        check(source->GetBuffer(&bytes, &frames, &flags, nullptr, nullptr));
        submit(flags & AUDCLNT_BUFFERFLAGS_SILENT ? nullptr :
                    reinterpret_cast<float*>(bytes), frames);
        check(source->ReleaseBuffer(frames));
        check(source->GetNextPacketSize(&frames));
    }
}

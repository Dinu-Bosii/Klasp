#pragma once
#include "devices.hpp"
#include "priority.hpp"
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

template<class Client, class Client3>
struct BasicStream {
    Event ready;
    ComPtr<Client> client;
    UINT32 capacity{};
    UINT32 periodFrames{};
    bool lowLatencyActive = false;
    template<class Device>
    explicit BasicStream(Device* device, bool lowLatency = false) {
        if (lowLatency) {
            ComPtr<Client3> client3;
            if (SUCCEEDED(device->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr,
                                           reinterpret_cast<void**>(client3.GetAddressOf()))) && client3) {
                WAVEFORMATEX* mix = nullptr;
                if (SUCCEEDED(client3->GetMixFormat(&mix)) && mix) {
                    struct MixGuard { WAVEFORMATEX* p; ~MixGuard() { CoTaskMemFree(p); } } guard{mix};
                    UINT32 defPeriod = 0, fundPeriod = 0, minPeriod = 0, maxPeriod = 0;
                    if (isStereo48kFloat(*mix) &&
                        SUCCEEDED(client3->GetSharedModeEnginePeriod(mix, &defPeriod, &fundPeriod, &minPeriod, &maxPeriod)) &&
                        minPeriod > 0 && minPeriod < defPeriod &&
                        SUCCEEDED(client3->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, minPeriod, mix, nullptr)) &&
                        SUCCEEDED(client3->SetEventHandle(ready.handle)) &&
                        SUCCEEDED(client3->GetBufferSize(&capacity))) {
                        client = client3;
                        periodFrames = minPeriod;
                        lowLatencyActive = true;
                        return;
                    }
                }
            }
        }
        check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                               reinterpret_cast<void**>(client.GetAddressOf())));
        WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 384000, 8, 32, 0};
        DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                      AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, &format, nullptr));
        check(client->SetEventHandle(ready.handle));
        check(client->GetBufferSize(&capacity));
    }
    ~BasicStream() { client->Stop(); }
};

using Stream = BasicStream<IAudioClient, IAudioClient3>;

struct CaptureStats {
    bool seenPacket = false;
    unsigned startupDiscontinuities = 0;
    unsigned discontinuities = 0;
};

template<class Source, class Submit>
inline void capture(Source* source, UINT32 budget, Submit&& submit, CaptureStats* stats = nullptr) {
    // Yield to render after one endpoint buffer even if capture keeps refilling.
    bool pulled = false;
    while (budget) {
        UINT32 frames;
        check(source->GetNextPacketSize(&frames));
        if (!frames || (pulled && frames > budget)) return;
        BYTE* bytes;
        DWORD flags;
        check(source->GetBuffer(&bytes, &frames, &flags, nullptr, nullptr));
        if (!frames) return;
        if (stats) {
            if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) {
                if (!stats->seenPacket) ++stats->startupDiscontinuities;
                else ++stats->discontinuities;
            }
            stats->seenPacket = true;
        }
        submit(flags & AUDCLNT_BUFFERFLAGS_SILENT ? nullptr :
                    reinterpret_cast<float*>(bytes), frames);
        check(source->ReleaseBuffer(frames));
        pulled = true;
        if (frames >= budget) return;
        budget -= frames;
    }
}

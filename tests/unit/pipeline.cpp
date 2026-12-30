#include "audio/pipeline.hpp"
#include "audio/buffer.hpp"
#include "audio/latency.hpp"
#include "../../src/platform/include/platform/windows/wasapi.hpp"
#include <limits>
#include <memory>
#include <thread>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")

namespace {
enum class Failure { none, initialize, event, size, bothEvents };

struct Client {
    Failure failure;
    bool fast;
    ULONG refs = 0;
    HANDLE event = nullptr;
    bool initialized = false;
    ULONG AddRef() { return ++refs; }
    ULONG Release() { return --refs; }
    HRESULT GetMixFormat(WAVEFORMATEX** mix) {
        *mix = static_cast<WAVEFORMATEX*>(CoTaskMemAlloc(sizeof(WAVEFORMATEX)));
        if (!*mix) return E_OUTOFMEMORY;
        **mix = {WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 384000, 8, 32, 0};
        return S_OK;
    }
    HRESULT GetSharedModeEnginePeriod(const WAVEFORMATEX*, UINT32* def, UINT32* step,
                                      UINT32* minimum, UINT32* maximum) {
        *def = *maximum = 480;
        *minimum = *step = 96;
        return S_OK;
    }
    HRESULT InitializeSharedAudioStream(DWORD flags, UINT32 period, const WAVEFORMATEX*, LPCGUID) {
        initialized = fast && period == 96 && flags == AUDCLNT_STREAMFLAGS_EVENTCALLBACK &&
                      failure != Failure::initialize;
        return initialized ? S_OK : E_FAIL;
    }
    HRESULT Initialize(AUDCLNT_SHAREMODE mode, DWORD flags, REFERENCE_TIME, REFERENCE_TIME,
                       const WAVEFORMATEX* format, LPCGUID) {
        initialized = !fast && mode == AUDCLNT_SHAREMODE_SHARED && isStereo48kFloat(*format) &&
                      (flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK);
        return initialized ? S_OK : E_FAIL;
    }
    HRESULT SetEventHandle(HANDLE h) {
        if (!initialized || event || (fast && failure == Failure::event)) return E_FAIL;
        if (failure == Failure::bothEvents) return fast ? E_FAIL : E_ACCESSDENIED;
        event = h;
        return S_OK;
    }
    HRESULT GetBufferSize(UINT32* size) {
        *size = fast ? 192 : 960;
        return event && !(fast && failure == Failure::size) ? S_OK : E_FAIL;
    }
    void Stop() {}
};

struct Device {
    Client fast, standard;
    bool tried = false;
    HRESULT Activate(REFIID id, DWORD, PROPVARIANT*, void** out) {
        if (id == __uuidof(IAudioClient3)) {
            tried = true;
            fast.AddRef();
            *out = &fast;
        } else if (id == __uuidof(IAudioClient) && !fast.refs) {
            standard.AddRef();
            *out = &standard;
        } else return E_NOINTERFACE;
        return S_OK;
    }
};

struct Capture {
    unsigned released = 0;
    UINT32 packet = 2;
    unsigned calls = 0;
    HRESULT GetNextPacketSize(UINT32* frames) {
        *frames = released < 10 ? packet : 0;
        return S_OK;
    }
    HRESULT GetBuffer(BYTE** bytes, UINT32* frames, DWORD* flags, UINT64*, UINT64*) {
        *frames = packet;
        *bytes = nullptr;
        *flags = AUDCLNT_BUFFERFLAGS_SILENT;
        if (calls == 0 || calls == 2) *flags |= AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY;
        ++calls;
        return S_OK;
    }
    HRESULT ReleaseBuffer(UINT32 frames) { released += frames; return S_OK; }
};

bool delayRecovery() {
    constexpr float high = std::numeric_limits<float>::max();
    auto stage = std::make_unique<vstmic::StageDelay>();
    float dry[]{-high, -high}, wet[]{high, high};
    for (unsigned i = 0; i < 240; ++i) {
        wet[0] = wet[1] = high;
        stage->mix(dry, wet, 1, 0, true);
    }
    stage->mix(dry, wet, 1, 0, false);
    if (wet[0] != high || wet[1] != high) return false;
    for (unsigned i = 0; i < 240; ++i) {
        stage->mix(dry, wet, 1, 0, false);
        if (!std::isfinite(wet[0]) || !std::isfinite(wet[1])) return false;
    }
    if (wet[0] != -high || wet[1] != -high) return false;

    // Constant audio has no unique lag, even if a float dot product overflows.
    auto probe = std::make_unique<vstmic::DelayProbe>();
    std::vector<float> constant(36000, high);
    return probe->append(constant.data(), constant.data(), 18000) && !probe->measure();
}

bool streams() {
    Device captureDevice{{Failure::none, true}, {Failure::none, false}};
    BasicStream<Client, Client> input(&captureDevice);
    if (captureDevice.tried || input.lowLatencyActive || input.capacity != 960 ||
        input.client.Get() != &captureDevice.standard) return false;

    for (auto f : {Failure::none, Failure::initialize, Failure::event, Failure::size, Failure::bothEvents}) {
        Device device{{f, true}, {f, false}};
        try {
            BasicStream<Client, Client> stream(&device, true);
            const bool low = f == Failure::none;
            auto& chosen = low ? device.fast : device.standard;
            if (f == Failure::bothEvents || !device.tried || stream.client.Get() != &chosen ||
                stream.lowLatencyActive != low || stream.periodFrames != (low ? 96u : 0u) ||
                stream.capacity != (low ? 192u : 960u) || chosen.event != stream.ready.handle) return false;
        } catch (HRESULT error) {
            if (f != Failure::bothEvents || error != E_ACCESSDENIED) return false;
        }
        if (device.fast.refs || device.standard.refs) return false;
    }
    return true;
}
}

int main() {
    try {
        if (!streams()) return 15;
    } catch (HRESULT) { return 15; }
    if (!delayRecovery()) return 20;
    Capture source;
    unsigned submitted = 0;
    capture(&source, 4, [&](const float* data, unsigned n) { if (!data) submitted += n; });
    if (submitted != 4 || source.released != 4) return 16;
    {
        Capture odd{0, 3};
        unsigned oddSubmitted = 0;
        CaptureStats capStats{};
        capture(&odd, 4, [&](const float* data, unsigned n) { if (!data) oddSubmitted += n; }, &capStats);
        if (oddSubmitted != 3 || odd.released != 3) return 21;
        if (capStats.startupDiscontinuities != 1 || capStats.discontinuities != 0) return 23;
        Capture disc{0, 2};
        CaptureStats discStats{};
        capture(&disc, 10, [&](const float*, unsigned) {}, &discStats);
        if (discStats.startupDiscontinuities != 1 || discStats.discontinuities != 1) return 24;
        Capture oversized{0, 5};
        unsigned overSubmitted = 0;
        capture(&oversized, 4, [&](const float* data, unsigned n) { if (!data) overSubmitted += n; });
        if (overSubmitted != 5 || oversized.released != 5) return 22;
    }
    {
        constexpr float high = std::numeric_limits<float>::max();
        float pair[]{high, high, high, high};
        Buffer dry(2);
        dry.push(pair, 2, 2);
        dry.render(pair, 1, 2, true);
        if (pair[0] != high || pair[1] != high) return 17;
        vstmic::Pipeline<1> extreme;
        if (!extreme.submit(pair, 1)) return 18;
        bool finite = false;
        extreme.processOne([&](auto& samples, unsigned, auto) {
            finite = samples[0] == high && samples[1] == high;
            return 0u;
        });
        if (!finite) return 19;
    }
    vstmic::Pipeline<4, 2> queue;
    if (queue.submit(nullptr, 5) || queue.submit(nullptr, 0)) return 1;
    if (!queue.submit(nullptr, 4) || !queue.submit(nullptr, 4) || queue.submit(nullptr, 1)) return 2;
    auto transform = [](auto& data, unsigned frames, auto) {
        for (unsigned i = 0; i < frames * 2; ++i) data[i] *= 2;
        return 0u;
    };
    unsigned seen = 0;
    queue.drain([&](float*, unsigned, size_t, unsigned) { ++seen; });
    if (seen || !queue.processOne(transform) || !queue.processOne(transform)) return 3;
    queue.drain([&](float* data, unsigned n, size_t, unsigned) {
        if (n == 4 && data[0] == 0) ++seen;
    });
    if (seen != 2) return 4;
    // Freeze DSP across ring wrap and queue exhaustion. Dry audio must
    // still arrive in order, and neither stale reply may rewrite the ring.
    Buffer ring(5);
    ring.push(nullptr, 1, 2);
    float rendered[8]{};
    for (int i = 0; i < 1300; ++i) {
        float packet[8];
        std::fill_n(packet, 8, float(i+1));
        if (queue.submit(packet, 4, ring.position()) != (i < 2)) return 9;
        ring.push(packet, 4, 2);
        ring.render(rendered, 4, 2);
        for (int j = 0; j < 8; ++j)
            if (rendered[j] != float(i + (j >= 2))) return 6;
        if (ring.underruns) return 8;
    }
    while (queue.processOne(transform)) {}
    unsigned replies = 0;
    bool stale = false;
    queue.drain([&](float* data, unsigned n, size_t start, unsigned) {
        stale |= start != 1 + 4 * replies++ || n != 4;
        stale |= ring.complete(start, data, n);
    });
    if (replies != 2 || stale || !ring.fallback) return 7;

    Buffer fresh(5);
    fresh.push(nullptr, 1, 2);
    float input[8]{1,1,1,1,1,1,1,1};
    if (!queue.submit(input, 4, fresh.position())) return 10;
    fresh.push(input, 4, 2);
    if (!queue.processOne(transform)) return 11;
    unsigned accepted = 0;
    replies = 0;
    queue.drain([&](float* data, unsigned n, size_t start, unsigned) {
        ++replies;
        if (start == 1 && n == 4 && fresh.complete(start, data, n)) ++accepted;
    });
    std::fill_n(rendered, 8, -1.f);
    fresh.render(rendered, 4, 2);
    if (replies != 1 || accepted != 1 || fresh.fallback != 1 || fresh.underruns) return 12;
    if (rendered[0] != 0 || rendered[1] != 0) return 13;
    for (int j = 2; j < 8; ++j)
        if (!(rendered[j] > 1 && rendered[j] <= 2)) return 14;
    std::jthread worker([&](std::stop_token stop) {
        while (!stop.stop_requested())
            if (!queue.processOne(transform)) std::this_thread::yield();
    });
    int sent = 0, received = 0;
    bool correct = true;
    while (received < 10000) {
        float frame[]{float(sent), 1.f};
        if (sent < 10000 && queue.submit(frame, 1)) ++sent;
        queue.drain([&](float* data, unsigned n, size_t, unsigned) {
            if (n != 1 || data[0] != received+1.f || data[0] != data[1]) correct = false;
            ++received;
        });
    }
    return correct ? 0 : 5;
}

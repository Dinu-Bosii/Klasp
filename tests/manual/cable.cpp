#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include "../cable_latency.hpp"
#include <vector>
#include "platform/windows/wasapi.hpp"

// Opt-in hardware check. Send only a -48 dBFS test signal, never microphone audio.
int verifyCable() {
    ComPtr<IMMDeviceEnumerator> enumerator;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                           IID_PPV_ARGS(&enumerator)));
    auto inputs = endpoints(enumerator.Get(), eCapture);
    auto outputs = endpoints(enumerator.Get(), eRender);
    Stream input(selectDevice(inputs, L"CABLE Output (VB-Audio Virtual Cable)"));
    Stream output(selectDevice(outputs, L"CABLE Input (VB-Audio Virtual Cable)"));
    ComPtr<IAudioCaptureClient> source;
    ComPtr<IAudioRenderClient> sink;
    check(input.client->GetService(IID_PPV_ARGS(&source)));
    check(output.client->GetService(IID_PPV_ARGS(&sink)));
    check(input.client->Start());
    check(output.client->Start());
    HANDLE events[]{input.ready.handle, output.ready.handle};
    constexpr double omega = 6.283185307179586 * 997 / 48000;
    unsigned sent = 0, received = 0;
    double x = 0, y = 0;
    auto start = GetTickCount64();
    while (GetTickCount64() - start < 1000) {
        auto wake = WaitForMultipleObjects(2, events, FALSE, 1500);
        if (wake == WAIT_OBJECT_0 + 1) {
            UINT32 padding;
            check(output.client->GetCurrentPadding(&padding));
            auto n = output.capacity - padding;
            if (!n) continue;
            BYTE* bytes;
            check(sink->GetBuffer(n, &bytes));
            auto dst = reinterpret_cast<float*>(bytes);
            for (unsigned i = 0; i < n; ++i)
                dst[2*i] = dst[2*i+1] = float(0.004 * std::sin(omega * sent++));
            check(sink->ReleaseBuffer(n, 0));
        } else if (wake == WAIT_OBJECT_0) {
            UINT32 n;
            DWORD flags;
            BYTE* bytes;
            check(source->GetBuffer(&bytes, &n, &flags, nullptr, nullptr));
            if (!n) continue;
            for (unsigned i = 0; i < n; ++i) {
                double sample = flags & AUDCLNT_BUFFERFLAGS_SILENT ? 0 : reinterpret_cast<float*>(bytes)[2*i];
                x += sample * std::cos(omega * received);
                y += sample * std::sin(omega * received++);
            }
            check(source->ReleaseBuffer(n));
        } else return 1;
    }
    double amplitude = 2 * std::hypot(x, y) / std::max(1u, received);
    std::cout << "997 Hz return amplitude: " << amplitude << ", received frames: " << received << '\n';
    return received > 24000 && amplitude > 0.0001 ? 0 : 1;
}

// Measure raw WASAPI shared-mode round-trip latency across VB-Audio Virtual Cable.
int measureCableLatency() {
    ComPtr<IMMDeviceEnumerator> enumerator;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                           IID_PPV_ARGS(&enumerator)));
    auto inputs = endpoints(enumerator.Get(), eCapture);
    auto outputs = endpoints(enumerator.Get(), eRender);
    Stream input(selectDevice(inputs, L"CABLE Output (VB-Audio Virtual Cable)"));
    Stream output(selectDevice(outputs, L"CABLE Input (VB-Audio Virtual Cable)"));
    ComPtr<IAudioCaptureClient> source;
    ComPtr<IAudioRenderClient> sink;
    check(input.client->GetService(IID_PPV_ARGS(&source)));
    check(output.client->GetService(IID_PPV_ARGS(&sink)));
    check(input.client->Start());
    check(output.client->Start());
    HANDLE events[]{input.ready.handle, output.ready.handle};
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    constexpr unsigned trials = 30;
    std::vector<double> samplesMs;
    samplesMs.reserve(trials);
    unsigned gaps = 0, startupGaps = 0, timestampErrors = 0, sent = 0;
    UINT32 minPadding = output.capacity, maxPadding = 0;
    bool firstPacket = true;
    for (unsigned trial = 0; trial < trials; ++trial) {
        bool fired = false, done = false;
        double sentMs = 0;
        const auto start = GetTickCount64();
        // Keep both streams flowing, including during the quiet interval.
        while (!done && GetTickCount64() - start < 1500) {
            auto wake = WaitForMultipleObjects(2, events, FALSE, 500);
            if (wake == WAIT_OBJECT_0 + 1) {
                UINT32 padding;
                check(output.client->GetCurrentPadding(&padding));
                auto n = output.capacity - padding;
                if (!n) continue;
                BYTE* bytes;
                check(sink->GetBuffer(n, &bytes));
                auto dst = reinterpret_cast<float*>(bytes);
                std::fill_n(dst, n * 2, 0.f);
                if (!fired && n >= 48 && GetTickCount64() - start >= 200) {
                    std::fill_n(dst, 48 * 2, 0.02f);
                    minPadding = std::min(minPadding, padding);
                    maxPadding = std::max(maxPadding, padding);
                    ++sent;
                    fired = true;
                    LARGE_INTEGER now{};
                    QueryPerformanceCounter(&now);
                    sentMs = 1000.0 * double(now.QuadPart) / double(freq.QuadPart);
                }
                check(sink->ReleaseBuffer(n, 0));
            } else if (wake == WAIT_OBJECT_0) {
                UINT32 n;
                check(source->GetNextPacketSize(&n));
                while (n) {
                    BYTE* bytes;
                    DWORD flags;
                    UINT64 timestamp;
                    check(source->GetBuffer(&bytes, &n, &flags, nullptr, &timestamp));
                    if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) {
                        if (firstPacket) ++startupGaps;
                        else ++gaps;
                    }
                    firstPacket = false;
                    if (flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) ++timestampErrors;
                    if (fired && !done && !(flags & (AUDCLNT_BUFFERFLAGS_SILENT |
                            AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR | AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY))) {
                        auto src = reinterpret_cast<const float*>(bytes);
                        for (unsigned i = 0; i < n; ++i) {
                            double ms = cable::elapsedMs(sentMs, timestamp, i);
                            if (cable::pulse(src[2*i], ms)) {
                                samplesMs.push_back(ms);
                                done = true;
                                break;
                            }
                        }
                    }
                    check(source->ReleaseBuffer(n));
                    check(source->GetNextPacketSize(&n));
                }
            } else {
                std::cerr << "Cable event wait failed or timed out: " << wake << '\n';
                return 1;
            }
        }
    }
    std::cout << "WASAPI cable: " << samplesMs.size() << "/" << trials << " valid, " << sent
              << " sent, discontinuities " << gaps << " (startup " << startupGaps
              << "), timestamp errors " << timestampErrors << '\n'
              << "Capture buffer " << input.capacity << " frames, render buffer "
              << output.capacity << " frames";
    if (sent) std::cout << ", render padding at send " << minPadding << "-" << maxPadding << " frames";
    std::cout << '\n';
    if (samplesMs.empty()) return 1;
    auto stats = cable::summarize(samplesMs);
    std::cout << "Submission to capture (ms): min " << stats.minimum << ", median " << stats.median
              << ", p95 " << stats.p95 << ", max " << stats.maximum << '\n';
    if (samplesMs.size() != trials || gaps || timestampErrors) return 1;
    return 0;
}

int main(int argc, char** argv) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    int status = 1;
    try {
        status = (argc == 2 && std::strcmp(argv[1], "--latency") == 0)
                 ? measureCableLatency() : verifyCable();
    } catch (HRESULT error) { std::cerr << std::hex << error << '\n'; }
    CoUninitialize();
    return status;
}

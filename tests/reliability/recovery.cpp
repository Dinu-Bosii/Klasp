#include "engine/effect.hpp"
#include "engine/output.hpp"
#include <vector>
#include <limits>
using namespace vstmic;

// Simulate a worker which warms up normally and fails on a sentinel sample.
int simulate(const wchar_t* name, HANDLE stopped = nullptr, HANDLE finish = nullptr) {
    Channel ipc(name, false);
    bool echo = false, delayed = false;
    float previous[240]{};
    SetEvent(ipc.ready.value);
    while (WaitForSingleObject(ipc.request.value, 5000) == WAIT_OBJECT_0) {
        auto& b = *ipc.block;
        if (!b.frames) {
            if (stopped) SetEvent(stopped);
            if (finish) WaitForSingleObject(finish, 2000);
            return 0;
        }
        if (b.input[0] == -7) delayed = true;
        if (b.input[0] == -6) { delayed = false; echo = true; b.parameterRevision.increment(); }
        if (delayed && b.frames == 480) {
            std::copy_n(previous, 240, b.output);
            std::copy_n(b.input, 720, b.output + 240);
            std::copy_n(b.input + 720, 240, previous);
            SetEvent(ipc.ready.value);
            continue;
        }
        if (echo) {
            std::copy_n(b.input, 2*b.frames, b.output);
            SetEvent(ipc.ready.value);
            continue;
        }
        if (b.input[0] == -9) { b.latency = 4800; b.latencyRevision.increment(); }
        if (b.input[0] == -4) { b.latency = 120; b.latencyRevision.increment(); }
        if (b.input[0] == -8) { b.latency = -123; b.latencyRevision.increment(); }
        if (b.input[0] == -1) return 42;
        if (b.input[0] == -2) Sleep(3000);
        if (b.input[0] == -3) {
            Sleep(45);
            b.output[0] = b.output[1] = -1;
            SetEvent(ipc.ready.value);
            continue;
        }
        std::fill_n(b.output, b.frames * 2, 0.25f);
        if (b.input[0] == -5) b.output[2*b.frames-1] = std::numeric_limits<float>::quiet_NaN();
        SetEvent(ipc.ready.value);
    }
    return 1;
}

// Force the DSP thread to miss the playback deadline with two suspended
// workers. No hardware clock or assumptions about scheduler timing required.
int checkHybridStandby() {
    Effect effect(L"mock", L"recovery_test.exe", {}, false, 400);
    Sleep(80);
    if (effect.workerPid() != 0 || effect.loading() || effect.latency() != 0) return 40;
    float packet[960]{};
    std::fill_n(packet, 960, 0.5f);
    if (effect.process(packet, 480, 100, false) || packet[0] != 0.5f || effect.workerPid() != 0) return 41;
    // Enable: spawns a worker.
    effect.process(packet, 480, 100, true);
    auto waitUntil = [](auto&& pred, DWORD timeoutMs) {
        auto start = GetTickCount64();
        while (!pred()) {
            if (GetTickCount64() - start >= timeoutMs) return false;
            Sleep(20);
        }
        return true;
    };
    if (!waitUntil([&] { return effect.workerPid() != 0 && !effect.loading(); }, 5000)) return 42;
    const DWORD pid1 = effect.workerPid();
    std::fill_n(packet, 960, 0.5f);
    if (!effect.process(packet, 480, 1000, true) || packet[958] != 0.25f) return 43;
    // Disable: bypasses immediately, drops latency to 0, keeps worker warm for 400 ms.
    std::fill_n(packet, 960, 0.75f);
    if (effect.process(packet, 480, 1000, false) || effect.latency() != 0 || effect.workerPid() != pid1) return 44;
    // Re-enable within grace window: reuses the same warm worker PID.
    Sleep(150);
    if (effect.workerPid() != pid1) return 45;
    std::fill_n(packet, 960, 0.5f);
    effect.process(packet, 480, 1000, true);
    if (!waitUntil([&] {
        std::fill_n(packet, 960, 0.5f);
        return effect.process(packet, 480, 1000, true) && packet[958] == 0.25f;
    }, 1000)) return 46;
    if (effect.workerPid() != pid1) return 47;
    // Rapid disable -> re-enable before the manager wakes must still resume the warm worker.
    effect.process(packet, 480, 1000, false);
    effect.process(packet, 480, 1000, true);
    if (!waitUntil([&] {
        std::fill_n(packet, 960, 0.5f);
        return effect.process(packet, 480, 1000, true) && packet[958] == 0.25f;
    }, 1000)) return 49;
    if (effect.workerPid() != pid1) return 50;
    // Disable again and wait past the 400 ms grace window for graceful shutdown.
    effect.process(packet, 480, 1000, false);
    if (!waitUntil([&] { return effect.workerPid() == 0; }, 2000)) return 48;
    return 0;
}

int checkContinuity() {
    Effect first(L"mock", L"recovery_test.exe"), second(L"mock", L"recovery_test.exe");
    if (!first.waitUntilLoaded() || !second.waitUntilLoaded()) return 9;
    State state{};
    AudioTransport audio(state);
    float samples[960];
    unsigned submitted = 0;
    for (int i = 0; i < 3; ++i) {
        std::fill_n(samples, 960, i == 0 ? -2.f : 0.125f);
        audio.submit(samples, 480, [&] { ++submitted; });
    }
    if (submitted != 3 || state.captured != 3) return 10;
    // Render while the submitted packet still belongs to DSP.
    Handle entered(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Handle release(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    std::jthread dsp([&] {
        audio.processOne([&](auto& packet, unsigned n, auto) {
            SetEvent(entered.value);
            WaitForSingleObject(release.value, 1000);
            first.apply(packet.data(), n);
            second.apply(packet.data(), n);
            return 0u;
        });
    });
    if (WaitForSingleObject(entered.value, 1000) != WAIT_OBJECT_0) return 11;
    auto rendered = audio.render(480);
    SetEvent(release.value);
    dsp.join();
    if (first.bypassed != 1 || second.bypassed != 1) return 12;
    if (state.fallbackFrames != 480 || state.underruns) return 13;
    for (unsigned i = 0; i < 960; ++i) if (rendered[i] != -2.f) return 14;
    audio.drain();
    if (audio.stats().expired != 480 || state.expired != 480 || state.completed != 1) return 15;
    audio.submit(samples, 480, [] {});
    rendered = audio.render(480);
    for (unsigned i = 0; i < 960; ++i) if (rendered[i] != 0.125f) return 16;
    for (int i = 0; i < 6; ++i) audio.render(480);
    if (state.expired != 480 || !state.underruns) return 17;
    return 0;
}

// Three 10 ms packets prime the output buffer. Verify that gain is
// applied on both paths and muted input cannot leak back after unmuting.
int checkRouting() {
    State state{};
    AudioTransport audio(state);
    float samples[960];
    std::fill_n(samples, 960, 1.f);
    state.inputGain = -200;
    state.outputGain = -200;
    for (int i = 0; i < 3; ++i) {
        state.mute = i == 2;
        audio.submit(samples, 480, [] {});
        if (!audio.processOne([](auto& data, unsigned n, auto) {
            for (unsigned j = 0; j < 2*n; ++j) data[j] *= 2;
            return 0u;
        })) return 17;
        audio.drain();
    }
    state.mute = 0;
    auto wet = audio.render(480);
    if (!(std::abs(wet[958] - 0.02f) < 0.0001f)) return 18;
    state.bypass = 1;
    auto dry = audio.render(480);
    if (!(std::abs(dry[958] - 0.01f) < 0.0001f)) return 19;
    auto muted = audio.render(240);
    if (muted[478] != 0 || state.fallbackFrames || state.underruns) return 20;
    // Non-finite WASAPI capture samples must be sanitized at AudioTransport::submit().
    std::fill_n(samples, 960, 0.5f);
    samples[0] = std::numeric_limits<float>::quiet_NaN();
    samples[1] = std::numeric_limits<float>::infinity();
    state.inputGain = 0;
    state.outputGain = 0;
    state.bypass = 1;
    for (int i = 0; i < 4; ++i) {
        audio.submit(samples, 480, [] {});
        std::fill_n(samples, 960, 0.5f);
    }
    for (int i = 0; i < 4; ++i) {
        auto out = audio.render(480);
        for (unsigned j = 0; j < 960; ++j)
            if (!std::isfinite(out[j])) return 83;
    }
    return 0;
}

int checkOutput(bool fallback, int mode) {
    struct Sink {
        float samples[960]{};
        DWORD flags = 0;
        unsigned releases = 0;
        bool fail = false;
        HRESULT GetBuffer(UINT32 n, BYTE** dst) {
            if (fail) return E_FAIL;
            *dst = reinterpret_cast<BYTE*>(samples);
            return n == 480 ? S_OK : E_FAIL;
        }
        HRESULT ReleaseBuffer(UINT32 n, DWORD value) {
            ++releases;
            flags = value;
            return n == 480 ? S_OK : E_FAIL;
        }
    } sink;
    State state{};
    AudioTransport audio(state);
    float input[960];
    std::fill_n(input, 960, 0.5f);
    for (int i = 0; i < 4; ++i) {
        audio.submit(input, 480, [] {});
        if (!fallback) {
            if (!audio.processOne([](auto&, unsigned, auto) { return 0u; })) return 42;
            audio.drain();
        }
    }
    state.mute = mode == 0;
    state.test = mode == 1;
    state.stop = mode == 2;
    if (FAILED(writeOutput(sink, audio, state, 480, mode == 3)) || sink.releases != 1 ||
        sink.flags != AUDCLNT_BUFFERFLAGS_SILENT) return 43;
    for (auto sample : sink.samples) if (sample != 0) return 47;
    std::fill_n(sink.samples, 960, -1.f);
    state.mute = 0;
    state.test = 0;
    state.stop = 0;
    if (FAILED(writeOutput(sink, audio, state, 480, false)) || sink.releases != 2 || sink.flags) return 44;
    for (auto sample : sink.samples) if (sample != 0.5f) return 45;
    if ((state.fallbackFrames != 0) != fallback) return 46;
    sink.fail = true;
    if (writeOutput(sink, audio, state, 480, false) != E_FAIL || sink.releases != 2) return 48;
    return 0;
}

int checkDelay() {
    constexpr unsigned n = 18000, delay = 1694;
    std::vector<float> dry(2*n), wet(2*n);
    unsigned seed = 42;
    for (unsigned i = 0; i < n; ++i) {
        seed = seed * 1664525u + 1013904223u;
        dry[2*i] = dry[2*i+1] = float(seed >> 8) / 16777216.f - 0.5f;
        if (i >= delay) wet[2*i] = wet[2*i+1] = dry[2*(i-delay)];
    }
    DelayProbe probe;
    if (!probe.append(dry.data(), wet.data(), n) || probe.measure() != delay) return 21;
    // Constant, distinct channels during recovery expose jumps and channel swaps.
    for (unsigned i = 7999; i < n; ++i) {
        dry[2*i] = 0.5f;
        dry[2*i+1] = -0.25f;
    }
    StageDelay stage;
    stage.mix(dry.data(), wet.data(), 4000, delay, true);
    std::fill_n(wet.data()+8000, 8000, 0.f);
    stage.mix(dry.data()+8000, wet.data()+8000, 4000, delay, false);
    if (wet[8000] != wet[7998]) return 22;
    std::fill_n(wet.data()+16000, 2*delay, 0.f);
    // A recovered effect inverts polarity. Staying dry must fail this check.
    for (unsigned i = 8000 + delay; i < n; ++i)
        for (unsigned c : {0u, 1u}) wet[2*i+c] = -dry[2*(i-delay)+c];
    stage.mix(dry.data()+16000, wet.data()+16000, n - 8000, delay, true);
    for (unsigned i = 4240; i < n; ++i) {
        for (unsigned c : {0u, 1u}) {
            const float aligned = dry[2*(i-delay)+c];
            float value = wet[2*i+c];
            if (!std::isfinite(value)) return 23;
            if (i < 8000 + delay) {
                if (std::abs(value - aligned) > 0.00001f) return 23;
            } else if (i >= 8000 + delay + 240) {
                if (std::abs(value + aligned) > 0.00001f) return 23;
            } else {
                float step = (wet[2*(i-1)+c] - value) / aligned;
                if (step < 0 || step > 0.02f) return 49;
                if (i == 8000 + delay + 120 && std::abs(value / aligned) > 0.1f) return 50;
            }
        }
    }
    std::fill(dry.begin(), dry.end(), 0.f);
    probe.append(dry.data(), dry.data(), n);
    if (probe.measure()) return 24;
    std::fill(dry.begin(), dry.end(), 0.2f);
    probe.append(dry.data(), dry.data(), n);
    return probe.measure() ? 27 : 0;
}

// Opt-in real module timing check. No instance ID, snapshots or WASAPI.
int measure(const wchar_t* module) {
    Worker worker(module, L"Klasp.Plugin.exe");
    if (!worker.wait(30000)) return 25;
    std::wcout << module << L" reports " << worker.latency() << L" frames\n";
    DelayProbe probe;
    unsigned seed = 42;
    for (unsigned block = 0; block < 102; ++block) {
        float dry[960], wet[960];
        for (unsigned i = 0; i < 480; ++i) {
            seed = seed * 1664525u + 1013904223u;
            const auto x = 0.18f * (float(seed >> 8)/16777216.f - 0.5f);
            dry[2*i] = dry[2*i+1] = x + 0.04f * std::sin(0.03f * (480*block+i));
        }
        std::copy_n(dry, 960, wet);
        if (!worker.processBlock(wet, 480, 2000)) return 26;
        if (probe.append(dry, wet, 480)) {
            auto result = probe.measure();
            if (result) std::wcout << L"Measured " << *result << L" frames\n";
            else std::wcout << L"Inconclusive\n";
        }
    }
    return 0;
}

int checkConcurrentShutdown() {
    auto group = L"Local\\Klasp.Test.Stop." + newGuidString();
    Handle finish(CreateEventW(nullptr, TRUE, FALSE, group.c_str()));
    std::vector<std::unique_ptr<Handle>> requests;
    std::vector<std::unique_ptr<Effect>> effects;
    HANDLE events[4]{};
    for (unsigned i = 0; i < 4; ++i) {
        auto name = group + std::to_wstring(i);
        requests.push_back(std::make_unique<Handle>(CreateEventW(nullptr, TRUE, FALSE, name.c_str())));
        events[i] = requests.back()->value;
        effects.push_back(std::make_unique<Effect>(name, L"recovery_test.exe"));
    }
    for (auto& effect : effects) if (!effect->waitUntilLoaded()) return 84;
    for (auto& effect : effects) effect->beginStop();
    // Each child waits for the others to receive their flush before exiting.
    bool ready = WaitForMultipleObjects(4, events, TRUE, 1000) == WAIT_OBJECT_0;
    SetEvent(finish.value);
    return ready ? 0 : 85;
}

int checkRefillStatus() {
    Effect effect(L"mock", L"recovery_test.exe");
    if (!effect.waitUntilLoaded()) return 86;
    float packet[960]{};
    packet[0] = -9; // Report 100 ms delay. The mock always returns 0.25.
    if (!effect.process(packet, 480, 1000)) return 93;
    auto block = [&](DWORD budget) {
        std::fill_n(packet, 960, 0.75f);
        return effect.process(packet, 480, budget);
    };
    for (int i = 0; i < 12; ++i)
        if (!block(1000)) return 94;
    if (packet[958] != 0.25f) return 87;
    // Miss every tenth packet. Even successful replies still yield dry audio.
    for (int cycle = 0; cycle < 3; ++cycle) {
        if (block(0)) return 88;
        for (int i = 0; i < 9; ++i)
            if (block(1000) || packet[958] != 0.75f) return 89;
    }
    if (block(1000) || packet[958] != 0.75f) return 90;
    if (!block(1000) || packet[958] != 0.25f) return 91;
    if (effect.noBudget != 3 || effect.bypassed != 3 || effect.processed != 42) return 92;
    // Disabling during recovery clears the failure. The first successful
    // reply after warm resume is still dry and should count as normal startup.
    if (block(0) || effect.process(packet, 480, 1000, false)) return 95;
    const auto pid = effect.workerPid();
    const auto start = GetTickCount64();
    while (GetTickCount64() - start < 2000) {
        const auto replies = effect.processed;
        const bool ok = block(1000);
        if (effect.processed != replies)
            return ok && packet[958] == 0.75f && effect.workerPid() == pid ? 0 : 96;
        Sleep(5);
    }
    return 97;
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && std::wstring_view(argv[1]) == L"--measure") return measure(argv[2]);
    if (argc == 3) {
        if (std::wstring_view(argv[2]).starts_with(L"Local\\Klasp.Test.Stop.")) {
            std::wstring group = argv[2];
            group.pop_back();
            Handle finish(OpenEventW(SYNCHRONIZE, FALSE, group.c_str()));
            Handle stopped(OpenEventW(EVENT_MODIFY_STATE, FALSE, argv[2]));
            return simulate(argv[1], stopped.value, finish.value);
        }
        if (std::wstring_view(argv[2]) == L"slow") Sleep(5000);
        if (std::wstring_view(argv[2]).starts_with(L"Local\\VSTMic.Test.Fail.")) {
            if (HANDLE h = OpenEventW(EVENT_MODIFY_STATE, FALSE, argv[2])) {
                SetEvent(h);
                CloseHandle(h);
            }
            return 1;
        }
        if (std::wstring_view(argv[2]).starts_with(L"Local\\VSTMic.Test.Worker.")) {
            std::wstring name = argv[2];
            Handle entered(OpenEventW(EVENT_MODIFY_STATE, FALSE, name.c_str()));
            Handle release(OpenEventW(SYNCHRONIZE, FALSE, (name + L".release").c_str()));
            Handle stopped(OpenEventW(EVENT_MODIFY_STATE, FALSE, (name + L".stopped").c_str()));
            SetEvent(entered.value);
            if (WaitForSingleObject(release.value, 3000) != WAIT_OBJECT_0) return 76;
            return simulate(argv[1], stopped.value);
        }
        return simulate(argv[1]);
    }
    if (auto result = checkDelay()) return result;
    for (bool fallback : {false, true})
        for (int mode = 0; mode < 4; ++mode)
            if (auto result = checkOutput(fallback, mode)) return result;
    if (auto result = checkRouting()) return result;
    if (auto result = checkContinuity()) return result;
    if (auto result = checkHybridStandby()) return result;
    if (auto result = checkConcurrentShutdown()) return result;
    {
        auto name = L"Local\\VSTMic.Test.Worker." + newGuidString();
        Handle entered(CreateEventW(nullptr, FALSE, FALSE, name.c_str()));
        Handle release(CreateEventW(nullptr, TRUE, FALSE, (name + L".release").c_str()));
        Handle stopped(CreateEventW(nullptr, FALSE, FALSE, (name + L".stopped").c_str()));
        {
            Effect loading(name, L"recovery_test.exe", {}, true, 150);
            if (WaitForSingleObject(entered.value, 2000) != WAIT_OBJECT_0) return 75;
            float packet[960]{};
            loading.process(packet, 480, 10, false);
            SetEvent(release.value);
            // No subsequent audio packet can repair a missed disable.
            if (WaitForSingleObject(stopped.value, 2000) != WAIT_OBJECT_0) return 76;
        }
        {
            Effect pending(name, L"recovery_test.exe");
            if (!pending.waitUntilLoaded()) return 77;
            float late[]{-3.f, 0.f};
            if (pending.apply(late, 1, 1) || !pending.pendingReply) return 78;
        }
        // The worker must receive a final flush even after the last packet timed out.
        if (WaitForSingleObject(stopped.value, 0) != WAIT_OBJECT_0) return 79;
    }
    {
        // Rapid disable -> re-enable while in waitRetry(1000) must wake immediately.
        auto failName = L"Local\\VSTMic.Test.Fail." + newGuidString();
        Handle failed(CreateEventW(nullptr, FALSE, FALSE, failName.c_str()));
        Effect retry(failName, L"recovery_test.exe");
        // Failure 0 uses delays[0]=0ms; failure 1 enters waitRetry(1000ms).
        if (WaitForSingleObject(failed.value, 2000) != WAIT_OBJECT_0 ||
            WaitForSingleObject(failed.value, 2000) != WAIT_OBJECT_0) return 80;
        auto waitOffline = GetTickCount64();
        while (retry.loading() && GetTickCount64() - waitOffline < 500) Sleep(5);
        float packet[960]{};
        retry.process(packet, 480, 10, false);
        retry.process(packet, 480, 10, true);
        // Must retry well before the 1000 ms backoff expires.
        if (WaitForSingleObject(failed.value, 600) != WAIT_OBJECT_0) return 81;
    }
    if (int result = checkRefillStatus()) return result;
    auto before = GetTickCount64();
    {
        Effect slow(L"slow", L"recovery_test.exe");
        float dry[]{0.75f, 0.75f};
        Sleep(50);
        slow.apply(dry, 1);
        if (dry[0] != 0.75f || slow.bypassed != 1 || slow.offline != 1) return 5;
    }
    if (GetTickCount64() - before > 2000) return 6;
    Effect effect(L"mock", L"recovery_test.exe");
    if (!effect.waitUntilLoaded()) return 7;
    float dry[]{0.75f, 0.75f};
    effect.apply(dry, 1, 0);
    if (dry[0] != 0.75f || effect.bypassed != 1 || effect.noBudget != 1) return 8;
    Effect sibling(L"mock", L"recovery_test.exe");
    if (!sibling.waitUntilLoaded()) return 31;
    // Late reply, exit, hang, then a corrupt last sample. Only the last
    // three require replacement, with successive waits of 0, 1 and 5 s.
    for (float fault : {-3.f, -1.f, -2.f, -5.f}) {
        float data[2]{fault, 0.4f};
        auto start = GetTickCount64();
        // For malformed output, wait long enough to inspect the actual reply.
        if (effect.apply(data, 1, fault == -5 ? 1000 : 10)) return 32;
        if (fault != -5 && GetTickCount64() - start > 100) return 1;
        if (data[0] != fault || data[1] != 0.4f) return 36;
        data[0] = 0;
        while (data[0] != 0.25f) {
            if (GetTickCount64() - start > (fault == -5 ? 8000 : 2500)) return 2;
            float other[]{0.1f, 0.1f};
            if (!sibling.apply(other, 1, 200) || other[0] != 0.25f || other[1] != 0.25f) return 33;
            Sleep(20);
            effect.apply(data, 1);
            if (data[0] == -1) return 4;
        }
        auto elapsed = GetTickCount64() - start;
        if ((fault == -2 && elapsed < 950) || (fault == -5 && elapsed < 4950)) return 34;
    }
    if (effect.processed != 4 || sibling.bypassed) return 3;
    if (effect.failedWorker != 3 || !effect.pendingReply || !effect.offline ||
        effect.bypassed != effect.failedWorker + effect.pendingReply + effect.offline + effect.noBudget)
        return 35;
    float packet[960]{};
    if (!effect.process(packet, 480, 1000) || effect.latency()) return 28;
    std::fill_n(packet, 960, 0.f);
    packet[0] = -4;
    if (!effect.process(packet, 480, 1000) || effect.latency() != 120) return 29;
    std::fill_n(packet, 960, 0.f);
    packet[0] = -8;
    if (!effect.process(packet, 480, 1000) || effect.latency() != 0) return 82;
    std::fill_n(packet, 960, 0.f);
    packet[0] = -4;
    if (!effect.process(packet, 480, 1000) || effect.latency() != 120) return 29;
    // At the boundary the offset starts at the last wet value and decays
    // over 240 frames. The first 120 frames refill the new worker delay.
    if (packet[0] != 0.25f || packet[120] != 0.1875f || packet[958] != 0.25f) return 30;
    unsigned seed = 7;
    auto calibrate = [&] {
        for (int block = 0; block < 1000 && !effect.hasMeasurement(); ++block) {
            for (auto& sample : packet) {
                seed = seed * 1664525u + 1013904223u;
                sample = float(seed >> 8) / 16777216.f - 0.5f;
            }
            if (!effect.process(packet, 480, 1000)) return false;
            Sleep(2);
        }
        return effect.hasMeasurement();
    };
    packet[0] = -7;
    if (!effect.process(packet, 480, 1000) || !calibrate() || effect.latency() != 120) return 37;
    // Remove the real delay while continuing to report 120 frames.
    packet[0] = -6;
    if (!effect.process(packet, 480, 1000) || effect.hasMeasurement() || effect.latency() != 120) return 38;
    if (!calibrate() || effect.latency()) return 39;
    return 0;
}

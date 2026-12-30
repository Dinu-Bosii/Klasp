#include <windows.h>
#include <winrt/base.h>
#include <array>
#include <charconv>
#include "platform/windows/wasapi.hpp"
#include "soak.hpp"

using namespace vstmic;
int main(int argc, char** argv) {
    winrt::init_apartment();
    if (argc != 1) {
        bool speech = argc == 4 && std::string_view(argv[1]) == "--speech";
        bool overnight = argc == 3 && std::string_view(argv[1]) == "--overnight";
        if (!speech && !overnight && (argc != 3 || std::string_view(argv[1]) != "--soak")) return 64;
        std::string_view value(argv[2]);
        unsigned seconds = 0;
        auto parsed = std::from_chars(value.data(), value.data()+value.size(), seconds);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data()+value.size() ||
            seconds < 1 || seconds > 259200) return 64;
        return soak(seconds, speech ? argv[3] : nullptr, overnight);
    }
    using namespace std::chrono_literals;
    const auto submitted = SignalChain::Clock::now();
    if (SignalChain::remainingMs(submitted, submitted + 11ms) != 5 ||
        SignalChain::remainingMs(submitted, submitted + 15500us) != 1 ||
        SignalChain::remainingMs(submitted, submitted + 16ms) != 0 ||
        SignalChain::remainingMs(submitted, submitted + 24ms) != 0) return 18;
    // Synthetic soak pacing: small jitter preserves cadence; >=10 ms stalls rebase without hiding lag.
    const auto pacerOrigin = SoakPacer::TimePoint{};
    SoakPacer pacer(pacerOrigin);
    if (pacer.due() != pacerOrigin) return 26;
    pacer.recordWake(pacerOrigin + 3500us);
    if (pacer.due() != pacerOrigin + 10ms || pacer.lateInputs != 0 ||
        std::abs(pacer.maxInputLag - 3.5) >= 0.001) return 27;
    pacer.recordWake(pacerOrigin + 84324us);
    if (pacer.due() != pacerOrigin + 94324us || pacer.lateInputs != 1 ||
        std::abs(pacer.maxInputLag - 74.324) >= 0.001) return 28;
    pacer.recordWake(pacerOrigin + 96324us);
    if (pacer.due() != pacerOrigin + 104324us || pacer.lateInputs != 1 ||
        std::abs(pacer.maxInputLag - 74.324) >= 0.001) return 29;
    pacer.recordWake(pacerOrigin + 114324us);
    if (pacer.due() != pacerOrigin + 124324us || pacer.lateInputs != 1 ||
        std::abs(pacer.maxInputLag - 74.324) >= 0.001) return 30;
    auto settings = parseSettings(R"({"highPassHz":80})");
    // Monitoring indices follow saved rows, even when disabled rows are skipped.
    State state{};
    settings.stages[0].enabled = false;
    settings.stages[1].params.shelfDb = 0;
    settings.stages[2].enabled = false;
    SignalChain chain(state, settings, true);
    std::array<float, 960> samples{};
    samples[1] = -0.5f;
    for (int i = 0; i < 8; ++i) chain.process(samples.data(), 480);
    if (state.stage[0].db != -96 || state.stage[1].db != -6 || state.stage[2].db != -96) return 11;
    state.mute = 1;
    for (int i = 0; i < 7; ++i) {
        samples.fill(-0.5f);
        chain.process(samples.data(), 480);
        for (auto sample : samples) if (sample != 0) return 20;
    }
    if (state.stage[1].db != -6) return 17;
    for (const auto& b : builtinKinds) {
        auto proc = createProcessor(Stage{std::wstring(b.kind), {}});
        if (std::holds_alternative<std::unique_ptr<Effect>>(proc)) return 31;
    }
    chain.process(samples.data(), 480);
    if (samples[1] != 0 || state.stage[1].db != -96) return 12;
    // Change the compressor in place. A partial write must leave gain unchanged.
    State live{};
    auto dynamics = settings;
    dynamics.stages[1].enabled = false;
    dynamics.stages[2].enabled = true;
    dynamics.stages[2].params.ratio = 1;
    SignalChain running(live, dynamics, true);
    auto params = dynamics.stages[2].params;
    params.makeupDb = -20;
    live.params[2].publish(params, 99);
    samples.fill(1);
    running.process(samples.data(), 480);
    if (samples.back() != 1) return 25;
    live.params[2].version = 3;
    samples.fill(1);
    running.process(samples.data(), 480);
    if (samples.back() != 1) return 22;
    live.params[2].publish(params, 0);
    running.process(samples.data(), 480);
    if (!(samples.front() > .99f && std::abs(samples.back() - .1f) < .001f)) return 23;
    params.makeupDb = 999;
    live.params[2].publish(params, 0);
    samples.fill(1);
    running.process(samples.data(), 480);
    for (auto value : samples) if (!(std::abs(value - .1f) < .001f)) return 24;
    // A missing third-party effect must publish offline bypasses at its saved position.
    State offline{};
    settings.stages[1].kind = L"vst3";
    settings.stages[1].path = L"missing-diagnostics-test.vst3";
    settings.stages[2].enabled = true;
    settings.stages[2].params.ratio = 1;
    settings.stages[2].params.makeupDb = -20;
    SignalChain unavailable(offline, settings, true);
    for (int i = 0; i < 8; ++i) {
        samples.fill(-0.5f);
        unavailable.process(samples.data(), 480);
        for (auto sample : samples) if (!(std::abs(sample + 0.05f) < 0.00001f)) return 21;
    }
    if (offline.plugins[0].readLatency().present || !offline.plugins[1].readLatency().present || offline.plugins[2].readLatency().present ||
        offline.plugins[1].offline != 8 || offline.plugins[1].processed || !offline.stage[1].fault)
        return 19;
    offline.stage[1].setEnabled(0, false);
    unavailable.process(samples.data(), 480);
    if (offline.plugins[1].readLatency().present || offline.faults) return 70;
    offline.stage[1].setEnabled(0, true);
    unavailable.process(samples.data(), 480);
    if (offline.stage[1].fault == 1 || offline.faults) return 71;
    // Live built-in toggle off/on crossfades and bypasses without rebuilding SignalChain.
    {
        State toggleState{};
        auto toggleCfg = parseSettings(R"({"highPassHz":80})");
        toggleCfg.stages[0].enabled = false;
        toggleCfg.stages[1].enabled = false;
        toggleCfg.stages[2].enabled = true;
        toggleCfg.stages[2].params.ratio = 1;
        toggleCfg.stages[2].params.makeupDb = -20;
        SignalChain toggleChain(toggleState, toggleCfg, true);
        samples.fill(1.f);
        toggleChain.process(samples.data(), 480);
        if (std::abs(samples.back() - 0.1f) > 0.001f) return 31;
        toggleState.stage[2].setEnabled(0, false);
        samples.fill(1.f);
        toggleChain.process(samples.data(), 480);
        if (!(samples.front() < 0.2f && std::abs(samples.back() - 1.f) < 0.001f)) return 32;
        samples.fill(1.f);
        toggleChain.process(samples.data(), 480);
        if (samples.front() != 1.f || samples.back() != 1.f) return 33;
        toggleState.stage[2].setEnabled(0, true);
        samples.fill(1.f);
        toggleChain.process(samples.data(), 480);
        if (!(samples.front() > 0.99f && std::abs(samples.back() - 0.1f) < 0.001f)) return 34;
        // Edit while disabled, then re-enable: first enabled packet must apply new makeupDb.
        toggleState.stage[2].setEnabled(0, false);
        samples.fill(1.f);
        toggleChain.process(samples.data(), 480);
        auto updated = toggleCfg.stages[2].params;
        updated.makeupDb = -6;
        toggleState.params[2].publish(updated, 0);
        toggleState.stage[2].setEnabled(0, true);
        samples.fill(1.f);
        toggleChain.process(samples.data(), 480);
        if (!(samples.front() > 0.99f && std::abs(samples.back() - 0.501187f) < 0.005f)) return 35;
    }
    // Live limiter stage clamps peaks to ceiling and follows live ceiling edits.
    {
        State limState{};
        auto limCfg = parseSettings(R"({"input":"","output":"","chain":[{"type":"limiter","ceilingDb":-6,"limiterReleaseMs":60}]})");
        SignalChain limChain(limState, limCfg, true);
        samples.fill(1.f);
        limChain.process(samples.data(), 480);
        if (std::abs(samples.back() - 0.501187f) > 0.005f) return 36;
        Settings limParams;
        limParams.ceilingDb = -12;
        limState.params[0].publish(limParams, 0);
        samples.fill(1.f);
        limChain.process(samples.data(), 480);
        if (std::abs(samples.back() - 0.251189f) > 0.005f) return 37;
        limParams.limiterLookahead = 1;
        limState.params[0].publish(limParams, 0);
        samples.fill(0.f);
        if (limChain.process(samples.data(), 480) != Limiter::lookaheadFrames) return 38;
        limState.stage[0].setEnabled(0, false);
        if (limChain.process(samples.data(), 480) != 0) return 39;
    }
    // Low-latency shared render only accepts 48 kHz stereo 32-bit float mix formats.
    {
        WAVEFORMATEX plainFloat{WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 384000, 8, 32, 0};
        if (!isStereo48kFloat(plainFloat)) return 40;
        WAVEFORMATEXTENSIBLE extFloat{};
        extFloat.Format = {WAVE_FORMAT_EXTENSIBLE, 2, 48000, 384000, 8, 32,
                           sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)};
        extFloat.Samples.wValidBitsPerSample = 32;
        extFloat.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
        extFloat.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
        if (!isStereo48kFloat(extFloat.Format)) return 41;
        auto wrongRate = plainFloat;
        wrongRate.nSamplesPerSec = 44100;
        auto mono = plainFloat;
        mono.nChannels = 1;
        auto pcm16 = plainFloat;
        pcm16.wFormatTag = WAVE_FORMAT_PCM;
        pcm16.wBitsPerSample = 16;
        auto extPcm = extFloat;
        extPcm.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
        if (isStereo48kFloat(wrongRate) || isStereo48kFloat(mono) ||
            isStereo48kFloat(pcm16) || isStereo48kFloat(extPcm.Format)) return 42;
    }
    // A restart must already respect the saved attenuation on the first captured frame.
    for (bool bypass : {false, true}) {
        State attenuated{};
        attenuated.inputGain = -600;
        attenuated.bypass = bypass;
        auto audio = std::make_unique<AudioTransport>(attenuated);
        samples.fill(0.5f);
        for (int i = 0; i < 3; ++i) {
            audio->submit(samples.data(), 480, [] {});
            audio->processOne([](auto&, unsigned, auto) { return 0u; });
            audio->drain();
        }
        auto first = audio->render(480);
        for (int i = 0; i < 960; ++i)
            if (std::abs(first[i] - 0.0005f) > 1e-7f) return 44;
    }
    // Item 5: Enabling limiter lookahead during global bypass must not repeat a transient.
    {
        State bState{};
        bState.bypass = 1;
        Session bSession;
        bSession.stages.push_back({L"limiter", {}, true, {}});
        SignalChain bChain(bState, bSession, true);
        AudioTransport transport(bState);
        auto process = [&](auto& packet, unsigned frames, auto submitted) {
            return bChain.process(packet.data(), frames, submitted);
        };
        int peaks = 0;
        for (int block = 0; block < 12; ++block) {
            if (block == 6) {
                Settings p{};
                p.limiterLookahead = 1;
                bState.params[0].publish(p, 0);
            }
            samples.fill(0.f);
            if (block == 5) { samples[400 * 2] = 0.5f; samples[400 * 2 + 1] = 0.5f; }
            transport.submit(samples.data(), 480, [] {});
            while (transport.processOne(process)) {}
            transport.drain();
            const float* out = transport.render(480);
            for (unsigned i = 0; i < 480; ++i)
                if (out[2 * i] > 0.25f) ++peaks;
        }
        if (peaks != 1) return 43;
    }
    return 0;
}

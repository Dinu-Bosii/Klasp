#include "ipc/client.hpp"
#include <limits>
#include <thread>
#include <string>
#include <string_view>

using namespace vstmic;

int main() {
    using Gain = EngineClient::Gain;
    EngineClient client;
    auto silent = [](EngineClient::Level level) {
        return level.db == -96 && !level.fault && !level.editor;
    };
    client.setGain(Gain::input, 2);
    if (client.active() || client.inputDb() != -96 || client.outputDb() != -96 ||
        !silent(client.level(0)) || client.gain(Gain::input, -3) != -3) return 1;

    auto name = L"Local\\VSTMic.Test.Client." + std::to_wstring(GetCurrentProcessId());
    Control owner(name.c_str(), true);
    auto& state = *owner.state;
    client.connect(name.c_str());
    state.phase = Phase::streaming;
    state.active = 1;
    state.inputDb = -20;
    state.outputDb = -8;
    if (!client.active() || client.inputDb() != -20 || client.outputDb() != -8 ||
        std::wstring_view(client.status().text) != L"Live") return 2;

    client.setGain(Gain::input, -3.76);
    client.setGain(Gain::output, 1.24);
    if (state.inputGain != -38 || state.outputGain != 12 ||
        client.gain(Gain::input, 0) != -3.8 || client.gain(Gain::output, 0) != 1.2) return 3;
    client.setGain(Gain::input, std::numeric_limits<double>::quiet_NaN());
    client.setGain(Gain::input, std::numeric_limits<double>::infinity());
    if (state.inputGain != -38) return 13;
    client.setGain(Gain::input, 999.0);
    if (state.inputGain != 180) return 13;
    client.setGain(Gain::input, -999.0);
    if (state.inputGain != -600) return 13;
    client.setGain(Gain::input, -3.76);
    client.toggleBypass();
    if (!state.bypass || !client.bypassed() ||
        std::wstring_view(client.status().text) != L"All effects bypassed") return 4;
    client.toggleMute();
    if (!state.mute || !client.muted() || client.inputDb() != -20 || client.outputDb() != -96 ||
        std::wstring_view(client.status().text) != L"Microphone muted") return 5;
    client.toggleMute();
    client.toggleBypass();
    if (state.mute || state.bypass || client.outputDb() != -8) return 6;

    constexpr auto last = State::slots - 1;
    state.stage[last].db = -14;
    state.stage[last].fault = 1;
    state.stage[last].editor = 1;
    auto level = client.level(last);
    if (level.db != -14 || !level.fault || level.loading || !level.editor || !silent(client.level(State::slots))) return 7;
    state.stage[last].fault = 2;
    level = client.level(last);
    if (level.db != -14 || level.fault || !level.loading || !level.editor) return 7;
    state.engineGeneration = 3;
    state.stage[last].initialize(4, true);
    if (client.setStageEnabled(last, false, 3) || !state.stage[last].enabled()) return 10;
    state.engineGeneration = 4;
    if (!client.setStageEnabled(last, false, 4) || state.stage[last].enabled()) return 11;

    auto& plugin = state.plugins[last];
    plugin.publishLatency(0, false);
    std::jthread writer([&](std::stop_token stop) {
        while (!stop.stop_requested()) {
            plugin.publishLatency(1024, true);
            plugin.publishLatency(0, false);
        }
    });
    for (int i = 0; i < 10000; ++i) {
        auto latency = client.latencyInfo();
        if (latency.pluginCount != 1 || latency.pluginFrames != (latency.allMeasured ? 1024u : 0u)) return 12;
    }
    writer.request_stop();
    writer.join();
    state.test = 1;
    client.setGain(Gain::output, 7);
    if (client.outputDb() != -96 || state.outputGain != 12 || client.gain(Gain::output, 4) != 4) return 8;
    state.test = 0;
    state.active = 0;
    if (!silent(client.level(last)) || client.inputDb() != -96 || client.outputDb() != -96) return 9;
    return 0;
}

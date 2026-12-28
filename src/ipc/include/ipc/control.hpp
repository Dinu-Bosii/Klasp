#pragma once
#include "ipc/handle.hpp"
#include "ipc/shared_word.hpp"
#include "config/parameters.hpp"
#include <algorithm>
#include <bit>
#include <climits>
#include <iterator>

namespace vstmic {
enum class Phase : LONG {
    starting, loading, restarting, streaming, disconnectedInput, disconnectedOutput,
    disconnectedBoth, invalidSettings, duplicate, stopped, stalled, preview, test, captureStalled, dryFallback, deviceError, setup
};

static_assert(sizeof(SharedWord<Phase>) == sizeof(LONG));

// Single UI writer. Skip a concurrent edit and try again next packet.
struct LiveParams {
    Counter version, generation, values[std::size(fields)];
    void publish(const Settings& settings, LONG engine) {
        LONG current = version;
        const auto start = static_cast<unsigned>(current) | 1u;
        version = LONG(start);
        generation = engine;
        for (size_t i = 0; i < std::size(fields); ++i)
            values[i] = std::bit_cast<LONG>(float(settings.*fields[i].value));
        version = start == 0xffffffffu ? 2 : LONG(start + 1);
    }
    bool read(LONG& seen, Settings& out, LONG engine) const {
        LONG before = version;
        if (!before || before == seen || (before & 1)) return false;
        if (generation != engine) return false;
        Settings next;
        for (size_t i = 0; i < std::size(fields); ++i) {
            double v = std::bit_cast<float>(LONG(values[i]));
            if (!(v >= fields[i].low && v <= fields[i].high)) return false;
            next.*fields[i].value = v;
        }
        if (before != version) return false;
        seen = before;
        out = next;
        return true;
    }
};

struct State {
    Counter mute, bypass, stop, active, faults, heartbeat, test;
    Counter inputDb, outputDb;
    Counter inputGain, outputGain; // Tenths of a dB
    static constexpr size_t slots = 256;
    struct Meter {
        Counter db, editor, fault, power;
        static LONG tag(LONG generation) { return LONG(unsigned(generation) << 1); }
        void initialize(LONG generation, bool on) { power = tag(generation) | LONG(on); }
        bool enabled() const { return (LONG(power) & 1) != 0; }
        bool setEnabled(LONG generation, bool on) {
            LONG current = power;
            return (current & ~1L) == tag(generation) && power.replace(current, tag(generation) | LONG(on));
        }
    } stage[slots];
    SharedWord<Phase> phase;
    Counter captured, completed, fallbackFrames, underruns, stateWarning;
    Counter queueLost, expired, dropped;
    struct PluginStats {
        Counter processed, offline, noBudget, pending, failures, latency;
        // Zero means absent. The sign distinguishes measured from reported delay.
        void publishLatency(unsigned frames, bool measured) {
            LONG value = LONG(std::min(frames, unsigned(INT_MAX - 1)) + 1);
            latency = measured ? value : -value;
        }
        struct Delay { bool present; unsigned frames; bool measured; };
        Delay readLatency() const {
            LONG value = latency;
            return {value != 0, value ? unsigned(value > 0 ? value - 1 : ~value) : 0, value > 0};
        }
    } plugins[slots];

    LiveParams params[slots];
    Counter devicesChanged, engineGeneration;

    void resetDiagnostics() {
        captured = 0;
        completed = 0;
        fallbackFrames = 0;
        underruns = 0;
        queueLost = 0;
        expired = 0;
        dropped = 0;
        faults = 0;
        for (auto& slot : stage) slot.fault = 0;
        for (auto& plugin : plugins) plugin.latency = 0;
    }
};

static_assert(std::is_standard_layout_v<State> && std::is_trivially_destructible_v<State>);
static_assert(sizeof(State) == (22 + (12 + std::size(fields)) * State::slots) * sizeof(LONG));

// Sample once per supervisor tick. Packet progress is independent of audio level.
struct Progress {
    LONG captured{}, completed{}, fallback{}, underruns{};
    unsigned silentTicks{};
    Phase sample(State& state) {
        LONG input = state.captured, dsp = state.completed;
        LONG dry = state.fallbackFrames, gaps = state.underruns;
        silentTicks = input == captured ? silentTicks + 1 : 0;
        bool late = dsp == completed || dry != fallback || gaps != underruns;
        captured = input;
        completed = dsp;
        fallback = dry;
        underruns = gaps;
        if (silentTicks) return Phase::captureStalled;
        return late && !state.bypass && !state.mute ? Phase::dryFallback : Phase::streaming;
    }
};

struct Status {
    const wchar_t* text;
    DWORD rgb;
};

// The tray owns lifecycle transitions. Both views resolve live controls in the same order.
inline Status audioStatus(const State& state) {
    constexpr DWORD error = 0xf57373, pending = 0xf6b15c, info = 0x8dbbf7;
    switch (state.phase) {
    case Phase::setup: return {L"Select input and output devices", info};
    case Phase::starting: return {L"Checking audio devices", info};
    case Phase::loading: return {L"Loading audio effects", info};
    case Phase::restarting: return {L"Restarting audio", pending};
    case Phase::disconnectedInput: return {L"Input device disconnected", error};
    case Phase::disconnectedOutput: return {L"Output device disconnected", error};
    case Phase::disconnectedBoth: return {L"Input and output devices disconnected", error};
    case Phase::invalidSettings: return {L"Invalid settings. Check VSTMic.json", error};
    case Phase::duplicate: return {L"Another audio engine is running", error};
    case Phase::stopped: return {L"Audio stopped. Restart from the tray", error};
    case Phase::stalled: return {L"Audio engine unresponsive", error};
    case Phase::captureStalled: return {L"Input stream stalled", error};
    case Phase::dryFallback: return {L"Processing delayed · check audio", pending};
    case Phase::deviceError: return {L"Audio devices unavailable · retrying", error};
    case Phase::preview: return {L"Preview · audio off", info};
    case Phase::test: return {L"Silent audio test", info};
    case Phase::streaming: break;
    }
    if (!state.active) return {L"Starting audio", info};
    if (state.mute) return {L"Microphone muted", pending};
    if (state.bypass) return {L"All effects bypassed", pending};
    if (state.faults) return {L"Plugin unavailable · bypassed", pending};
    switch (state.stateWarning) {
    case 1: return {L"Plugin settings restored from backup", pending};
    case 2: return {L"Could not save plugin settings", error};
    case 3: return {L"Could not restore plugin settings", error};
    }
    return {L"Live", 0x77d59b};
}

struct Control {
    Handle mapping;
    State* state;
    Control(const wchar_t* name, bool owner)
        : Control(std::wstring(name) + L".v6", owner) {}
private:
    Control(const std::wstring& name, bool owner)
        : mapping(owner ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                            0, sizeof(State), name.c_str())
                        : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str())),
          state(static_cast<State*>(MapViewOfFile(mapping.value, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(State)))) {
        if (!state) throw std::runtime_error("Cannot map engine controls");
    }
public:
    ~Control() { UnmapViewOfFile(state); }
};
}

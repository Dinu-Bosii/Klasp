#include "dsp/dsp.hpp"
#include "dsp/gain.hpp"
#include <stdexcept>
#include <limits>

using namespace vstmic;
static double response(Biquad filter, double hz, int channel) {
    double energy = 0;
    for (unsigned i = 0; i < 48000; ++i) {
        float frame[2]{};
        frame[channel] = float(std::sin(i * 2 * std::numbers::pi * hz / rate));
        filter.apply(frame, 1);
        if (frame[1-channel] != 0) throw std::runtime_error("Channel leakage");
        if (i >= 24000) energy += frame[channel] * frame[channel];
    }
    return 10 * std::log10(energy / 12000);
}

static int checkChannel(int channel) {
    if (!(response(Biquad::highPass(80), 20, channel) < -23)) return 1;
    if (!(std::abs(response(Biquad::highPass(80), 1000, channel)) < 0.01)) return 2;
    if (!(std::abs(response(Biquad::highShelf(7500, -3), 18000, channel) + 3) < 0.1)) return 3;
    if (!(std::abs(response(Biquad::highShelf(7500, -3), 300, channel)) < 0.01)) return 4;

    Settings settings;
    settings.thresholdDb = -20;
    settings.ratio = 2;
    Compressor comp(settings);
    float block[2]{};
    for (int i = 0; i < 48000; ++i) {
        block[channel] = 1;
        block[1-channel] = -0.5f;
        comp.apply(block, 1);
    }
    if (std::abs(block[channel] - 0.316228f) > 0.0001f || block[1-channel] != -block[channel]/2) return 6;
    for (int i = 0; i < 48000; ++i) {
        block[channel] = 0.01f;
        block[1-channel] = 0;
        comp.apply(block, 1);
    }
    if (block[channel] != 0.01f) return 7;
    return 0;
}

int main() {
    for (int channel : {0, 1})
        if (int result = checkChannel(channel)) return result;

    auto recovers = [](auto processor) {
        float bad[]{NAN, INFINITY, -INFINITY, NAN};
        processor.apply(bad, 2);
        for (float v : bad) if (v != 0) return false;
        float good[]{0.1f, -0.1f};
        processor.apply(good, 1);
        return good[0] > 0 && good[1] < 0 && std::isfinite(good[0]) && std::isfinite(good[1]);
    };
    if (!recovers(Biquad::highPass(80)) || !recovers(Compressor(Settings{})) ||
        !recovers(Limiter(Settings{}))) return 18;
    float extremes[]{std::numeric_limits<float>::max(), std::numeric_limits<float>::denorm_min()};
    Gain{}.apply(extremes, 1, 180);
    if (!std::isfinite(extremes[0]) || extremes[1] != 0) return 19;

    Gain gain;
    auto ramp = [&](int dbTenths, float midpoint, float endpoint) {
        float pair[]{1, -1, 1, -1};
        gain.apply(pair, 2, dbTenths);
        return std::abs(pair[0] - midpoint) < 0.001f && std::abs(pair[1] + midpoint) < 0.001f &&
               std::abs(pair[2] - endpoint) < 0.001f && std::abs(pair[3] + endpoint) < 0.001f;
    };
    if (!ramp(-200, 0.55f, 0.1f)) return 9;
    if (!ramp(0, 0.55f, 1.f) || !ramp(0, 1.f, 1.f)) return 10;

    // Limiter: below-ceiling passthrough, stereo-linked brickwall clamp, smooth release.
    Settings limCfg;
    limCfg.ceilingDb = -6;
    limCfg.limiterReleaseMs = 60;
    const float ceiling = float(std::pow(10.0, -6.0 / 20.0));
    Limiter lim(limCfg);
    float quiet[]{0.25f, -0.25f};
    lim.apply(quiet, 1);
    if (quiet[0] != 0.25f || quiet[1] != -0.25f) return 11;
    float peak[]{0.5f, -1.0f};
    lim.apply(peak, 1);
    if (!std::isfinite(peak[0]) || !std::isfinite(peak[1]) ||
        std::abs(peak[1] + ceiling) > 0.0001f ||
        std::abs(peak[0] - 0.5f * ceiling) > 0.0001f) return 12;
    // Release must not lift a slightly smaller second peak above the ceiling.
    float second[]{0.99999f, -0.99999f};
    lim.apply(second, 1);
    if (std::abs(second[0]) > ceiling || std::abs(second[1]) > ceiling) return 20;
    float tail[2]{0.1f, 0.1f};
    for (int i = 0; i < 48000; ++i) {
        tail[0] = tail[1] = 0.1f;
        lim.apply(tail, 1);
    }
    if (std::abs(tail[0] - 0.1f) > 0.0001f || std::abs(tail[1] - 0.1f) > 0.0001f) return 13;

    // Lookahead limiter: reports 144 frames latency, clamps peaks cleanly with no overshoot.
    limCfg.limiterLookahead = 1;
    Limiter look(limCfg);
    float corrupt[]{NAN, INFINITY};
    look.apply(corrupt, 1);
    if (look.latency() != Limiter::lookaheadFrames) return 14;
    float silent[2]{};
    for (unsigned i = 0; i < Limiter::lookaheadFrames; ++i) {
        silent[0] = silent[1] = 0.f;
        look.apply(silent, 1);
        if (silent[0] != 0 || silent[1] != 0) return 21;
    }
    float maxAbs = 0, peakAtDelay = 0;
    for (int i = 0; i < 350; ++i) {
        float s[2]{i == 0 ? 1.0f : 0.1f, i == 0 ? -1.0f : 0.1f};
        look.apply(s, 1);
        if (!std::isfinite(s[0]) || !std::isfinite(s[1])) return 15;
        float level = std::max(std::abs(s[0]), std::abs(s[1]));
        maxAbs = std::max(maxAbs, level);
        if (i == int(Limiter::lookaheadFrames)) peakAtDelay = level;
    }
    if (peakAtDelay < ceiling * 0.9f || maxAbs > ceiling + 0.0001f) return 16;
    // After the 144-frame window and release complete, O(1) sliding minimum must recover unity gain.
    float rec[2]{0.1f, 0.1f};
    for (int i = 0; i < 48000; ++i) {
        rec[0] = rec[1] = 0.1f;
        look.apply(rec, 1);
    }
    if (std::abs(rec[0] - 0.1f) > 0.0001f || std::abs(rec[1] - 0.1f) > 0.0001f) return 17;
    return 0;
}

#pragma once
#include "audio/delay_tap.hpp"
#include "config/parameters.hpp"
#include "dsp/sample.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace vstmic {
inline constexpr double rate = 48000;

class Biquad {
    double b0, b1, b2, a1, a2;
    struct State { double x = 0, y = 0; };
    State state[2]{};

    Biquad(double p, double q, double r, double d, double e, double f)
        : b0(p/d), b1(q/d), b2(r/d), a1(e/d), a2(f/d) {}

public:
    static Biquad highPass(double hz) {
        if (hz == 0) return {1, 0, 0, 1, 0, 0};
        const double w = 2 * std::numbers::pi * hz / rate;
        const double c = std::cos(w);
        const double alpha = std::sin(w) / std::numbers::sqrt2;
        return {(1+c)/2, -1-c, (1+c)/2, 1+alpha, -2*c, 1-alpha};
    }

    static Biquad highShelf(double hz, double db) {
        if (db == 0) return {1, 0, 0, 1, 0, 0};
        const double w = 2 * std::numbers::pi * hz / rate;
        const double a = std::pow(10.0, db / 40);
        const double c = std::cos(w);
        const double t = std::sqrt(2*a) * std::sin(w);
        const double u = a + 1, v = a - 1;
        return {a*(u+v*c+t), -2*a*(v+u*c), a*(u+v*c-t),
                u-v*c+t, 2*(v-u*c), u-v*c-t};
    }

    void reset() { state[0] = state[1] = {}; }

    void apply(float* stereo, unsigned frames) {
        auto s0 = state[0], s1 = state[1];
        for (unsigned i = 0; i < frames * 2; i += 2) {
            const double inL = cleanSample(stereo[i]);
            const double outL = b0 * inL + s0.x;
            s0.x = b1 * inL - a1 * outL + s0.y;
            s0.y = b2 * inL - a2 * outL;
            stereo[i] = cleanSample(float(outL));

            const double inR = cleanSample(stereo[i + 1]);
            const double outR = b0 * inR + s1.x;
            s1.x = b1 * inR - a1 * outR + s1.y;
            s1.y = b2 * inR - a2 * outR;
            stereo[i + 1] = cleanSample(float(outR));
        }
        if (std::abs(s0.x) + std::abs(s0.y) < 1e-25) s0 = {};
        if (std::abs(s1.x) + std::abs(s1.y) < 1e-25) s1 = {};
        state[0] = s0;
        state[1] = s1;
    }
};

class Compressor {
    double threshold, slope, attack, release, makeup;
    double envelope = 0;
    static double coefficient(double ms) { return std::exp(-1000 / (ms * rate)); }

public:
    void inheritEnvelope(const Compressor& old) { envelope = old.envelope; }
    void reset() { envelope = 0; }

    explicit Compressor(const Settings& s)
        : threshold(std::pow(10., s.thresholdDb / 20)), slope(1 / s.ratio - 1),
          attack(coefficient(s.attackMs)), release(coefficient(s.releaseMs)),
          makeup(std::pow(10., s.makeupDb / 20)) {}

    void apply(float* stereo, unsigned frames) {
        for (unsigned i = 0; i < frames * 2; i += 2) {
            const double left = cleanSample(stereo[i]), right = cleanSample(stereo[i+1]);
            const double level = std::max(std::abs(left), std::abs(right));
            const double coeff = level > envelope ? attack : release;
            envelope = level + (envelope - level) * coeff;
            const double gain = makeup * (envelope > threshold ? std::pow(envelope / threshold, slope) : 1);
            stereo[i] = cleanSample(float(left * gain));
            stereo[i+1] = cleanSample(float(right * gain));
        }
        if (envelope < 1e-25) envelope = 0;
    }
};

class Limiter {
public:
    static constexpr unsigned lookaheadFrames = limiterLookaheadFrames;
private:
    double ceiling, release, attack;
    double gain = 1;
    bool lookahead;
    DelayTap tap;
    std::array<float, 2 * lookaheadFrames> delayLine{};
    std::array<float, lookaheadFrames> targetWindow{};
    float minTarget = 1.f;
    unsigned cursor = 0;
    static double coefficient(double ms) { return std::exp(-1000 / (ms * rate)); }

public:
    unsigned latency() const { return lookahead ? lookaheadFrames : 0; }

    void configure(const Settings& s) {
        ceiling = std::pow(10., s.ceilingDb / 20);
        release = coefficient(s.limiterReleaseMs);
        lookahead = s.limiterLookahead >= 0.5;
    }

    explicit Limiter(const Settings& s) : attack(1.0 - std::exp(-4.0 / lookaheadFrames)) {
        configure(s);
        targetWindow.fill(1.f);
    }

    void apply(float* stereo, unsigned frames, bool enabled = true, bool wasEnabled = true) {
        // Keep the input history while bypassed. Fade gain on a single
        // timeline so a lookahead or power edit cannot duplicate a transient.
        for (unsigned i = 0; i < frames * 2; i += 2) {
            const float inL = cleanSample(stereo[i]);
            const float inR = cleanSample(stereo[i + 1]);
            tap.advance(enabled ? latency() : 0, inL == 0 && inR == 0);
            auto delayed = [&](unsigned channel, float input) {
                return tap.sample([&](unsigned lag) {
                    if (!lag) return input;
                    return delayLine[2 * ((cursor + lookaheadFrames - lag) % lookaheadFrames) + channel];
                });
            };
            const float outL = delayed(0, inL);
            const float outR = delayed(1, inR);
            delayLine[2 * cursor] = inL;
            delayLine[2 * cursor + 1] = inR;
            const double inLevel = std::max(std::abs(double(inL)), std::abs(double(inR)));
            const float nextTarget = enabled && lookahead && inLevel > ceiling ? float(ceiling / inLevel) : 1.0f;
            const float evicted = targetWindow[cursor];
            targetWindow[cursor] = nextTarget;
            cursor = (cursor + 1) % lookaheadFrames;

            if (nextTarget <= minTarget) {
                minTarget = nextTarget;
            } else if (evicted <= minTarget) {
                minTarget = *std::min_element(targetWindow.begin(), targetWindow.end());
            }
            const double outLevel = std::max(std::abs(double(outL)), std::abs(double(outR)));
            const double limit = outLevel > ceiling ? ceiling / outLevel : 1.0;
            if (!enabled && !wasEnabled)
                gain = 1;
            else if (!lookahead)
                gain = std::min(limit, 1.0 - (1.0 - gain) * release);
            else if (minTarget < gain)
                gain += (minTarget - gain) * attack;
            else
                gain = std::min<double>(minTarget, 1.0 - (1.0 - gain) * release);

            const double mix = enabled == wasEnabled ? double(enabled) :
                std::lerp(double(wasEnabled), double(enabled), double(i/2 + 1) / frames);
            const double applied = std::lerp(1., std::min(gain, limit), mix);
            stereo[i] = cleanSample(float(outL * applied));
            stereo[i + 1] = cleanSample(float(outR * applied));
        }
        if (1.0 - gain < 1e-12) gain = 1.0;
    }
};
}

#pragma once
#include "audio/delay_tap.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>

namespace vstmic {
// A single bounded observation per attempt. DSP fills it, then transfers
// ownership to the management thread for the expensive correlation search.
class DelayProbe {
public:
    static constexpr unsigned limit = 12000; // 250 ms at 48 kHz
private:
    static constexpr unsigned window = 2048;
    std::array<float, limit + 2*window> input{}, output{};
    unsigned count = 0;

    std::optional<unsigned> estimate(unsigned start,
                                     const std::array<double, limit + 2 * window + 1>& prefix) const {
        double energy = 0;
        for (unsigned i = start; i < start + window; ++i) energy += double(output[i]) * output[i];
        if (energy < 1e-6) return {};
        double best = 0;
        std::array<float, limit + 1> scores{};
        unsigned delay = 0;
        const float* y = output.data() + start;
        for (unsigned lag = 0; lag <= limit; ++lag) {
            const double power = prefix[start + window - lag] - prefix[start - lag];
            if (power < 1e-6) continue;
            const float* x = input.data() + (start - lag);
            float dot = 0;
            for (unsigned i = 0; i < window; ++i) dot += x[i] * y[i];
            if (!std::isfinite(dot)) return {};
            const double score = std::abs(double(dot)) / std::sqrt(power * energy);
            scores[lag] = float(score);
            if (score > best) { best = score; delay = lag; }
        }
        // Reject multiple equally plausible lags (tones or constant output).
        if (best < 0.4) return {};
        for (unsigned lag = 0; lag <= limit; ++lag)
            if (std::abs(int(delay) - int(lag)) > 8 && scores[lag] > best - 0.03) return {};
        return delay;
    }

public:
    void reset() { count = 0; }
    bool append(const float* dry, const float* wet, unsigned frames) {
        for (unsigned i = 0; i < frames && count < input.size(); ++i, ++count) {
            input[count] = dry[2*i];
            output[count] = wet[2*i];
        }
        return count == input.size();
    }
    std::optional<unsigned> measure() {
        std::array<double, limit + 2 * window + 1> prefix{};
        for (unsigned i = 0; i < limit + 2 * window; ++i)
            prefix[i + 1] = prefix[i] + double(input[i]) * input[i];
        auto a = estimate(limit, prefix);
        auto b = a ? estimate(limit + window, prefix) : std::nullopt;
        input.fill(0);
        output.fill(0);
        reset();
        if (!a || !b || std::abs(int(*a) - int(*b)) > 4) return {};
        return (*a + *b + 1) / 2;
    }
};

// Retain input history across worker replacement. The dry signal follows
// the same timeline while a replacement refills its internal delay.
class StageDelay {
    static constexpr unsigned fade = 240; // 5 ms
    std::array<float, 2 * DelayProbe::limit> history{};
    DelayTap tap;
    unsigned cursor = 0, consecutive = 0, blend = 0;
    float last[2]{};
    double correction[2]{};
    unsigned remaining = 0;
    bool wasWet = false;
public:
    void refill() { consecutive = 0; }
    // True when the processed signal contributes at the end of this packet.
    bool mix(const float* dry, float* wet, unsigned frames, unsigned delay, bool success) {
        if (delay > DelayProbe::limit) delay = 0;
        if (!success) consecutive = 0;
        for (unsigned i = 0; i < frames; ++i) {
            const bool settled = tap.advance(delay, dry[2*i] == 0.f && dry[2*i+1] == 0.f);
            const bool usable = success && settled && consecutive >= delay;
            if (usable && !wasWet) blend = 0;
            if (!usable && wasWet) remaining = fade;
            if (success && consecutive < DelayProbe::limit) ++consecutive;
            if (usable && blend < fade) ++blend;
            for (unsigned c = 0; c < 2; ++c) {
                const auto k = 2*i+c;
                const float aligned = tap.sample([&](unsigned lag) {
                    if (!lag) return dry[k];
                    return history[2*((cursor + DelayProbe::limit - lag) % DelayProbe::limit) + c];
                });
                history[2*cursor+c] = dry[k];
                float value = usable ? std::lerp(aligned, wet[k], float(blend)/fade) : aligned;
                // The worker cannot provide a tail after a crash. Decay the
                // boundary offset instead of replaying an old output block.
                if (remaining == fade) correction[c] = double(last[c]) - value;
                if (remaining) {
                    const double adjusted = value + correction[c] * (double(remaining)/fade);
                    constexpr double limit = std::numeric_limits<float>::max();
                    value = float(std::clamp(adjusted, -limit, limit));
                }
                last[c] = wet[k] = std::isnormal(value) ? value : 0.f;
            }
            if (remaining) --remaining;
            wasWet = usable;
            cursor = (cursor + 1) % DelayProbe::limit;
        }
        return wasWet;
    }
};
}

#pragma once
#include "dsp/sample.hpp"
#include <algorithm>
#include <cmath>

namespace vstmic {
// Linear amplitude ramp over one packet prevents clicks when dragging the slider.
class Gain {
    float current;
    int previous;
    static float amplitude(int tenths) {
        return std::pow(10.f, float(std::clamp(tenths, -600, 180)) / 200.f);
    }
public:
    explicit Gain(int tenths = 0) : current(amplitude(tenths)), previous(tenths) {}

    void apply(float* stereo, unsigned frames, int tenths) {
        if (!frames) return;
        if (tenths == 0 && current == 1.f) {
            for (unsigned i = 0; i < 2 * frames; ++i) stereo[i] = cleanSample(stereo[i]);
            previous = 0;
            return;
        }
        float target = previous == tenths ? current : amplitude(tenths);
        previous = tenths;
        const float delta = (target - current) / float(frames);
        for (unsigned i = 0; i < frames; ++i) {
            current += delta;
            stereo[2*i] = cleanSample(cleanSample(stereo[2*i]) * current);
            stereo[2*i+1] = cleanSample(cleanSample(stereo[2*i+1]) * current);
        }
        current = target;
    }
};
}

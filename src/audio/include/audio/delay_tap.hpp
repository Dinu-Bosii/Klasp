#pragma once
#include <cmath>
#include <limits>

namespace vstmic {
// Move one read position through the history. Jumping between two taps can
// play the same words twice. During speech, vary the rate by at most 1/16.
// In silence (including zero-filled startup history), settle immediately.
class DelayTap {
    static constexpr unsigned scale = 16;
    unsigned units = 0, quiet = std::numeric_limits<unsigned>::max();
public:
    bool settledAt(unsigned frames) const { return units == frames * scale; }
    bool advance(unsigned frames, bool silent) {
        const unsigned target = frames * scale;
        if (units != target) {
            if (quiet >= frames && quiet >= (units + scale - 1) / scale) units = target;
            else if (units < target) ++units;
            else --units;
        }
        if (!silent) quiet = 0;
        else if (quiet < std::numeric_limits<unsigned>::max()) ++quiet;
        return units == target;
    }

    template<class Read>
    float sample(Read read) const {
        const unsigned lag = units / scale, part = units % scale;
        const float a = read(lag);
        return part ? std::lerp(a, read(lag + 1), float(part) / scale) : a;
    }
};
}

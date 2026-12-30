#pragma once
#include <cmath>

namespace vstmic {
// Keep invalid samples and subnormal tails out of persistent DSP state.
inline float cleanSample(float value) {
    return std::isnormal(value) ? value : 0.f;
}
}

#pragma once
#include <algorithm>
#include <vector>
#include <cmath>
#include <stdexcept>

namespace cable {
// WASAPI timestamps the first frame in 100 ns units. Both clocks use QPC.
inline double elapsedMs(double sentMs, unsigned long long packetTime, unsigned frame) {
    return double(packetTime) / 10000.0 - sentMs + double(frame) / 48.0;
}

struct Summary {
    double minimum, median, p95, maximum;
};

inline bool pulse(float sample, double ms) {
    return std::isfinite(sample) && std::abs(sample) > 0.005f && ms > 0 && ms < 500;
}

inline Summary summarize(std::vector<double> values) {
    if (values.empty()) throw std::invalid_argument("No valid cable pulses");
    std::sort(values.begin(), values.end());
    const auto n = values.size();
    return {values.front(), (values[(n - 1) / 2] + values[n / 2]) / 2,
            values[n - 1 - n / 20], values.back()};
}
}

#pragma once
#include <array>
#include <cassert>
#include <cmath>
#include <numbers>

namespace vstmic {
// Fractional delay for near-unity clock correction at 48 kHz.
class Sinc {
    static constexpr unsigned phases = 64;
public:
    static constexpr unsigned taps = 16, past = taps / 2 - 1;
private:
    using Row = std::array<float, taps>;
    std::array<Row, phases + 1> table{};
public:
    Sinc() {
        for (unsigned p = 0; p <= phases; ++p) {
            double sum = 0;
            for (unsigned i = 0; i < taps; ++i) {
                const double x = std::numbers::pi * (double(i) - past - double(p) / phases);
                const double window = 0.54 + 0.46 * std::cos(2 * x / taps);
                const double weight = x == 0 ? 1 : window * std::sin(x) / x;
                table[p][i] = float(weight);
                sum += weight;
            }
            for (auto& weight : table[p]) weight /= float(sum);
        }
    }

    // The caller supplies samples [-7, +8] and a phase in [0, 1).
    float sample(const float* input, double phase) const {
        assert(phase >= 0 && phase < 1);
        const double index = phase * phases;
        const unsigned p = unsigned(index);
        auto dot = [&](const Row& row) {
            float sums[4]{};
            for (unsigned i = 0; i < taps; i += 4)
                for (unsigned j = 0; j < 4; ++j)
                    sums[j] += input[i+j] * row[i+j];
            return (sums[0] + sums[1]) + (sums[2] + sums[3]);
        };
        return std::lerp(dot(table[p]), dot(table[p+1]), float(index - p));
    }
};
}

// Compile against each revision's audio headers with the same Release flags.
#include "audio/buffer.hpp"
#include <chrono>
#include <cstdio>

static void measure(unsigned period, int ppm, bool bypass) {
    using Clock = std::chrono::steady_clock;
    Buffer buffer(1440);
    float input[960], output[960];
    for (unsigned i = 0; i < 960; ++i) input[i] = float(i) / 960;
    double capture = 0, checksum = 0;
    Clock::duration total{}, longest{};
    const unsigned calls = 120 * 48000 / period;
    unsigned first = calls;
    for (unsigned i = 0; i < calls; ++i) {
        while (capture <= double(i) * period / (1 + ppm * 1e-6)) {
            auto start = buffer.position();
            buffer.push(input, 480, 2);
            buffer.complete(start, input, 480);
            capture += 480;
        }
        auto start = Clock::now();
        buffer.render(output, period, 2, bypass);
        auto elapsed = Clock::now() - start;
        total += elapsed;
        longest = std::max(longest, elapsed);
        if (first == calls && output[0] != 0) first = i;
        checksum += output[i % (2 * period)];
    }
    using Us = std::chrono::duration<double, std::micro>;
    std::printf("%u frames %+d ppm %s mean %.3f us max %.3f us start %u frames gaps %zu checksum %.3f\n",
        period, ppm, bypass ? "dry" : "wet", Us(total).count()/calls, Us(longest).count(),
        first * period, buffer.underruns + buffer.drops + buffer.fallback, checksum);
}

int main() {
    std::printf("Buffer %zu bytes\n", sizeof(Buffer));
    measure(480, 0, false);
    measure(144, 500, false);
    measure(144, 500, true);
}

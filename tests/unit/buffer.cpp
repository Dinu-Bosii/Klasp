#include "audio/buffer.hpp"
#include <cstdio>

// Schedule the two clocks independently. A 500 ppm mismatch would move
// 1,440 frames in one minute without correction.
static bool clocks(unsigned period, int ppm, bool bypass = false, unsigned target = 1440) {
    Buffer buffer(target);
    float input[960], out[480];
    constexpr float tone[]{0, 1, 0, -1};
    for (unsigned i = 0; i < 480; ++i)
        input[2*i] = input[2*i+1] = tone[i % 4];
    const double interval = period / (1 + ppm * 1e-6);
    double capture = 0;
    for (double t = 0; t < 60 * 48000; t += interval) {
        while (capture <= t) {
            const auto start = buffer.position();
            buffer.push(input, 480, 2);
            if (!bypass && !buffer.complete(start, input, 480)) return false;
            capture += 480;
        }
        buffer.render(out, period, 1, bypass);
        if (t < 48000) continue;
        if (!buffer.queued() || buffer.queued() > target + 760) return false;
        for (unsigned i = 0; i < period; i += 2) {
            // Quadrature samples of a 12 kHz tone have unit combined power.
            // A nearly empty queue uses linear interpolation for the last
            // samples instead of waiting for future capture data.
            const double tolerance = buffer.queued() + period - i <= 10 ? 0.51 : 0.025;
            if (!(std::abs(out[i]*out[i] + out[i+1]*out[i+1] - 1) < tolerance)) return false;
            if (!ppm && (out[i] != input[2*i] || out[i+1] != input[2*i+2])) return false;
        }
    }
    return !buffer.underruns && !buffer.drops && !buffer.fallback;
}

static bool response() {
    vstmic::Sinc filter;
    double low = 0, high = 0;
    for (int hz = 0; hz <= 20000; hz += 50) {
        float real[vstmic::Sinc::taps], imag[vstmic::Sinc::taps];
        for (unsigned i = 0; i < vstmic::Sinc::taps; ++i) {
            const double angle = 2 * std::numbers::pi * hz * i / 48000;
            real[i] = float(std::cos(angle));
            imag[i] = float(std::sin(angle));
        }
        for (int p = 0; p < 256; ++p) {
            double phase = p / 256.;
            const double x = filter.sample(real, phase), y = filter.sample(imag, phase);
            const double angle = 2 * std::numbers::pi * hz * (7 + phase) / 48000;
            if (hz <= 16000 && std::hypot(x - std::cos(angle), y - std::sin(angle)) > 0.02)
                return false;
            double gain = std::hypot(x, y);
            if (!(gain > 0)) return false;
            auto& peak = hz <= 16000 ? low : high;
            peak = std::max(peak, std::abs(20 * std::log10(gain)));
        }
    }
    std::printf("Peak gain error through 16 kHz %.5f dB, above to 20 kHz %.5f dB\n", low, high);
    return low < 0.1 && high < 0.5;
}

static bool exactPacket() {
    Buffer buffer(480);
    float samples[480];
    std::fill_n(samples, 480, 0.5f);
    // The second packet starts at a fractional position with exactly enough
    // source samples and no lookahead for the final interpolation.
    for (unsigned n : {480u, 479u}) {
        buffer.push(samples, n, 1);
        buffer.render(samples, 480, 1, true);
        if (buffer.underruns || samples[479] != 0.5f) return false;
    }
    return true;
}

static bool largePacket() {
    Buffer buffer(1440);
    float out[2048];
    // Hold a high queue level until correction approaches +1,000 ppm.
    // A 2,048-frame request can then consume three extra source frames.
    for (int i = 0; i < 600; ++i) {
        buffer.push(nullptr, 4000 - buffer.queued(), 1);
        buffer.render(out, 480, 1, true);
    }
    for (int i = 0; i < 32; ++i) {
        if (buffer.queued() > 2050) buffer.render(out, buffer.queued() - 2050, 1, true);
        buffer.push(nullptr, 2050 - buffer.queued(), 1);
        buffer.render(out, 2048, 1, true);
        if (buffer.underruns || buffer.queued() > 3) return false;
    }
    return true;
}

int main() {
    if (!response()) return 11;
    if (!exactPacket()) return 15;
    if (!largePacket()) return 16;
    if (!clocks(144, -500, true)) return 13;
    if (!clocks(480, 500, false, 960)) return 14;
    for (unsigned period : {144u, 480u})
        for (int ppm : {-500, -100, 0, 100, 500})
            if (!clocks(period, ppm)) {
                std::printf("Failed period %u ppm %d\n", period, ppm);
                return 12;
            }
    Buffer timeline(4);
    float dry[8]{1,1,1,1,1,1,1,1}, wet[8]{2,2,2,2,2,2,2,2}, out[8]{};
    timeline.push(dry, 4, 2);
    if (!timeline.complete(0, wet, 4)) return 5;
    timeline.render(out, 1, 2);
    if (out[0] != 2 || timeline.complete(0, wet, 4)) return 6;
    timeline.render(out, 1, 2, true);
    if (out[0] >= 2 || out[0] <= 1) return 7; // bypass fade has started
    Buffer delayed(5);
    float frames[10]{1,1,2,2,3,3,4,4,5,5};
    delayed.push(frames, 5, 2);
    if (!delayed.complete(0, frames, 2, 2)) return 8;
    delayed.render(out, 4, 2);
    if (out[4] != 1 || out[6] != 2 || delayed.fallback != 2) return 9;
    Buffer b;
    float samples[1920]{};
    for (int i = 0; i < 960; ++i) samples[2*i] = 0.5f;
    b.push(samples, 960, 2);
    b.render(samples, 480, 2);
    for (int i = 0; i < 960; ++i) if (samples[i] != 0.25f) return 1;
    std::fill_n(samples, 1920, -1.f);
    b.render(samples, 960, 2);
    if (b.underruns != 1) return 2;
    for (int i = 960; i < 1920; ++i) if (samples[i] != 0) return 10;
    b.push(nullptr, 6000, 2);
    b.render(samples, 960, 2);
    for (float sample : samples) if (sample != 0) return 3;
    return b.drops == 1201 ? 0 : 4;
}

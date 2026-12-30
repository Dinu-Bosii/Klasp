#pragma once
#include "audio/delay_tap.hpp"
#include "audio/sinc.hpp"
#include <algorithm>
#include <array>
#include <cmath>

// Both WASAPI clients are serviced by one thread. Keep only recent mono frames.
class Buffer {
    static constexpr unsigned maxDelay = 24000; // 500 ms across all stages
    static constexpr unsigned fade = 240;
    std::array<float, 4800 + maxDelay> history{};
    std::array<unsigned, 4800> latency{};
    unsigned dryDelay = 0, mix = fade;
    vstmic::DelayTap dryTap;
    inline static const vstmic::Sinc sinc{};
    bool started = false;
    std::array<float, 4800> data{};
    std::array<float, 4800> wet{};
    std::array<unsigned char, 4800> ready{};
    size_t written = 0;
    size_t read = 0, count = 0;
    double phase = 0;
    bool primed = false;
    const size_t target;
    template<size_t N>
    float interpolate(const std::array<float, N>& ring, size_t start) const {
        if (start + sinc.taps <= N) return sinc.sample(ring.data() + start, phase);
        float window[vstmic::Sinc::taps];
        for (unsigned i = 0; i < sinc.taps; ++i) window[i] = ring[(start+i) % N];
        return sinc.sample(window, phase);
    }

    bool wetWindow(size_t start) const {
        static constexpr auto allReady = [] {
            std::array<unsigned char, vstmic::Sinc::taps> flags{};
            flags.fill(1);
            return flags;
        }();
        if (start + sinc.taps <= ready.size())
            return std::equal(allReady.begin(), allReady.end(), ready.data() + start);
        for (unsigned i = 0; i < sinc.taps; ++i)
            if (!ready[(start+i) % ready.size()]) return false;
        return true;
    }
    // Average over 300 ms (whole cycles of 2, 3, 5 and 10 ms callbacks).
    // A single occupancy reading includes the capture packet's sawtooth.
    unsigned observed = 0;
    double occupancy = 0, reference = 0, drift = 0, ppm = 0;

    double readStep(size_t frames) {
        observed += unsigned(frames);
        occupancy += double(count) * frames;
        if (observed >= 14400) {
            const double mean = occupancy / observed;
            // Smaller render packets normally see less than the priming level.
            if (!reference) reference = std::clamp(mean, double(target) - 240, double(target));
            // Integrate persistent error so correcting a steady clock mismatch
            // doesn't require keeping the queue permanently high or low.
            const double error = std::abs(mean - reference) <= 4 ? 0 : mean - reference;
            const double seconds = observed / 48000.;
            drift = std::clamp(drift + 0.06 * error * seconds, -1000., 1000.);
            const double desired = std::clamp(drift + error * 2, -1000., 1000.);
            ppm += (desired - ppm) * 0.25;
            if (std::abs(ppm) < 0.1) ppm = 0;
            observed = 0;
            occupancy = 0;
        }
        return 1 + ppm * 1e-6;
    }
public:
    explicit Buffer(size_t targetFrames = 960) : target(targetFrames) {}
    size_t drops = 0, underruns = 0;

    size_t fallback = 0;
    size_t position() const { return written; }
    size_t queued() const { return count; }

    // Only the I/O thread touches this ring. Never splice a late packet into
    // audio already played, or let a wrapped slot accept an old result.
    bool complete(size_t start, const float* stereo, size_t frames, unsigned delay = 0) {
        const auto age = written - start;
        if (age > count || age < frames) return false;
        for (size_t i = 0; i < frames; ++i) {
            auto slot = (start + i) % data.size();
            float sample = stereo[2*i]*0.5f + stereo[2*i+1]*0.5f;
            latency[slot] = delay <= maxDelay ? delay : 0;
            wet[slot] = sample;
            ready[slot] = std::isfinite(sample);
        }
        return true;
    }

    void push(const float* src, size_t frames, size_t channels) {
        while (frames--) {
            float sample = 0;
            if (src) {
                double sum = 0;
                for (size_t c = 0; c < channels; ++c) sum += *src++;
                sample = float(sum / double(channels));
            }
            if (count == data.size()) {
                read = (read + 1) % data.size();
                --count;
                ++drops;
            }
            history[written % history.size()] = sample;
            auto slot = written++ % data.size();
            data[slot] = sample;
            ready[slot] = false;
            ++count;
        }
    }

    void render(float* dst, size_t frames, size_t channels, bool bypass = false) {
        if (count >= target) primed = true;
        double step = primed ? readStep(frames) : 1;
        // A capture packet can slip across a callback boundary before the
        // controller sees it. Never skip a source frame when this close to empty.
        if (count == frames) step = 0.999;
        // At +1,000 ppm a fractional start can cost one additional frame.
        else if (count <= frames + frames / 1000 + 1) step = std::min(step, 1.);
        for (size_t i = 0; i < frames; ++i) {
            float sample = 0;
            if (primed && (!count || (count == 1 && i + 1 < frames))) {
                primed = false;
                started = false;
                phase = 0;
                observed = 0;
                occupancy = reference = drift = ppm = 0;
                ++underruns;
            }
            if (primed) {
                auto next = (read + 1) % data.size();
                if (!bypass && !ready[read]) ++fallback;
                if (ready[read]) dryDelay = latency[read];
                dryTap.advance(dryDelay, data[read] == 0.f);
                // Match the source frame of the processed packet, including
                // when the next packet is missing or the ring has wrapped.
                const size_t frame = written - count;
                if (!started) mix = bypass || !ready[read] ? 0 : fade;
                started = true;
                if (!ready[read]) mix = 0;
                else if (bypass && mix) --mix;
                else if (!bypass && mix < fade) ++mix;
                auto value = [&](size_t i, size_t position) {
                    if (ready[i] && mix == fade) return wet[i];
                    const float dry = dryTap.sample([&](unsigned lag) {
                        return position >= lag ? history[(position - lag) % history.size()] : 0.f;
                    });
                    return ready[i] ? std::lerp(dry, wet[i], float(mix)/fade) : dry;
                };
                // Use existing queue lookahead only. Avoid reading overwritten
                // history or filtering across missing DSP replies.
                const bool room = count > sinc.taps/2 && count + sinc.past <= data.size();
                const size_t start = (read + data.size() - sinc.past) % data.size();
                if (!phase || count == 1) sample = value(read, frame);
                else if (room && mix == fade && frame >= sinc.past && wetWindow(start))
                    sample = interpolate(wet, start);
                else if (room && !mix && frame >= dryDelay + sinc.past && dryTap.settledAt(dryDelay))
                    sample = interpolate(history, (frame - dryDelay - sinc.past) % history.size());
                else sample = std::lerp(value(read, frame), value(next, frame + 1), float(phase));
                phase += step;
                const auto advance = size_t(phase);
                phase -= advance;
                read = (read + advance) % data.size();
                count -= advance;
            }
            std::fill_n(dst, channels, sample);
            dst += channels;
        }
    }
};


#include "../cable_latency.hpp"

int main() {
    // Send at 1 s, packet starts at 1.080 s, pulse is 5 ms into the packet.
    if (cable::elapsedMs(1000, 10800000, 240) != 85) return 1;
    auto even = cable::summarize({120, 110, 150, 100});
    if (even.minimum != 100 || even.median != 115 || even.maximum != 150) return 2;
    if (cable::summarize({8, 2, 1}).median != 2) return 3;
    std::vector<double> trials;
    for (int i = 30; i > 0; --i) trials.push_back(i);
    if (cable::summarize(trials).p95 != 29) return 4;
    if (cable::summarize({7}).p95 != 7) return 5;
    if (cable::elapsedMs(10, 90000, 0) != -1) return 6;
    if (cable::pulse(0.005f, 20) || cable::pulse(0.02f, 0) || cable::pulse(0.02f, 500) ||
        cable::pulse(NAN, 20) || !cable::pulse(-0.02f, 20)) return 7;
    try {
        cable::summarize({});
        return 8;
    } catch (const std::invalid_argument&) {}
    return 0;
}

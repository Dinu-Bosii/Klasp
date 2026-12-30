#pragma once
#include <iterator>
#include <string_view>

namespace vstmic {
inline constexpr unsigned limiterLookaheadFrames = 144; // 3 ms at 48 kHz

struct Settings {
    double highPassHz = 80;
    double shelfHz = 7500;
    double shelfDb = -3;
    double thresholdDb = -18;
    double ratio = 3;
    double attackMs = 10;
    double releaseMs = 120;
    double makeupDb = 0;
    double ceilingDb = -1;
    double limiterReleaseMs = 60;
    double limiterLookahead = 0;
};

struct BuiltinKind {
    std::wstring_view kind;
    const wchar_t* title;
};
inline constexpr BuiltinKind builtinKinds[]{
    {L"highpass", L"High-pass filter"},
    {L"shelf", L"High shelf"},
    {L"compressor", L"Compressor"},
    {L"limiter", L"Limiter"},
};
inline constexpr bool isBuiltinKind(std::wstring_view kind) {
    for (const auto& b : builtinKinds)
        if (b.kind == kind) return true;
    return false;
}
inline constexpr const wchar_t* builtinTitle(std::wstring_view kind) {
    for (const auto& b : builtinKinds)
        if (b.kind == kind) return b.title;
    return nullptr;
}

struct Field {
    std::wstring_view kind;
    wchar_t const* key;
    wchar_t const* label;
    double low, high, step;
    double Settings::* value;
    bool toggle = false;
};
inline constexpr Field fields[]{
    {L"highpass", L"highPassHz", L"Cutoff (Hz)", 0, 500, 5, &Settings::highPassHz},
    {L"shelf", L"shelfHz", L"Shelf (Hz)", 1000, 20000, 250, &Settings::shelfHz},
    {L"shelf", L"shelfDb", L"Shelf gain (dB)", -18, 0, 1, &Settings::shelfDb},
    {L"compressor", L"thresholdDb", L"Threshold (dB)", -60, 0, 1, &Settings::thresholdDb},
    {L"compressor", L"ratio", L"Ratio", 1, 20, 0.5, &Settings::ratio},
    {L"compressor", L"makeupDb", L"Makeup (dB)", -24, 18, 1, &Settings::makeupDb},
    {L"compressor", L"attackMs", L"Attack (ms)", 0.1, 200, 1, &Settings::attackMs},
    {L"compressor", L"releaseMs", L"Release (ms)", 5, 2000, 5, &Settings::releaseMs},
    {L"limiter", L"ceilingDb", L"Ceiling (dB)", -24, 0, 0.5, &Settings::ceilingDb},
    {L"limiter", L"limiterReleaseMs", L"Release (ms)", 5, 1000, 5, &Settings::limiterReleaseMs},
    {L"limiter", L"limiterLookahead", L"Smooth lookahead (3 ms)", 0, 1, 1, &Settings::limiterLookahead, true},
};

static_assert([] {
    for (size_t i = 0; i < std::size(builtinKinds); ++i) {
        for (size_t j = i + 1; j < std::size(builtinKinds); ++j)
            if (builtinKinds[i].kind == builtinKinds[j].kind) return false;
        bool hasField = false;
        for (const auto& f : fields)
            if (f.kind == builtinKinds[i].kind) hasField = true;
        if (!hasField) return false;
    }
    for (const auto& f : fields)
        if (!isBuiltinKind(f.kind)) return false;
    return true;
}(), "builtinKinds and fields must stay in sync with no duplicates");
}

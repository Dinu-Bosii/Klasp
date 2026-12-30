#include <windows.h>
#include <winrt/base.h>
#include "config/settings.hpp"
#include <fstream>

using namespace vstmic;
int main() {
    winrt::init_apartment();
    auto empty = parseSettings("{}");
    if (!empty.input.empty() || !empty.output.empty() || !empty.stages.empty()) return 17;
    auto settings = parseSettings(R"({"thresholdDb":-20,"ratio":2})");
    if (!settings.input.empty() || !settings.output.empty()) return 17;
    if (settings.stages.size() != 3 || settings.stages[0].kind != L"highpass" ||
        settings.stages[1].kind != L"shelf" || settings.stages[2].kind != L"compressor") return 5;
    for (auto bad : {"{", R"({"ratio":0})", R"({"ratio":"invalid"})", R"({"attackMs":-5})"}) {
        try { parseSettings(bad); return 8; }
        catch (const std::runtime_error&) {}
    }
    for (auto bad : {
        R"({"input":"","output":"","chain":[{"type":"unknown"}]})",
        R"({"input":"","output":"","chain":[{"type":"vst3"}]})",
        R"({"input":"","output":"","chain":[{"type":"vst3","path":"C:/a.vst3","id":"../a"}]})",
        R"({"input":"","output":"","chain":[{"type":"vst3","path":"C:/a.vst3","id":"ab"},{"type":"vst3","path":"C:/b.vst3","id":"ab"}]})",
        R"({"input":"","output":"","chain":[],"inputGain":-61})",
        R"({"input":"","output":"","chain":[],"outputGain":19})"}) {
        try { parseSettings(bad); return 18; }
        catch (const std::runtime_error&) {}
    }
    auto legacy = parseSettings(serializeSettings(settings));
    if (legacy.stages.size() != 3 || legacy.stages[2].params.ratio != 2 ||
        legacy.stages[2].params.thresholdDb != -20) return 1;

    auto session = parseSettings(R"({
        "input":"mic \"A\"", "output":"cable", "inputGain":-4.5, "outputGain":2.5,
        "chain":[{"type":"vst3","path":"C:\\fx\\test.vst3","enabled":false},
                 {"type":"highpass","highPassHz":132},
                 {"type":"vst3","path":"C:\\fx\\test.vst3","id":"dead-beef"}]
    })");
    auto restored = parseSettings(serializeSettings(session));
    if (restored.input != L"mic \"A\"" || restored.output != L"cable" ||
        restored.inputGain != -4.5 || restored.outputGain != 2.5) return 2;
    const auto& chain = restored.stages;
    if (chain.size() != 3 || chain[0].enabled || chain[0].path != L"C:\\fx\\test.vst3" ||
        chain[0].id.empty() || chain[0].id != session.stages[0].id ||
        chain[1].kind != L"highpass" || chain[1].params.highPassHz != 132 ||
        chain[2].id != L"dead-beef" || !chain[2].enabled) return 3;
    session.stages.clear();
    if (!parseSettings(serializeSettings(session)).stages.empty()) return 4;
    {
        auto limSession = parseSettings(R"({"input":"A","output":"B","chain":[{"type":"limiter","ceilingDb":-3.5,"limiterReleaseMs":80,"limiterLookahead":1}]})");
        auto limRoundTrip = parseSettings(serializeSettings(limSession));
        if (limRoundTrip.stages.size() != 1 || limRoundTrip.stages[0].kind != L"limiter" ||
            limRoundTrip.stages[0].params.ceilingDb != -3.5 ||
            limRoundTrip.stages[0].params.limiterReleaseMs != 80 ||
            limRoundTrip.stages[0].params.limiterLookahead != 1) return 23;
        for (auto bad : {
            R"({"input":"","output":"","chain":[{"type":"limiter","ceilingDb":1}]})",
            R"({"input":"","output":"","chain":[{"type":"limiter","limiterReleaseMs":1}]})",
            R"({"input":"","output":"","chain":[{"type":"limiter","limiterLookahead":2}]})"}) {
            try { parseSettings(bad); return 24; }
            catch (const std::runtime_error&) {}
        }
    }

    auto path = std::filesystem::temp_directory_path() /
        (L"vstmic-settings-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(GetTickCount64()) + L".json");
    auto first = R"({"input":"A","output":"B","chain":[],"inputGain":-5})";
    auto second = R"({"input":"C","output":"D","chain":[]})";
    saveSettings(path, first);
    saveSettings(path, second);
    bool recovery = false;
    if (reviewSettings(path, recovery).input != L"C" || recovery) return 13;
    std::ofstream(path) << "{";
    try { loadSettings(path); return 14; } catch (const std::runtime_error&) {}
    auto draft = reviewSettings(path, recovery);
    if (!recovery || draft.input != L"A" || draft.inputGain != -5) return 15;
    saveSettings(path, second);
    if (readSettings(path.wstring() + L".bak").input != L"A" ||
        reviewSettings(path, recovery).input != L"C" || recovery) return 16;
    {
        std::ifstream invalid(std::filesystem::path(path.wstring() + L".invalid"), std::ios::binary);
        if (invalid.get() != '{' || invalid.get() != EOF) return 19;
    }
    // Leftover .tmp/.bak.tmp from a hard-killed save must not break load or the next save.
    saveSettings(path, first);
    std::ofstream(std::filesystem::path(path.wstring() + L".tmp"), std::ios::binary | std::ios::trunc) << "{partial";
    std::ofstream(std::filesystem::path(path.wstring() + L".bak.tmp"), std::ios::binary | std::ios::trunc) << "{partial";
    if (loadSettings(path).input != L"A") return 29;
    saveSettings(path, second);
    if (readSettings(path).input != L"C" ||
        readSettings(path.wstring() + L".bak").input != L"A" ||
        std::filesystem::exists(path.wstring() + L".tmp") ||
        std::filesystem::exists(path.wstring() + L".bak.tmp")) return 30;
    std::filesystem::remove(path);
    std::filesystem::remove(path.wstring() + L".bak");
    std::filesystem::remove(path.wstring() + L".invalid");

    // Preset export/import round-trip, privacy stripping, and validation.
    auto stateDir = std::filesystem::temp_directory_path() /
        (L"vstmic-state-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    std::filesystem::create_directories(stateDir);
    {
        struct Header { uint32_t version, proc, ctrl; } h{0x32534d56u, 4, 0};
        const unsigned char payload[4]{1, 2, 3, 4};
        uint32_t hash = 2166136261u;
        for (size_t i = 0; i < sizeof h; ++i) hash = (hash ^ reinterpret_cast<const unsigned char*>(&h)[i]) * 16777619u;
        for (auto b : payload) hash = (hash ^ b) * 16777619u;
        std::ofstream snap(stateDir / L"dead-beef.bin", std::ios::binary);
        snap.write(reinterpret_cast<const char*>(&h), sizeof h);
        snap.write(reinterpret_cast<const char*>(payload), sizeof payload);
        snap.write(reinterpret_cast<const char*>(&hash), sizeof hash);
    }
    auto presetFile = stateDir / L"share.klasp.json";
    auto exportSession = parseSettings(R"({
        "input":"My Personal USB Mic", "output":"My Headphones", "inputGain":-3.5, "outputGain":1.5,
        "chain":[{"type":"highpass","highPassHz":95},
                 {"type":"vst3","path":"C:\\Users\\secret\\VST3\\Demo.vst3","id":"dead-beef","enabled":false}]
    })");
    exportPreset(presetFile, exportSession, stateDir);
    std::string rawPreset;
    {
        std::ifstream in(presetFile, std::ios::binary);
        rawPreset.assign(std::istreambuf_iterator<char>{in}, {});
        if (rawPreset.find("My Personal USB Mic") != std::string::npos ||
            rawPreset.find("My Headphones") != std::string::npos ||
            rawPreset.find("secret") != std::string::npos ||
            rawPreset.find("dead-beef") != std::string::npos) return 20;
    }
    // Flip a checksum character in the exported VMS2 base64 snapshot; parsePreset must reject it.
    {
        auto key = rawPreset.find("\"state\":\"");
        if (key == std::string::npos) return 26;
        auto bad = rawPreset;
        auto pos = key + 9 + 24;
        bad[pos] = bad[pos] == 'A' ? 'B' : 'A';
        try { parsePreset(bad); return 27; }
        catch (const std::runtime_error&) {}
    }
    auto imported = importPreset(presetFile);
    if (imported.inputGain != -3.5 || imported.outputGain != 1.5 || imported.stages.size() != 2 ||
        imported.stages[0].stage.kind != L"highpass" || imported.stages[0].stage.params.highPassHz != 95 ||
        imported.stages[1].stage.kind != L"vst3" || imported.stages[1].stage.enabled ||
        imported.stages[1].stage.path != L"Demo.vst3" || imported.stages[1].state.size() != 20 ||
        imported.stages[1].state[12] != 1 || imported.stages[1].state[15] != 4) return 21;
    for (auto bad : {
        R"({"format":"other","version":1,"chain":[]})",
        R"({"format":"klasp-preset","version":2,"chain":[]})",
        R"({"format":"klasp-preset","version":1,"chain":[{"type":"vst3","plugin":"..\\evil.vst3"}]})",
        R"({"format":"klasp-preset","version":1,"chain":[{"type":"vst3","plugin":"C:\\evil.vst3"}]})",
        R"({"format":"klasp-preset","version":1,"chain":[{"type":"vst3","plugin":"a.vst3","state":"!!!"}]})",
        R"({"format":"klasp-preset","version":1,"chain":[{"type":"vst3","plugin":"a.vst3","state":"AAAA"}]})",
        R"({"format":"klasp-preset","version":1,"chain":[{"type":"vst3","plugin":".vst3"}]})",
        R"({"format":"klasp-preset","version":1,"chain":[{"type":"vst3","plugin":"..vst3"}]})",
        R"({"format":"klasp-preset","version":1,"inputGain":99,"chain":[]})"}) {
        try { parsePreset(bad); return 22; }
        catch (const std::runtime_error&) {}
    }
    std::filesystem::remove_all(stateDir);
    // Accept valid settings below 1 MiB and reject valid settings padded past 1 MiB.
    auto sizePath = std::filesystem::temp_directory_path() /
        (L"vstmic-size-" + std::to_wstring(GetCurrentProcessId()) + L".json");
    {
        std::ofstream okFile(sizePath, std::ios::binary | std::ios::trunc);
        okFile << R"({"input":"","output":"","chain":[]})";
    }
    try { readSettings(sizePath); }
    catch (const std::exception&) { std::filesystem::remove(sizePath); return 24; }
    {
        std::ofstream huge(sizePath, std::ios::binary | std::ios::trunc);
        huge << R"({"input":"","output":"","chain":[]})";
        std::string chunk(65536, ' ');
        for (int i = 0; i < 17; ++i) huge << chunk;
    }
    try { readSettings(sizePath); std::filesystem::remove(sizePath); return 25; }
    catch (const std::runtime_error&) { std::filesystem::remove(sizePath); }
    // Accept 256 stages and reject 257 stages in Klasp.json.
    {
        auto makeChain = [](size_t count) {
            std::string json = R"({"input":"","output":"","chain":[)";
            for (size_t i = 0; i < count; ++i) {
                if (i) json += ',';
                json += R"({"type":"highpass"})";
            }
            json += "]}";
            return json;
        };
        if (parseSettings(makeChain(256)).stages.size() != 256) return 28;
        try { parseSettings(makeChain(257)); return 28; }
        catch (const std::runtime_error&) {}
    }
    // Item 4: Missing chain with non-legacy keys triggers recovery and preserves valid backup.
    {
        auto recDir = std::filesystem::temp_directory_path() /
            (L"klasp-missing-chain-" + std::to_wstring(GetCurrentProcessId()));
        std::filesystem::create_directories(recDir);
        auto primary = recDir / L"Klasp.json";
        auto backup = std::filesystem::path(primary.wstring() + L".bak");
        auto invalid = std::filesystem::path(primary.wstring() + L".invalid");
        std::ofstream(backup, std::ios::binary | std::ios::trunc)
            << R"({"input":"A","output":"B","chain":[{"type":"limiter","enabled":true,"ceilingDb":-2}]})";
        std::ofstream(primary, std::ios::binary | std::ios::trunc)
            << R"({"input":"A","output":"B"})";
        bool recFlag = false;
        auto reviewed = reviewSettings(primary, recFlag);
        if (!recFlag || reviewed.stages.size() != 1 || reviewed.stages[0].kind != L"limiter") {
            std::filesystem::remove_all(recDir);
            return 29;
        }
        saveSettings(primary, serializeSettings(reviewed));
        if (!std::filesystem::exists(invalid) ||
            readSettings(backup).stages.size() != 1 ||
            readSettings(backup).stages[0].kind != L"limiter") {
            std::filesystem::remove_all(recDir);
            return 30;
        }
        std::filesystem::remove_all(recDir);
        try { parseSettings(R"({"unknown":1})"); return 31; }
        catch (const std::runtime_error&) {}
        if (!parseSettings("{}").stages.empty()) return 32;
        if (parseSettings(R"({"highPassHz":90})").stages.size() != 3) return 33;
    }
    // Item 8: Reject VST3 instance IDs that collide case-insensitively on Windows.
    {
        try {
            parseSettings(R"({"input":"","output":"","chain":[
                {"type":"vst3","path":"C:\\VST3\\A.vst3","id":"ab"},
                {"type":"vst3","path":"C:\\VST3\\B.vst3","id":"AB"}]})");
            return 34;
        } catch (const std::runtime_error&) {}
    }
    // Item 9: Read legacy vstmic-preset v1 while continuing to export klasp-preset.
    {
        auto legacyPreset = parsePreset(R"({"format":"vstmic-preset","version":1,"inputGain":-2,"outputGain":1,"chain":[{"type":"highpass","enabled":false,"highPassHz":120}]})");
        if (legacyPreset.inputGain != -2 || legacyPreset.outputGain != 1 || legacyPreset.stages.size() != 1 ||
            legacyPreset.stages[0].stage.enabled || legacyPreset.stages[0].stage.params.highPassHz != 120)
            return 35;
    }
    // Item 15: Export enforces the same byte limit (including trailing newline) without clobbering destination.
    {
        auto limDir = std::filesystem::temp_directory_path() /
            (L"klasp-preset-limit-" + std::to_wstring(GetCurrentProcessId()));
        std::filesystem::create_directories(limDir);
        auto out = limDir / L"limited.klasp.json";
        std::ofstream(out, std::ios::binary | std::ios::trunc) << "KEEP";
        Session emptySession;
        auto text = serializePreset(emptySession, {});
        try {
            exportPreset(out, emptySession, {}, {}, {}, text.size());
            std::filesystem::remove_all(limDir);
            return 36;
        } catch (const std::runtime_error&) {}
        std::ifstream verifyKeep(out, std::ios::binary);
        std::string keep((std::istreambuf_iterator<char>{verifyKeep}), {});
        verifyKeep.close();
        if (keep != "KEEP") {
            std::filesystem::remove_all(limDir);
            return 37;
        }
        exportPreset(out, emptySession, {}, {}, {}, text.size() + 1);
        importPreset(out, text.size() + 1);
        std::filesystem::remove_all(limDir);
    }
    return 0;
}

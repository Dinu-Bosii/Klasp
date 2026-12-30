#pragma once
#include "config/parameters.hpp"
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace vstmic {
struct Stage {
    std::wstring kind;
    std::wstring path;
    bool enabled = true;
    Settings params{};
    std::wstring id{};
};

struct Session {
    std::wstring input, output;
    double inputGain = 0, outputGain = 0;
    std::vector<Stage> stages;
};

struct PresetStage {
    Stage stage;
    std::vector<unsigned char> state;
};

struct Preset {
    double inputGain = 0, outputGain = 0;
    std::vector<PresetStage> stages;
};

Session parseSettings(std::string_view text);
std::string serializeSettings(const Session& session);
std::filesystem::path settingsPath();
std::filesystem::path pluginStateDir();
Session readSettings(const std::filesystem::path& path);
Session loadSettings(const std::filesystem::path& path = settingsPath());
Session reviewSettings(const std::filesystem::path& path, bool& recovery);
void saveSettings(const std::filesystem::path& path, const std::string& text);

inline constexpr uintmax_t presetFileLimit = 256ull * 1024 * 1024;
std::string serializePreset(const Session& session, const std::filesystem::path& stateDir = pluginStateDir(),
                          const std::unordered_map<std::wstring, std::vector<unsigned char>>& pendingStates = {},
                          const std::unordered_set<std::wstring>& skipIds = {});
Preset parsePreset(std::string_view text);
void exportPreset(const std::filesystem::path& file, const Session& session,
                  const std::filesystem::path& stateDir = pluginStateDir(),
                  const std::unordered_map<std::wstring, std::vector<unsigned char>>& pendingStates = {},
                  const std::unordered_set<std::wstring>& skipIds = {},
                  uintmax_t maxFileBytes = presetFileLimit);
Preset importPreset(const std::filesystem::path& file, uintmax_t maxFileBytes = presetFileLimit);
}

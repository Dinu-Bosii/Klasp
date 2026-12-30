#pragma once
#include "view.hpp"
#include "vstmic/version.h"
#include <optional>
#include "rack.hpp"
#include "routing.hpp"
#include "metrics.hpp"

namespace {
struct SettingsView : View {
    using Gain = vstmic::EngineClient::Gain;
    std::optional<StageMeter> inputMeter, outputMeter;
    std::optional<TextBlock> footerTip;
    Rack rack{*this};
    Routing routingView{*this};
    void (*restartAudio)();
    explicit SettingsView(void (*restart)()) : restartAudio(restart) {}

    // WinUI sliders can produce -0, which JSON distinguishes from 0 as text.
    static double gainDb(double db) { return db == 0 ? 0.0 : db; }

    vstmic::Session draft() {
        rack.readRows();
        vstmic::Session result;
        routingView.read(result);
        result.stages = rack.stages;
        return result;
    }

    std::string serialize() { return vstmic::serializeSettings(draft()); }

    std::string savedText;
    bool recovering = false, usingDefaults = false, importing = false, previewMode = false;
    bool lastMuted = false, lastBypassed = false, controlsSynced = false;
    bool showMetrics = false, lastFooterActive = false, footerHovered = false;
    ULONGLONG lastMetricsAt = 0;
    ProcessMetrics metrics;
    ProcessMetrics::Snapshot lastMetricsSnap{};
    std::wstring lastStatusText, lastFooterText, lastFooterTip;
    std::filesystem::path destination = vstmic::settingsPath();
    std::filesystem::path stateDir = vstmic::pluginStateDir();
    std::unordered_map<std::wstring, std::vector<unsigned char>> pendingStates;
    std::unordered_set<std::wstring> pendingResets;
    ULONGLONG saveAt = 0;
    LONG devicesSeen = 0, appliedGeneration = 0;
    bool saveFailed = false, restartFailed = false;
    std::optional<LONG> retiring;
    enum class CommitResult { failed, savedRestartFailed, ok };
    bool isPreview() { return previewMode || engine.preview(); }

    struct StageKey {
        std::wstring kind, path, id;
        bool enabled = true;
        bool operator==(const StageKey&) const = default;
    };
    struct RoutingKey {
        std::wstring input, output;
        std::vector<StageKey> stages;
        bool operator==(const RoutingKey&) const = default;
    };
    RoutingKey routing;
    std::vector<vstmic::Stage> applied;

    static RoutingKey routingKey(const vstmic::Session& session) {
        RoutingKey key{session.input, session.output, {}};
        key.stages.reserve(session.stages.size());
        for (size_t i = 0; i < session.stages.size(); ++i) {
            const auto& stage = session.stages[i];
            key.stages.push_back({stage.kind, stage.path, stage.id,
                                  i < vstmic::EngineClient::slots ? true : stage.enabled});
        }
        return key;
    }
    RoutingKey routingKey() { return routingKey(draft()); }

    void publish(const vstmic::Session& session) {
        auto generation = engine.generation();
        if (retiring == generation || recovering || !engine.active() || routingKey(session) != routing ||
            session.stages.size() != applied.size()) return;
        for (size_t i = 0; i < applied.size() && i < vstmic::EngineClient::slots; ++i) {
            const auto& stage = session.stages[i];
            const bool reenabled = stage.enabled && !applied[i].enabled;
            if (stage.enabled && stage.kind != L"vst3") {
                bool changed = reenabled || generation != appliedGeneration;
                if (!changed) {
                    for (auto& f : vstmic::fields) {
                        if (f.kind == stage.kind && stage.params.*f.value != applied[i].params.*f.value) {
                            changed = true;
                            break;
                        }
                    }
                }
                if (changed) {
                    if (!engine.adjust(i, stage.params, generation)) continue;
                    applied[i].params = stage.params;
                }
            }
            if (generation != appliedGeneration || stage.enabled != applied[i].enabled) {
                if (!engine.setStageEnabled(i, stage.enabled, generation)) continue;
                applied[i].enabled = stage.enabled;
                if (i < rack.liveEnabled.size()) rack.liveEnabled[i] = stage.enabled;
            }
        }
        appliedGeneration = generation;
    }

    void updateSave(ULONGLONG now = GetTickCount64()) {
        if (!needsCheck) return;
        needsCheck = false;
        saveAt = 0;
        auto button = get<Button>(L"Apply");
        button.IsEnabled(false);
        button.Visibility(Visibility::Collapsed);
        saveFailed = false;
        if (isPreview() || !routingView.selected()) return;
        if (routingView.hasFeedback()) {
            notifyError(L"Feedback loop detected · select different input and output devices");
            return;
        }
        try {
            auto session = draft();
            publish(session);
            notifyError(L"");
            if (!recovering && vstmic::serializeSettings(session) == savedText) {
                if (!restartFailed) return;
                button.Content(box_value(L"Retry restart"));
                button.Visibility(Visibility::Visible);
                button.IsEnabled(true);
                return;
            }
            button.IsEnabled(true);
            if (recovering) {
                button.Content(box_value(L"Save recovery"));
                button.Visibility(Visibility::Visible);
            } else saveAt = now + 700;
        } catch (...) { notifyError(L"Check devices, feedback loops and effect values."); }
    }

    bool tickHidden(ULONGLONG now) {
        updateSave(now);
        if (saveAt) {
            saveIfDue(now);
            return true;
        }
        return false;
    }

    bool requestRestart() {
        retiring = engine.generation();
        rack.awaitingRestart = true;
        try {
            restartAudio();
            restartFailed = false;
            return true;
        } catch (...) {
            restartFailed = true;
            notifyError(L"Saved · audio could not restart, click Retry restart");
            auto retry = get<Button>(L"Apply");
            retry.Content(box_value(L"Retry restart"));
            retry.Visibility(Visibility::Visible);
            retry.IsEnabled(true);
            return false;
        }
    }

    CommitResult commitResult(const std::filesystem::path& path, bool closing = false,
                              const std::filesystem::path& dir = {}) {
        const auto& targetDir = dir.empty() ? stateDir : dir;
        saveAt = 0;
        std::vector<std::filesystem::path> written;
        vstmic::Session session;
        std::string text;
        RoutingKey next;
        try {
            session = draft();
            text = vstmic::serializeSettings(session);
            next = routingKey(session);
            if (!pendingStates.empty()) {
                for (const auto& stage : session.stages) {
                    if (stage.kind != L"vst3" || stage.id.empty()) continue;
                    auto it = pendingStates.find(stage.id);
                    if (it == pendingStates.end() || it->second.empty()) continue;
                    std::filesystem::create_directories(targetDir);
                    auto snap = targetDir / (stage.id + L".bin");
                    std::ofstream out(snap, std::ios::binary | std::ios::trunc);
                    out.write(reinterpret_cast<const char*>(it->second.data()),
                              static_cast<std::streamsize>(it->second.size()));
                    out.close();
                    if (!out) throw std::runtime_error("Cannot write plugin snapshot");
                    written.push_back(snap);
                }
            }
            // A restart retry alone must not replace the previous working backup.
            if (!restartFailed || recovering || text != savedText)
                vstmic::saveSettings(path, text);
        } catch (...) {
            std::error_code ec;
            for (const auto& p : written) std::filesystem::remove(p, ec);
            saveFailed = true;
            notifyError(L"Save failed · check settings and folder permissions");
            auto retry = get<Button>(L"Apply");
            retry.Content(box_value(L"Retry save"));
            retry.Visibility(Visibility::Visible);
            retry.IsEnabled(true);
            return CommitResult::failed;
        }
        pendingStates.clear();
        if (!pendingResets.empty()) {
            std::error_code ec;
            for (const auto& id : pendingResets)
                for (auto ext : {L".bin", L".bin.bak", L".bin.tmp"})
                    std::filesystem::remove(targetDir / (id + ext), ec);
            pendingResets.clear();
        }
        engine.setGain(Gain::input, session.inputGain);
        engine.setGain(Gain::output, session.outputGain);
        const bool needRestart = recovering || restartFailed || routing != next || !engine.active();
        // Imports can reach commit without updateSave publishing the live edits first.
        if (!closing && !needRestart) publish(session);
        recovering = usingDefaults = saveFailed = false;
        routing = std::move(next);
        applied = session.stages;
        rack.syncRows();
        savedText = std::move(text);
        if (!closing && needRestart && !requestRestart()) return CommitResult::savedRestartFailed;
        needsCheck = true;
        updateSave();
        notifyError(L"");
        return CommitResult::ok;
    }

    bool commit(const std::filesystem::path& path, bool closing = false) {
        return commitResult(path, closing) != CommitResult::failed;
    }

    void saveIfDue(ULONGLONG now) {
        if (saveAt && now >= saveAt) commit(destination);
    }

    void flushOnClose() {
        updateSave();
        if (!isPreview() && !recovering && (saveAt || saveFailed) && !commit(destination, true))
            MessageBoxW(nullptr, L"Settings could not be saved. Check folder permissions.", L"Klasp", MB_ICONWARNING);
    }

    bool exportConfig(const std::filesystem::path& file, const std::filesystem::path& dir = {}) {
        const auto& targetDir = dir.empty() ? stateDir : dir;
        try {
            rack.readRows();
            vstmic::Session snapshot;
            snapshot.inputGain = gainDb(get<Slider>(L"MicGain").Value());
            snapshot.outputGain = gainDb(get<Slider>(L"CableGain").Value());
            snapshot.stages = rack.stages;
            vstmic::exportPreset(file, snapshot, targetDir, pendingStates, pendingResets);
            notifyError(L"");
            return true;
        } catch (...) {
            notifyError(L"Could not export configuration.");
            return false;
        }
    }

    bool importConfig(const std::filesystem::path& file, const std::filesystem::path& dir = {}) {
        const auto& targetDir = dir.empty() ? stateDir : dir;
        vstmic::Preset preset;
        try { preset = vstmic::importPreset(file); }
        catch (...) {
            notifyError(L"Invalid configuration file.");
            return false;
        }
        rack.discover();
        auto resolvePlugin = [&](const std::wstring& filename, bool& found) -> std::wstring {
            for (const auto& item : rack.catalog) {
                if (item.kind == L"vst3" &&
                    !_wcsicmp(std::filesystem::path(item.path).filename().c_str(), filename.c_str())) {
                    found = true;
                    return item.path;
                }
            }
            for (const auto& existing : rack.stages) {
                std::error_code ec;
                if (existing.kind == L"vst3" && std::filesystem::exists(existing.path, ec) &&
                    !_wcsicmp(std::filesystem::path(existing.path).filename().c_str(), filename.c_str())) {
                    found = true;
                    return existing.path;
                }
            }
            found = false;
            auto base = View::envVar(L"CommonProgramFiles");
            std::filesystem::path vstDir = !base.empty()
                ? std::filesystem::path(base) / L"VST3"
                : std::filesystem::path(L"C:\\Program Files\\Common Files\\VST3");
            return (vstDir / filename).wstring();
        };

        const bool willCommit = !isPreview() && !recovering && routingView.selected() && !routingView.hasFeedback();
        std::vector<vstmic::Stage> nextStages;
        std::unordered_map<std::wstring, std::vector<unsigned char>> nextPending;
        nextStages.reserve(preset.stages.size());
        size_t missing = 0;
        for (const auto& item : preset.stages) {
            vstmic::Stage stage = item.stage;
            if (stage.kind == L"vst3") {
                bool found = false;
                stage.path = resolvePlugin(item.stage.path, found);
                if (!found) ++missing;
                stage.id = vstmic::newGuidString();
                if (!item.state.empty()) nextPending[stage.id] = item.state;
            }
            nextStages.push_back(std::move(stage));
        }

        try { rack.readRows(); } catch (...) {}
        auto prevStages = rack.stages;
        auto prevLive = rack.liveIndex;
        auto prevExpanded = rack.expanded;
        auto prevPending = pendingStates;
        auto prevIn = get<Slider>(L"MicGain").Value();
        auto prevOut = get<Slider>(L"CableGain").Value();
        auto restore = [&] {
            importing = true;
            rack.stages = std::move(prevStages);
            rack.liveIndex = std::move(prevLive);
            rack.expanded = std::move(prevExpanded);
            pendingStates = std::move(prevPending);
            get<Slider>(L"MicGain").Value(prevIn);
            get<Slider>(L"CableGain").Value(prevOut);
            rack.rebuild();
            importing = false;
            saveFailed = false;
            needsCheck = true;
            updateSave();
        };

        importing = true;
        try {
            rack.stages = std::move(nextStages);
            rack.expanded.clear();
            rack.liveIndex.assign(rack.stages.size(), vstmic::EngineClient::slots);
            pendingStates = std::move(nextPending);
            get<Slider>(L"MicGain").Value(preset.inputGain);
            get<Slider>(L"CableGain").Value(preset.outputGain);
            rack.rebuild();
        } catch (...) {
            restore();
            notifyError(L"Import failed · previous settings restored");
            return false;
        }
        importing = false;

        if (willCommit) {
            auto result = commitResult(destination, false, targetDir);
            if (result == CommitResult::failed) {
                restore();
                notifyError(L"Import failed · previous settings restored");
                return false;
            }
            if (result == CommitResult::savedRestartFailed) return true;
        }
        if (missing) {
            auto msg = L"Imported · " + std::to_wstring(missing) +
                       (missing == 1 ? L" plugin missing" : L" plugins missing");
            notifyError(msg.c_str());
        } else notifyError(L"");
        return true;
    }

    void resetPluginInstance(size_t live, const std::wstring& id,
                             const std::filesystem::path& dir = {}) {
        const auto& targetDir = dir.empty() ? stateDir : dir;
        if (isPreview() || id.empty()) return;
        if (!recovering && rack.awaitingRestart && engine.active()) {
            notifyError(L"Restart audio before resetting a plugin");
            return;
        }
        pendingStates.erase(id);
        if (recovering) {
            pendingResets.insert(id);
            needsCheck = true;
            updateSave();
            return;
        }
        engine.discardEditorState(live);
        std::error_code ec;
        for (auto ext : {L".bin", L".bin.bak", L".bin.tmp"})
            std::filesystem::remove(targetDir / (id + ext), ec);
        if (engine.active()) requestRestart();
    }

    void bind() {
        vstmic::Session s;
        try { s = vstmic::reviewSettings(vstmic::settingsPath(), recovering); }
        catch (...) { recovering = usingDefaults = true; s = vstmic::parseSettings("{}"); }
        bind(s);
    }

    void bind(const vstmic::Session& s) {
        previewMode = engine.preview();
        appliedGeneration = engine.generation();
        devicesSeen = engine.deviceRevision();
        applied = s.stages;
        rack.stages = s.stages;
        rack.expanded.clear();
        rack.syncRows();
        inputMeter.emplace(get<Grid>(L"MicMeter"), get<TextBlock>(L"MicLevel"));
        outputMeter.emplace(get<Grid>(L"CableMeter"), get<TextBlock>(L"CableLevel"));
        auto bindGain = [&](const wchar_t* name, const wchar_t* label, double saved, Gain side) {
            auto slider = get<Slider>(name);
            slider.Value(recovering ? saved : engine.gain(side, saved));
            slider.DoubleTapped([](auto const& sender, Input::DoubleTappedRoutedEventArgs const& args) {
                sender.template as<Slider>().Value(0);
                args.Handled(true);
            });
            slider.ValueChanged([this, name, label, side](auto const& sender, auto&&) {
                needsCheck = true;
                if (!recovering && !importing) engine.setGain(side, sender.template as<Slider>().Value());
                updateGainLabel(name, label);
            });
            slider.SizeChanged([this, name, label](auto&&, auto&&) {
                updateGainLabel(name, label);
            });
            updateGainLabel(name, label);
        };
        bindGain(L"MicGain", L"MicGainText", s.inputGain, Gain::input);
        bindGain(L"CableGain", L"CableGainText", s.outputGain, Gain::output);
        routingView.devices(s.input, s.output);
        rack.onResetPlugin = [this](size_t live, const std::wstring& id) {
            resetPluginInstance(live, id);
        };
        rack.rebuild();
        if (routingView.selected()) {
            try {
                routing = routingKey();
                auto baseline = draft();
                baseline.inputGain = s.inputGain;
                baseline.outputGain = s.outputGain;
                savedText = vstmic::serializeSettings(baseline);
            } catch (...) {
                routing = routingKey(s);
                needsCheck = true;
            }
        }
        routingView.watchSelections();
        get<Button>(L"Refresh").Click([this](auto&&, auto&&) {
            try {
                routingView.refresh();
            } catch (...) { notifyError(L"Could not refresh devices."); }
        });
        get<Button>(L"Add").Click([this](auto&&, auto&&) { rack.showPicker(); });
        {
            MenuFlyout chainMenu;
            MenuFlyoutItem importItem, exportItem;
            importItem.Text(L"Import config…");
            exportItem.Text(L"Export config…");
            importItem.Click([this](auto&&, auto&&) {
                auto file = pickFile(L"Klasp config (*.klasp.json;*.vstmic.json)\0*.klasp.json;*.vstmic.json\0JSON files (*.json)\0*.json\0\0");
                if (!file.empty()) importConfig(file);
            });
            exportItem.Click([this](auto&&, auto&&) {
                auto file = pickFile(L"Klasp config (*.klasp.json)\0*.klasp.json\0JSON files (*.json)\0*.json\0\0",
                                     true, L"Klasp.klasp.json", L"json");
                if (!file.empty()) exportConfig(file);
            });
            chainMenu.Items().Append(importItem);
            chainMenu.Items().Append(exportItem);
            chainMenu.Placement(Primitives::FlyoutPlacementMode::BottomEdgeAlignedRight);
            get<Button>(L"ChainMenu").Flyout(chainMenu);
        }
        get<Button>(L"Apply").Click([this](auto&&, auto&&) { commit(destination); });
        using Primitives::ToggleButton;
        get<ToggleButton>(L"Mute").Click([this](auto&&, auto&&) { engine.toggleMute(); });
        get<ToggleButton>(L"Bypass").Click([this](auto&&, auto&&) { engine.toggleBypass(); });
        showMetrics = !isPreview() && ProcessMetrics::loadPreference();
        footerTip.emplace();
        auto footerButton = get<Button>(L"FooterToggle");
        ToolTipService::SetToolTip(footerButton, *footerTip);
        footerButton.PointerEntered([this](auto&&, auto&&) { footerHovered = true; });
        footerButton.PointerExited([this](auto&&, auto&&) {
            footerHovered = false;
            updateFooter(true);
        });
        footerButton.Click([this](auto&&, auto&&) {
            toggleFooterMode();
        });
        updateFooter(true);
        refresh();
    }
    void updateGainLabel(const wchar_t* slider, const wchar_t* label) {
        wchar_t text[32]{};
        auto control = get<Slider>(slider);
        auto value = get<TextBlock>(label);
        _snwprintf_s(text, _TRUNCATE, L"%+.1f dB", gainDb(control.Value()));
        value.Text(text);
        value.Margin({0, 0, 0, 0});
        value.Measure({200, 50});
        double w = value.DesiredSize().Width;
        double fraction = (control.Value() - control.Minimum()) / (control.Maximum() - control.Minimum());
        double left = 10 + fraction * (control.ActualWidth() - 20) - w / 2;
        value.Margin({std::clamp(left, 0., std::max(0., control.ActualWidth() - w)), 0, 0, 0});
    }

    void toggleFooterMode(bool persist = true) {
        showMetrics = !showMetrics;
        if (!showMetrics) {
            metrics.reset();
            lastMetricsAt = 0;
        }
        if (persist && !isPreview()) ProcessMetrics::savePreference(showMetrics);
        updateFooter(true);
    }

    void updateFooter(bool force = false, ULONGLONG now = GetTickCount64()) {
        std::wstring text, tip;
        if (!showMetrics) {
            text = L"WASAPI   /   48 kHz   /   Stereo";
            tip = L"Klasp " VSTMIC_VERSION_WSTR L" · WASAPI shared mode · 48 kHz · Stereo\nClick to show live latency, CPU, and memory";
        } else {
            if (!force && footerHovered) return;
            const bool activeNow = engine.active();
            const bool sampleDue = force || !lastMetricsAt || now - lastMetricsAt >= 1500;
            if (!sampleDue && activeNow == lastFooterActive) return;
            lastFooterActive = activeNow;
            if (sampleDue) {
                lastMetricsAt = now;
                lastMetricsSnap = metrics.sample(now);
            }
            const auto& snap = lastMetricsSnap;
            wchar_t cpuBuf[32]{};
            if (snap.hasCpu) _snwprintf_s(cpuBuf, _TRUNCATE, L"%.1f%% CPU", snap.cpuPercent);
            else wcscpy_s(cpuBuf, L"--% CPU");
            wchar_t memBuf[32]{};
            _snwprintf_s(memBuf, _TRUNCATE, L"%.0f MB", snap.privateMiB);
            wchar_t wsBuf[32]{};
            _snwprintf_s(wsBuf, _TRUNCATE, L"%.0f MB", snap.workingSetMiB);

            if (engine.active()) {
                auto lat = engine.latencyInfo();
                unsigned builtinFrames = 0;
                for (const auto& stage : applied)
                    if (stage.enabled && stage.kind == L"limiter" && stage.params.limiterLookahead >= 0.5)
                        builtinFrames += vstmic::limiterLookaheadFrames;
                double pluginMs = (lat.pluginFrames + builtinFrames) / 48.0;
                double estMs = 30.0 + pluginMs;
                wchar_t latBuf[32]{};
                _snwprintf_s(latBuf, _TRUNCATE, L"~%.0f ms", estMs);
                text = std::wstring(latBuf) + L"   /   " + cpuBuf + L"   /   " + memBuf;
                wchar_t tipBuf[320]{};
                const wchar_t* tag = !lat.pluginCount ? (builtinFrames ? L"built-in lookahead" : L"no VST3s") :
                                     lat.allMeasured ? L"measured" : L"includes unconfirmed";
                _snwprintf_s(tipBuf, _TRUNCATE,
                           L"Klasp " VSTMIC_VERSION_WSTR L" · Estimated processing latency: ~%.1f ms (30.0 ms buffer + %.1f ms effects, %s; excludes OS/device I/O)\n"
                           L"Processes: %u (%u VST3 workers) · %s · %s private (%s working set)\n"
                           L"Click to show audio format",
                           estMs, pluginMs, tag, snap.processes, snap.workers, cpuBuf, memBuf, wsBuf);
                tip = tipBuf;
            } else {
                text = std::wstring(L"Audio off   /   ") + cpuBuf + L"   /   " + memBuf;
                wchar_t tipBuf[256]{};
                _snwprintf_s(tipBuf, _TRUNCATE,
                           L"Klasp " VSTMIC_VERSION_WSTR L" · Audio engine inactive\n"
                           L"Processes: %u (%u VST3 workers) · %s · %s private (%s working set)\n"
                           L"Click to show audio format",
                           snap.processes, snap.workers, cpuBuf, memBuf, wsBuf);
                tip = tipBuf;
            }
        }
        if (lastFooterText != text) {
            lastFooterText = text;
            get<TextBlock>(L"FooterInfo").Text(text);
        }
        if (lastFooterTip != tip) {
            lastFooterTip = tip;
            if (footerTip) footerTip->Text(tip);
        }
    }

    void refresh() {
        rack.track(true);
        if (retiring && engine.active() && engine.generation() != *retiring) {
            retiring.reset();
            rack.awaitingRestart = false;
            restartFailed = false;
            needsCheck = true;
        }
        auto revision = engine.deviceRevision();
        if (revision != devicesSeen && !get<ComboBox>(L"MicDevice").IsDropDownOpen() &&
            !get<ComboBox>(L"CableDevice").IsDropDownOpen()) {
            devicesSeen = revision;
            try { routingView.refresh(); }
            catch (...) { notifyError(L"Could not refresh devices."); }
        }
        updateSave();
        saveIfDue(GetTickCount64());
        using Primitives::ToggleButton;
        bool muted = engine.muted();
        if (!controlsSynced || muted != lastMuted) {
            lastMuted = muted;
            get<ToggleButton>(L"Mute").IsChecked(muted);
        }
        bool bypassed = engine.bypassed();
        if (!controlsSynced || bypassed != lastBypassed) {
            lastBypassed = bypassed;
            get<ToggleButton>(L"Bypass").IsChecked(bypassed);
        }
        controlsSynced = true;
        inputMeter->update(engine.inputDb(), nullptr);
        outputMeter->update(engine.outputDb(), nullptr);
        rack.refreshLevels();
        auto status = engine.status();
        if (restartFailed) status = {L"Saved · restart audio to apply", 0xf57373};
        if (saveFailed) status = {L"Changes not saved · retry", 0xf57373};
        if (saveAt) status = {L"Saving changes…", 0xf6b15c};
        if (recovering)
            status = {usingDefaults ? L"Invalid settings · review defaults before saving" :
                                      L"Review backup routing before saving", 0xf6b15c};
        if (GetTickCount64() < errorUntil && !errorText.empty())
            status = {errorText.c_str(), 0xf57373};
        if (lastColor != status.rgb) {
            auto rgb = lastColor = status.rgb;
            get<Border>(L"Indicator").Background(Media::SolidColorBrush(
                winrt::Windows::UI::Color{255, BYTE(rgb >> 16), BYTE(rgb >> 8), BYTE(rgb)}));
        }
        if (lastStatusText != status.text) {
            lastStatusText = status.text;
            auto statusEl = get<TextBlock>(L"Status");
            statusEl.Text(status.text);
            ToolTipService::SetToolTip(statusEl, box_value(hstring(status.text)));
        }
        updateFooter();
    }
};
}

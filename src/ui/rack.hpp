#pragma once
#include "ipc/winutil.hpp"
#include "view.hpp"
#include "meter.hpp"
#include <functional>
#include <optional>

namespace {
struct Rack {
    View& view;
    explicit Rack(View& owner) : view(owner) {}
    using Stage = vstmic::Stage;
    std::vector<Stage> stages, catalog;
    std::vector<size_t> liveIndex;
    std::vector<bool> liveEnabled;
    bool awaitingRestart = false;
    std::vector<bool> expanded;
    void syncRows() {
        liveIndex.clear();
        liveEnabled.clear();
        expanded.resize(stages.size(), false);
        for (size_t i = 0; i < stages.size(); ++i) {
            liveIndex.push_back(i);
            liveEnabled.push_back(stages[i].enabled);
        }
    }
    std::vector<FrameworkElement> rows;
    std::vector<StageMeter> meters;
    std::vector<std::vector<std::pair<NumberBox, const vstmic::Field*>>> controls;
    std::vector<std::vector<std::pair<CheckBox, const vstmic::Field*>>> toggles;
    static std::wstring title(Stage const& s) {
        if (auto* name = vstmic::builtinTitle(s.kind)) return name;
        return std::filesystem::path(s.path).stem().wstring();
    }

    void discover() {
        namespace fs = std::filesystem;
        catalog.clear();
        for (const auto& b : vstmic::builtinKinds) catalog.push_back({std::wstring(b.kind), {}});
        std::vector<std::pair<std::wstring, std::wstring>> found;
        for (auto var : {L"CommonProgramFiles", L"LOCALAPPDATA"}) {
            auto base = View::envVar(var);
            if (base.empty()) continue;
            auto dir = fs::path(base) / (std::wstring_view(var) == L"LOCALAPPDATA" ? L"Programs/Common/VST3" : L"VST3");
            std::error_code ec;
            fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
            for (; !ec && it != end; it.increment(ec)) {
                if (_wcsicmp(it->path().extension().c_str(), L".vst3")) continue;
                it.disable_recursion_pending();
                found.emplace_back(it->path().stem().wstring(), it->path().wstring());
            }
        }
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (auto& [stem, path] : found)
            catalog.push_back({L"vst3", std::move(path)});
    }

    void readRows() {
        for (size_t i = 0; i < rows.size(); ++i) {
            auto& stage = stages.at(i);
            stage.enabled = rows[i].FindName(L"Power").as<Primitives::ToggleButton>().IsChecked().Value();
            for (auto& [box, field] : controls[i]) {
                double v = box.Value();
                if (!std::isfinite(v)) throw hresult_invalid_argument();
                stage.params.*(field->value) = v;
            }
            for (auto& [check, field] : toggles[i]) {
                stage.params.*(field->value) = check.IsChecked().Value() ? 1.0 : 0.0;
            }
        }
    }

    void addFields(FrameworkElement row, Stage const& s) {
        auto panel = row.FindName(L"Params").as<StackPanel>();
        Grid grid{nullptr};
        int index = 0;
        for (const auto& f : vstmic::fields) {
            if (f.kind != s.kind) continue;
            int col = index++ % 3;
            if (col == 0) {
                grid = Grid();
                grid.ColumnSpacing(12);
                for (int j = 0; j < 3; ++j) grid.ColumnDefinitions().Append(ColumnDefinition());
                panel.Children().Append(grid);
            }
            if (f.toggle) {
                CheckBox check;
                check.FontFamily(Media::FontFamily(L"Bahnschrift"));
                check.Name(f.key);
                TextBlock label;
                label.FontFamily(Media::FontFamily(L"Bahnschrift"));
                label.Text(hstring(f.label));
                label.TextTrimming(TextTrimming::CharacterEllipsis);
                label.TextLineBounds(TextLineBounds::Tight);
                label.VerticalAlignment(VerticalAlignment::Center);
                ToolTipService::SetToolTip(check, box_value(hstring(f.label)));
                check.Content(label);
                check.Padding({8, 0, 0, 0});
                check.VerticalContentAlignment(VerticalAlignment::Center);
                check.IsChecked(s.params.*(f.value) >= 0.5);
                check.VerticalAlignment(VerticalAlignment::Bottom);
                check.Margin({0, 0, 0, 0});
                check.MinHeight(32);
                Grid::SetColumn(check, col);
                toggles.back().emplace_back(check, &f);
                auto changed = [this](auto&&, auto&&) { view.needsCheck = true; };
                check.Checked(changed);
                check.Unchecked(changed);
                grid.Children().Append(check);
                continue;
            }
            NumberBox box;
            box.FontFamily(Media::FontFamily(L"Bahnschrift"));
            box.Name(f.key);
            box.Header(box_value(hstring(f.label)));
            box.Minimum(f.low);
            box.Maximum(f.high);
            box.SmallChange(f.step);
            box.SpinButtonPlacementMode(NumberBoxSpinButtonPlacementMode::Hidden);
            box.Value(s.params.*(f.value));
            Grid::SetColumn(box, col);
            controls.back().emplace_back(box, &f);
            box.ValueChanged([this](auto&&, auto&&){ view.needsCheck = true; });
            grid.Children().Append(box);
        }
    }

    std::vector<MenuFlyoutItem> editors;
    std::vector<bool> editorEnabled;
    std::optional<Media::SolidColorBrush> hoverBorder, normalBorder, hoverBg, normalBg, lightOn, lightOff;
    void ensureBrushes() {
        if (hoverBorder) return;
        hoverBorder.emplace(winrt::Windows::UI::Color{255,201,112,54});
        normalBorder.emplace(winrt::Windows::UI::Color{255,52,53,56});
        hoverBg.emplace(winrt::Windows::UI::Color{255,52,42,36});
        normalBg.emplace(winrt::Windows::UI::Color{255,37,38,41});
        lightOn.emplace(winrt::Windows::UI::Color{255,255,145,72});
        lightOff.emplace(winrt::Windows::UI::Color{255,109,110,115});
    }
    Flyout picker{nullptr};
    void showPicker() {
        discover();
        picker = Flyout();
        picker.Placement(Primitives::FlyoutPlacementMode::BottomEdgeAlignedRight);
        StackPanel body;
        body.Width(310);
        body.Spacing(8);
        body.RequestedTheme(ElementTheme::Dark);
        TextBox search;
        search.PlaceholderText(L"Search plugins");
        search.FontFamily(Media::FontFamily(L"Bahnschrift"));
        search.Resources().Insert(box_value(L"TextControlBorderBrushFocused"),
                                  Media::SolidColorBrush(winrt::Windows::UI::Color{255, 255, 135, 60}));
        body.Children().Append(search);
        ScrollViewer scroll;
        scroll.MaxHeight(290);
        StackPanel results;
        scroll.Content(results);
        body.Children().Append(scroll);
        auto filter = [this, results](hstring const& query) {
            results.Children().Clear();
            Media::FontFamily font(L"Bahnschrift");
            Media::SolidColorBrush tagBrush(winrt::Windows::UI::Color{255, 149, 150, 156});
            Media::SolidColorBrush clearBrush(winrt::Windows::UI::Color{0, 0, 0, 0});
            for (size_t j = 0; j < catalog.size(); ++j) {
                auto& item = catalog[j];
                auto label = title(item);
                if (!query.empty() && FindStringOrdinal(FIND_FROMSTART, label.c_str(), -1,
                                                        query.c_str(), -1, TRUE) < 0) continue;
                Button choice;
                choice.HorizontalAlignment(HorizontalAlignment::Stretch);
                choice.HorizontalContentAlignment(HorizontalAlignment::Stretch);
                choice.Background(clearBrush);
                choice.BorderThickness({0, 0, 0, 0});
                choice.Padding({10, 6, 10, 6});
                Automation::AutomationProperties::SetName(choice, label);
                Grid rowGrid;
                ColumnDefinition nameCol;
                nameCol.Width({1, GridUnitType::Star});
                ColumnDefinition tagCol;
                tagCol.Width({0, GridUnitType::Auto});
                rowGrid.ColumnDefinitions().Append(nameCol);
                rowGrid.ColumnDefinitions().Append(tagCol);
                TextBlock nameText;
                nameText.Text(label);
                nameText.FontFamily(font);
                nameText.TextTrimming(TextTrimming::CharacterEllipsis);
                nameText.VerticalAlignment(VerticalAlignment::Center);
                rowGrid.Children().Append(nameText);
                TextBlock tagText;
                tagText.Text(item.path.empty() ? L"Built-in" : L"VST3");
                tagText.FontFamily(font);
                tagText.FontSize(12);
                tagText.Foreground(tagBrush);
                tagText.Margin({12, 0, 0, 0});
                tagText.VerticalAlignment(VerticalAlignment::Center);
                Grid::SetColumn(tagText, 1);
                rowGrid.Children().Append(tagText);
                choice.Content(rowGrid);
                if (!item.path.empty()) ToolTipService::SetToolTip(choice, box_value(hstring(item.path)));
                choice.Click([this, j](auto&&, auto&&) {
                    picker.Hide();
                    appendEffect(j);
                });
                results.Children().Append(choice);
            }
            if (!results.Children().Size()) {
                TextBlock empty;
                empty.FontFamily(font);
                empty.Foreground(tagBrush);
                empty.Text(L"No matching plugins");
                results.Children().Append(empty);
            }
        };
        filter(L"");
        search.TextChanged([filter](auto const& sender, auto&&) {
            filter(sender.template as<TextBox>().Text());
        });
        Grid footer;
        footer.ColumnSpacing(8);
        for (int c = 0; c < 2; ++c) {
            ColumnDefinition col;
            col.Width({1, GridUnitType::Star});
            footer.ColumnDefinitions().Append(col);
        }
        Button rescan;
        rescan.FontFamily(Media::FontFamily(L"Bahnschrift"));
        rescan.HorizontalAlignment(HorizontalAlignment::Stretch);
        rescan.Content(box_value(L"Rescan plugins"));
        rescan.Click([this, filter, search](auto&&, auto&&) {
            discover();
            filter(search.Text());
        });
        footer.Children().Append(rescan);
        Button browse;
        browse.FontFamily(Media::FontFamily(L"Bahnschrift"));
        browse.HorizontalAlignment(HorizontalAlignment::Stretch);
        browse.Content(box_value(L"Browse for VST3…"));
        browse.Click([this](auto&&, auto&&) {
            picker.Hide();
            appendEffect(0, true);
        });
        Grid::SetColumn(browse, 1);
        footer.Children().Append(browse);
        body.Children().Append(footer);
        picker.Content(body);
        picker.ShowAt(view.get<Button>(L"Add"));
    }

    void relocate(size_t from, size_t to) {
        if (from == to || from >= stages.size() || to > stages.size()) return;
        try {
            readRows();
            auto item = std::move(stages[from]);
            auto live = liveIndex[from];
            bool wasOpen = from < expanded.size() && expanded[from];
            stages.erase(stages.begin()+from);
            liveIndex.erase(liveIndex.begin()+from);
            if (from < expanded.size()) expanded.erase(expanded.begin()+from);
            if (to <= stages.size()) {
                stages.insert(stages.begin()+to, std::move(item));
                liveIndex.insert(liveIndex.begin()+to, live);
                expanded.insert(expanded.begin()+std::min(to, expanded.size()), wasOpen);
            }
            rebuild();
        } catch (...) { view.notifyError(L"Check the effect values."); }
    }

    static constexpr size_t none = SIZE_MAX;
    size_t dragging = none, target = none;
    float pointerY = 0;
    double grabOffset = 0;
    std::vector<Media::TranslateTransform> offsets;
    uint32_t dragPointer = 0;
    void mark(size_t index, bool on) {
        if (index >= rows.size()) return;
        ensureBrushes();
        auto panel = rows[index].as<StackPanel>();
        panel.BorderBrush(on ? *hoverBorder : *normalBorder);
        panel.Background(on ? *hoverBg : *normalBg);
    }
    void track(bool scroll) {
        if (dragging == none) return;
        auto viewport = view.get<ScrollViewer>(L"Scroller");
        if (scroll) {
            auto top = viewport.TransformToVisual(view.root).TransformPoint({0,0}).Y;
            auto delta = pointerY < top + 32 ? -24 : pointerY > top + viewport.ActualHeight() - 32 ? 24 : 0;
            if (delta) viewport.ChangeView(nullptr, viewport.VerticalOffset() + delta, nullptr, true);
        }
        // Use the unshifted layout for hit testing, so sliding a sibling into
        // the gap never changes the drop target under a stationary pointer.
        auto list = view.get<StackPanel>(L"Rows");
        double top = list.TransformToVisual(view.root).TransformPoint({0,0}).Y;
        double height = rows[dragging].ActualHeight();
        double shift = height + list.Spacing();
        double y = top;
        double original = top;
        size_t dest = dragging;
        for (size_t j = 0; j < rows.size(); ++j) {
            double h = rows[j].ActualHeight();
            if (j == dragging) original = y;
            if (j < dragging && pointerY <= y + h/2) dest = std::min(dest, j);
            if (j > dragging && pointerY >= y + h/2) dest = j;
            y += h + list.Spacing();
        }
        double bottom = std::max(top, y - list.Spacing() - height);
        offsets[dragging].Y(std::clamp(pointerY - grabOffset, top, bottom) - original);
        if (target == dest) return;
        target = dest;
        for (size_t j = 0; j < rows.size(); ++j) {
            if (j == dragging) continue;
            bool before = j >= dest && j < dragging;
            bool after = j > dragging && j <= dest;
            offsets[j].Y(before ? shift : after ? -shift : 0);
        }
    }
    void endDrag(bool drop) {
        if (dragging == none) return;
        auto from = dragging, to = target;
        dragging = target = none;
        for (auto& offset : offsets) offset.Y(0);
        Canvas::SetZIndex(rows[from], 0);
        mark(from, false);
        if (drop) relocate(from, to);
    }
    void wireGrip(Grid const& grip, size_t i) {
        using Input::PointerRoutedEventArgs;
        grip.PointerPressed([this, i](auto const& sender, PointerRoutedEventArgs const& e) {
            auto pt = e.GetCurrentPoint(view.root);
            if (dragging != none || !pt.Properties().IsLeftButtonPressed()) return;
            if (!sender.template as<Grid>().CapturePointer(e.Pointer())) return;
            dragPointer = e.Pointer().PointerId();
            pointerY = pt.Position().Y;
            grabOffset = e.GetCurrentPoint(rows[i]).Position().Y;
            dragging = i;
            Canvas::SetZIndex(rows[i], 10);
            mark(i, true);
            track(false);
            e.Handled(true);
        });
        grip.PointerMoved([this, i](auto&&, PointerRoutedEventArgs const& e) {
            if (dragging != i || dragPointer != e.Pointer().PointerId()) return;
            pointerY = e.GetCurrentPoint(view.root).Position().Y;
            track(false);
            e.Handled(true);
        });
        grip.PointerReleased([this, i](auto&&, PointerRoutedEventArgs const& e) {
            if (dragging != i || dragPointer != e.Pointer().PointerId()) return;
            pointerY = e.GetCurrentPoint(view.root).Position().Y;
            track(false);
            e.Handled(true);
            endDrag(true);
        });
        grip.PointerCaptureLost([this, i](auto&&, auto&&) { if (dragging == i) endDrag(false); });
        grip.PointerCanceled([this, i](auto&&, auto&&) { if (dragging == i) endDrag(false); });
    }

    std::function<void(size_t, const std::wstring&)> onResetPlugin;
    void resetBuiltin(size_t i) {
        if (i >= stages.size() || stages[i].kind == L"vst3") return;
        stages[i].params = {};
        for (auto& [box, field] : controls.at(i))
            box.Value(stages[i].params.*(field->value));
        for (auto& [check, field] : toggles.at(i))
            check.IsChecked(stages[i].params.*(field->value) >= 0.5);
        view.needsCheck = true;
    }
    void rebuild() {
        endDrag(false);
        ensureBrushes();
        expanded.resize(stages.size(), false);
        std::unordered_map<std::wstring, size_t> totals, seen;
        for (auto& st : stages) ++totals[title(st)];
        editors.clear();
        editorEnabled.clear();
        view.needsCheck = true;
        auto list = view.get<StackPanel>(L"Rows");
        list.Children().Clear();
        rows.clear();
        meters.clear();
        offsets.clear();
        controls.clear();
        toggles.clear();
        for (size_t i = 0; i < stages.size(); ++i) {
            auto& s = stages[i];
            auto row = Markup::XamlReader::Load(rowLayout).as<FrameworkElement>();
            rows.push_back(row);
            meters.emplace_back(row);
            offsets.emplace_back();
            row.RenderTransform(offsets.back());
            controls.emplace_back();
            toggles.emplace_back();
            auto caption = title(s);
            auto accName = totals[caption] > 1
                ? caption + L" (" + std::to_wstring(++seen[caption]) + L")"
                : caption;
            auto name = row.FindName(L"Title").as<TextBlock>();
            name.Text(caption);
            wireGrip(row.FindName(L"Grip").as<Grid>(), i);
            auto power = row.FindName(L"Power").as<Primitives::ToggleButton>();
            Automation::AutomationProperties::SetName(power, L"Enable " + accName);
            Automation::AutomationProperties::SetName(row.FindName(L"More").as<Button>(), accName + L" settings");
            auto light = row.FindName(L"Light").as<Border>();
            power.IsChecked(s.enabled);
            auto paint = [this, light, name](bool enabled) {
                light.Background(enabled ? *lightOn : *lightOff);
                name.Opacity(enabled ? 1 : .55);
            };
            paint(s.enabled);
            auto changed = [this, paint](auto const& sender, auto&&) {
                paint(sender.template as<Primitives::ToggleButton>().IsChecked().Value());
                view.needsCheck = true;
            };
            power.Checked(changed);
            power.Unchecked(changed);
            row.PointerEntered([this, i](auto&&, auto&&) { if (dragging == none) mark(i, true); });
            row.PointerExited([this, i](auto&&, auto&&) { if (dragging == none) mark(i, false); });
            ToolTipService::SetToolTip(power, box_value(L"Enable or bypass effect"));
            MenuFlyout menu;
            auto addItem = [&](const wchar_t* text) {
                MenuFlyoutItem option;
                option.Text(text);
                menu.Items().Append(option);
                return option;
            };
            auto edit = addItem(s.kind == L"vst3" ? L"Open plugin settings" : L"Adjust settings");
            editors.push_back(edit);
            editorEnabled.push_back(true);
            if (s.kind == L"vst3") {
                edit.Click([this, i](auto&&, auto&&) {
                    if (!awaitingRestart) view.engine.openEditor(liveIndex.at(i));
                });
                std::error_code ec;
                ToolTipService::SetToolTip(name, box_value(hstring(s.path)));
                if (!std::filesystem::exists(s.path, ec)) {
                    row.FindName(L"MissingBadge").as<TextBlock>().Visibility(Visibility::Visible);
                    addItem(L"Locate missing plugin…").Click([this, i](auto&&, auto&&) {
                        locate(i);
                    });
                }
            } else {
                addFields(row, s);
                auto panel = row.FindName(L"Params").as<StackPanel>();
                auto titleArea = row.FindName(L"TitleArea").as<Grid>();
                auto toggle = [this, i, panel, edit]() {
                    bool open = panel.Visibility() != Visibility::Visible;
                    if (i < expanded.size()) expanded[i] = open;
                    panel.Visibility(open ? Visibility::Visible : Visibility::Collapsed);
                    edit.Text(open ? L"Hide settings" : L"Adjust settings");
                };
                if (expanded[i]) {
                    panel.Visibility(Visibility::Visible);
                    edit.Text(L"Hide settings");
                }
                edit.Click([toggle](auto&&, auto&&) { toggle(); });
                titleArea.Tapped([toggle](auto&&, Input::TappedRoutedEventArgs const& e) {
                    toggle();
                    e.Handled(true);
                });
            }
            if (i > 0)
                addItem(L"Move up").Click([this, i](auto&&, auto&&) { relocate(i, i - 1); });
            if (i + 1 < stages.size())
                addItem(L"Move down").Click([this, i](auto&&, auto&&) { relocate(i, i + 1); });
            addItem(L"Reset to defaults").Click([this, i](auto&&, auto&&) {
                if (stages.at(i).kind == L"vst3") {
                    if (onResetPlugin) onResetPlugin(liveIndex.at(i), stages.at(i).id);
                } else resetBuiltin(i);
            });
            menu.Items().Append(MenuFlyoutSeparator());
            addItem(L"Remove").Click([this, i](auto&&, auto&&) { relocate(i, stages.size()); });
            menu.Placement(Primitives::FlyoutPlacementMode::BottomEdgeAlignedRight);
            row.FindName(L"More").as<Button>().Flyout(menu);
            list.Children().Append(row);
        }
        if (stages.empty()) {
            Border card;
            card.Background(Media::SolidColorBrush(winrt::Windows::UI::Color{255, 32, 33, 36}));
            card.BorderBrush(*normalBorder);
            card.BorderThickness({1, 1, 1, 1});
            card.CornerRadius({9, 9, 9, 9});
            card.Padding({16, 22, 16, 22});
            TextBlock hint;
            hint.FontFamily(Media::FontFamily(L"Bahnschrift"));
            hint.FontSize(14);
            hint.Foreground(Media::SolidColorBrush(winrt::Windows::UI::Color{255, 149, 150, 156}));
            hint.HorizontalAlignment(HorizontalAlignment::Center);
            hint.Text(L"Empty chain · audio passes through unchanged");
            card.Child(hint);
            list.Children().Append(card);
        }
    }
    void locate(size_t i) {
        auto path = view.pickFile(L"VST3 modules\0*.vst3\0\0");
        if (path.empty()) return;
        if (_wcsicmp(std::filesystem::path(path).filename().c_str(),
                     std::filesystem::path(stages.at(i).path).filename().c_str())) {
            view.notifyError(L"Choose the same VST3 filename to preserve plugin settings.");
            return;
        }
        try {
            readRows();
            stages[i].path = path;
            liveIndex[i] = vstmic::EngineClient::slots;
            rebuild();
        } catch (...) { view.notifyError(L"Check effect values before locating the plugin."); }
    }

    void appendEffect(size_t choice, bool browse = false) {
        try {
            if (!browse && catalog.empty()) discover();
            readRows();
            auto item = browse ? Stage{L"vst3", view.pickFile(L"VST3 modules\0*.vst3\0\0")} : catalog.at(choice);
            if (browse && item.path.empty()) return;
            if (item.kind == L"vst3") item.id = vstmic::newGuidString();
            liveIndex.push_back(vstmic::EngineClient::slots);
            stages.push_back(std::move(item));
            expanded.push_back(false);
            rebuild();
            view.notifyError(L"");
        } catch (...) { view.notifyError(L"Could not add effect. Check your settings."); }
    }

    void refreshLevels() {
        for (size_t i = 0; i < rows.size(); ++i) {
            size_t index = liveIndex.at(i);
            bool current = !awaitingRestart && index < vstmic::EngineClient::slots && index < liveEnabled.size();
            auto slot = view.engine.level(current ? index : vstmic::EngineClient::slots);
            const wchar_t* reason = !current ? L"Pending" : !liveEnabled[index] ? L"Off" :
                !view.engine.active() ? (view.engine.starting() && stages[i].kind == L"vst3" ? L"Loading" : nullptr) :
                view.engine.bypassed() ? L"Bypassed" :
                slot.loading ? L"Loading" : slot.fault ? L"Fault" : nullptr;
            meters[i].update(slot.db, reason);
            if (stages[i].kind == L"vst3" && editorEnabled[i] != slot.editor) {
                editorEnabled[i] = slot.editor;
                editors.at(i).IsEnabled(slot.editor);
            }
        }
    }
};
}

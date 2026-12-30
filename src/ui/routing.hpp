#pragma once
#include "view.hpp"

namespace {
struct Routing {
    View& view;
    ComPtr<IMMDeviceEnumerator> enumerator;
    std::vector<Endpoint> inputs, outputs;
    explicit Routing(View& owner) : view(owner) {}
    static void populate(ComboBox box, std::vector<Endpoint>& devices, const std::wstring& chosen) {
        box.Items().Clear();
        int selected = -1;
        int nameMatch = -1;
        int nameMatches = 0;
        for (size_t i = 0; i < devices.size(); ++i) {
            auto& e = devices[i];
            if (!chosen.empty()) {
                if (e.id == chosen) selected = int(i);
                else if (e.name == chosen) { nameMatch = int(i); ++nameMatches; }
            }
            box.Items().Append(box_value(hstring(e.name)));
        }
        if (selected < 0 && !chosen.empty()) {
            if (nameMatches == 1) selected = nameMatch;
            else if (nameMatches == 0) {
                selected = int(devices.size());
                devices.push_back({L"Unavailable", chosen, {}});
                box.Items().Append(box_value(L"Unavailable · reconnect or select a device"));
            }
        }
        box.SelectedIndex(selected);
    }

    void devices(std::wstring source, std::wstring destination) {
        if (!enumerator)
            check_hresult(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)));
        auto in = endpoints(enumerator.Get(), eCapture);
        auto out = endpoints(enumerator.Get(), eRender);
        inputs = std::move(in);
        outputs = std::move(out);
        populate(view.get<ComboBox>(L"MicDevice"), inputs, source);
        populate(view.get<ComboBox>(L"CableDevice"), outputs, destination);
    }

    bool selected() {
        return view.get<ComboBox>(L"MicDevice").SelectedIndex() >= 0 &&
               view.get<ComboBox>(L"CableDevice").SelectedIndex() >= 0;
    }

    bool refreshing = false;
    void watchSelections() {
        for (auto key : {L"MicDevice", L"CableDevice"})
            view.get<ComboBox>(key).SelectionChanged([this](auto&&, auto&&) {
                if (!refreshing) view.needsCheck = true;
            });
    }

    void refresh() {
        auto mic = view.get<ComboBox>(L"MicDevice").SelectedIndex();
        auto out = view.get<ComboBox>(L"CableDevice").SelectedIndex();
        // Rebuilding the list raises SelectionChanged even when the IDs stay the same.
        refreshing = true;
        try {
            devices(mic < 0 ? L"" : inputs.at(mic).id, out < 0 ? L"" : outputs.at(out).id);
        } catch (...) { refreshing = false; throw; }
        refreshing = false;
    }

    bool hasFeedback() const {
        auto mic = view.get<ComboBox>(L"MicDevice").SelectedIndex();
        auto out = view.get<ComboBox>(L"CableDevice").SelectedIndex();
        return mic >= 0 && out >= 0 && feedback(inputs.at(mic).name, outputs.at(out).name);
    }

    void read(vstmic::Session& s) {
        if (!selected()) throw hresult_invalid_argument();
        auto& in = inputs.at(view.get<ComboBox>(L"MicDevice").SelectedIndex());
        auto& out = outputs.at(view.get<ComboBox>(L"CableDevice").SelectedIndex());
        if (feedback(in.name, out.name)) throw hresult_invalid_argument();
        s.input = in.id;
        s.output = out.id;
        s.inputGain = view.get<Slider>(L"MicGain").Value();
        s.outputGain = view.get<Slider>(L"CableGain").Value();
    }
};
}

#pragma once
#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <windowsx.h>
#include <microsoft.ui.xaml.window.h>
#include "platform/windows/devices.hpp"
#undef GetCurrentTime

#include <algorithm>
#include <cmath>
#include <winrt/Windows.Foundation.Collections.h>
#include "config/settings.hpp"
#include "ipc/client.hpp"
#include <fstream>
#include "layout.hpp"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Interop.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Windows.UI.h>
#include <winrt/Microsoft.UI.Xaml.Markup.h>
#include <winrt/Microsoft.UI.Xaml.XamlTypeInfo.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>

using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
namespace {
struct View {
    FrameworkElement root{nullptr};
    HWND hwnd{};
    vstmic::EngineClient engine;
    bool needsCheck = true;
    template<class T> T get(const wchar_t* id) { return root.FindName(id).as<T>(); }

    static std::wstring envVar(const wchar_t* name) {
        DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
        if (!needed) return {};
        std::wstring value(needed, L'\0');
        DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
        if (!written || written >= needed) return {};
        value.resize(written);
        return value;
    }

    std::wstring pickFile(const wchar_t* filter, bool save = false,
                          const wchar_t* initialName = L"", const wchar_t* defExt = nullptr) const {
        std::vector<wchar_t> file(32768, L'\0');
        if (initialName && *initialName) wcsncpy_s(file.data(), file.size(), initialName, _TRUNCATE);
        OPENFILENAMEW dialog{sizeof(OPENFILENAMEW)};
        dialog.hwndOwner = hwnd ? hwnd : GetActiveWindow();
        dialog.lpstrFile = file.data();
        dialog.nMaxFile = DWORD(file.size());
        dialog.lpstrFilter = filter;
        dialog.lpstrDefExt = defExt;
        dialog.Flags = (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST) | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST;
        BOOL ok = save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog);
        return ok ? std::wstring(file.data()) : std::wstring{};
    }

    std::wstring errorText;
    ULONGLONG errorUntil = 0;
    DWORD lastColor = 0;
    void notifyError(const wchar_t* message) {
        errorText = message;
        errorUntil = GetTickCount64() + 4500;
    }
};
}

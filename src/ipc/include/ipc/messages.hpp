#pragma once
#include <windows.h>

namespace vstmic::ipc {
inline constexpr wchar_t trayWindowClass[] = L"Klasp.Tray.1";
inline constexpr wchar_t settingsWindowProp[] = L"Klasp.Settings";
inline constexpr UINT restartAudioMessage = WM_APP + 4;
inline constexpr UINT openEditorMessage = WM_APP + 37;
inline constexpr UINT discardEditorStateMessage = WM_APP + 38;
}

#include "platform/windows/devices.hpp"
#include "ipc/control.hpp"
#include "ipc/messages.hpp"
#include "ipc/winutil.hpp"
#include <algorithm>
#include <cmath>
#include <winrt/base.h>
#include "config/settings.hpp"
#include "tray/alerts.hpp"
#include "tray/icon.hpp"
#include "tray/diagnostics.hpp"
#include "tray/menu.hpp"
#include "tray/retry.hpp"
#include "tray/relaunch.hpp"
#include "tray/shell.hpp"
#include "vstmic/version.h"
#include <shellapi.h>
#include <wrl/implements.h>
#include <filesystem>
#include <memory>

namespace {
using namespace vstmic;
constexpr UINT trayEvent = WM_APP + 1, devicesChanged = WM_APP + 2, showMenu = WM_APP + 3;
enum Command { mute = 1, bypass, restart, quit, settings, startup, copyReport, refreshDevices };

const UINT explorerStarted = RegisterWindowMessageW(L"TaskbarCreated");

class Notifications final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IMMNotificationClient> {
    HWND window;
    HRESULT notify() { PostMessageW(window, devicesChanged, 0, 0); return S_OK; }
public:
    explicit Notifications(HWND target) : window(target) {}
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return notify(); }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return notify(); }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return notify(); }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};

class Tray {
    HWND window;
    bool testing;
    bool preview;
    bool replacing;
    ULONGLONG started = GetTickCount64();
    std::wstring name = L"Local\\Klasp.Control." + std::to_wstring(GetCurrentProcessId());
    Control control{name.c_str(), true};
    State& state = *control.state;
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<Notifications> listener;
    NOTIFYICONDATAW icon{};
    std::wstring status, previousReport;
    unsigned launches = 0;
    HANDLE child = nullptr;
    std::unique_ptr<Handle> ui;
    DWORD uiId = 0;
    ULONGLONG uiStarted = 0;
    bool checkingUI = false;

    bool showExistingUI() {
        HWND hwnd = nullptr;
        struct Search { DWORD pid; HWND& result; } search{uiId, hwnd};
        EnumWindows([](HWND candidate, LPARAM context) -> BOOL {
            auto& target = *reinterpret_cast<Search*>(context);
            DWORD owner = 0;
            GetWindowThreadProcessId(candidate, &owner);
            if (owner != target.pid || !GetPropW(candidate, ipc::settingsWindowProp)) return TRUE;
            target.result = candidate;
            return FALSE;
        }, reinterpret_cast<LPARAM>(&search));
        if (!hwnd) return false;
        DWORD_PTR reply{};
        if (!SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT,
                                 250, &reply)) return false;
        if (!IsWindowVisible(hwnd)) ShowWindowAsync(hwnd, SW_SHOW);
        if (IsIconic(hwnd)) ShowWindowAsync(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        return true;
    }

    void openSettings() {
        if (testing && !preview) return;
        if (checkingUI) return;
        if (ui && WaitForSingleObject(ui->value, 0) == WAIT_TIMEOUT) {
            if (showExistingUI()) return;
            // Recheck asynchronously so slow startup or a busy message pump
            // cannot immediately trigger a destructive recovery prompt.
            checkingUI = true;
            auto elapsed = GetTickCount64() - uiStarted;
            if (!SetTimer(window, 3, elapsed < 8000 ? UINT(10000 - elapsed) : 2000, nullptr))
                checkingUI = false;
            return;
        }
        auto exe = executableDir() / L"Klasp.UI.exe";
        auto command = L"\"" + exe.wstring() + L"\" " + name;
        STARTUPINFOW startup{sizeof(STARTUPINFOW)};
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                            nullptr, nullptr, &startup, &pi)) {
            MessageBoxW(nullptr, L"Could not open Klasp.UI.exe.", L"Klasp", MB_ICONERROR);
            return;
        }
        CloseHandle(pi.hThread);
        uiId = pi.dwProcessId;
        uiStarted = GetTickCount64();
        ui = std::make_unique<Handle>(pi.hProcess);
    }
    void recheckUI() {
        KillTimer(window, 3);
        if (!checkingUI || !ui) return;
        if (WaitForSingleObject(ui->value, 0) == WAIT_TIMEOUT && !showExistingUI()) {
            int answer = MessageBoxW(nullptr,
                L"Settings is not responding. Reopen it? Unsaved edits will be lost. Audio will keep running.",
                L"Klasp", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
            if (answer != IDYES || showExistingUI()) {
                checkingUI = false;
                return;
            }
            // Only the handle returned by our UI launch can be terminated.
            if (WaitForSingleObject(ui->value, 0) == WAIT_TIMEOUT &&
                (!TerminateProcess(ui->value, 1) || WaitForSingleObject(ui->value, 500) != WAIT_OBJECT_0)) {
                checkingUI = false;
                return;
            }
        }
        checkingUI = false;
        if (WaitForSingleObject(ui->value, 0) == WAIT_OBJECT_0) openSettings();
    }

    std::unique_ptr<Handle> job;
    Progress progress{};
    unsigned reconcileTicks = 0;
    LONG heartbeat = 0;
    unsigned idleTicks = 0;
    unsigned testTicks = 0;
    EngineRetry recovery;
    DeviceAlert deviceAlert;
    bool paused = false;
    bool connected = false;
    DWORD lastIconColor = 0;
    bool hasIconColor = false;

    void display(const std::wstring& text, DWORD color, bool add = false) {
        if (!add && status == text) return;
        status = text;
        if (add || !hasIconColor || lastIconColor != color) {
            if (auto next = chainIcon(color)) {
                if (icon.hIcon) DestroyIcon(icon.hIcon);
                icon.hIcon = next;
            }
            lastIconColor = color;
            hasIconColor = true;
        }
        wcsncpy_s(icon.szTip, (L"Klasp  |  " + text).c_str(), _TRUNCATE);
        if (!Shell_NotifyIconW(add ? NIM_ADD : NIM_MODIFY, &icon) && !add)
            Shell_NotifyIconW(NIM_ADD, &icon);
    }

    void update() {
        auto current = audioStatus(state);
        display(current.text, current.rgb);
    }

    void phase(Phase next, bool add = false) {
        state.phase = next;
        auto current = audioStatus(state);
        display(current.text, current.rgb, add);
        if (!testing && !preview) {
            if (auto alert = deviceAlert.update(next))
                showNotification(icon, L"Klasp", alert, NIIF_WARNING);
        }
    }

    void launch() {
        testTicks = 0;
        if (state.phase != Phase::restarting) phase(Phase::loading);
        auto exe = executableDir() / L"Klasp.Engine.exe";
        auto command = L"\"" + exe.wstring() + L"\" --managed saved " + name;
        job = std::make_unique<Handle>(CreateJobObjectW(nullptr, nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job->value, JobObjectExtendedLimitInformation, &limits, sizeof limits))
            throw E_FAIL;
        auto finished = state.captured ? Diagnostics(state).text() : std::wstring{};
        PROCESS_INFORMATION pi{};
        STARTUPINFOW startup{sizeof(STARTUPINFOW)};
        if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW |
                            CREATE_SUSPENDED, nullptr, nullptr, &startup, &pi)) throw E_FAIL;
        Handle thread(pi.hThread);
        auto abortLaunch = [&] {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hProcess);
            throw E_FAIL;
        };
        if (!AssignProcessToJobObject(job->value, pi.hProcess)) abortLaunch();
        if (!finished.empty()) previousReport.swap(finished);
        state.active = 0;
        state.engineGeneration.increment();
        state.resetDiagnostics();
        heartbeat = 0;
        state.stateWarning = 0;
        state.heartbeat = 0;
        progress = {};
        state.stop = 0;
        state.test = testing;
        state.inputDb = -96;
        state.outputDb = -96;
        idleTicks = 0;
        if (ResumeThread(thread.value) == DWORD(-1)) abortLaunch();
        child = pi.hProcess;
        ++launches;
        update();
    }

    void stop() {
        if (!child) return;
        state.stop = 1;
        if (WaitForSingleObject(child, 1200) != WAIT_OBJECT_0) {
            job.reset();
            WaitForSingleObject(child, 1000);
        }
        CloseHandle(child);
        job.reset();
        child = nullptr;
        state.active = 0;
    }

    void retry() {
        phase(Phase::restarting);
        stop();
        recovery.schedule(GetTickCount64());
    }

    void refresh() {
        KillTimer(window, 2);
        if (preview) { phase(Phase::preview); return; }
        Session selected;
        try { selected = loadSettings(); }
        catch (...) { stop(); recovery.reset(); paused = true; phase(Phase::invalidSettings); return; }
        if (selected.input.empty() || selected.output.empty()) {
            stop();
            recovery.reset();
            connected = false;
            phase(Phase::setup);
            if (testing) PostQuitMessage(2);
            return;
        }
        auto find = [&](EDataFlow flow, const std::wstring& expected) {
            auto list = endpoints(devices.Get(), flow, expected);
            return endpointIndex(list, expected, flow == eRender);
        };
        int input, output;
        try {
            input = find(eCapture, selected.input);
            output = find(eRender, selected.output);
        } catch (HRESULT) {
            // Device churn can invalidate a collection while it is being read.
            // Keep a working engine alive until we have a definitive result.
            if (!child) {
                phase(Phase::deviceError);
                if (recovery.due(GetTickCount64())) recovery.schedule(GetTickCount64());
            }
            SetTimer(window, 2, 2000, nullptr);
            return;
        }
        if (input < 0 || output < 0) {
            stop();
            recovery.reset();
            connected = false;
            if (input == chooseEndpoint || output == chooseEndpoint) phase(Phase::setup);
            else phase(input >= 0 ? Phase::disconnectedOutput :
                       output >= 0 ? Phase::disconnectedInput : Phase::disconnectedBoth);
            return;
        }
        if (!connected) { recovery.reset(); paused = false; }
        connected = true;
        if (child || paused) return;
        if (recovery.pending() && !recovery.due(GetTickCount64())) return;
        recovery.attempted();
        try { launch(); }
        catch (HRESULT) { retry(); }
        catch (const std::exception&) { retry(); }
    }

    void tick() {
        if (preview) {
            if (GetTickCount64() - started > 30000 || (ui && WaitForSingleObject(ui->value, 0) != WAIT_TIMEOUT))
                PostQuitMessage(0);
            return;
        }
        if (testing && GetTickCount64() - started > 75000) { PostQuitMessage(1); return; }
        if (!child) {
            if (recovery.pending()) {
                if (recovery.due(GetTickCount64())) refresh();
                return;
            }
            if (!paused && !connected && ++reconcileTicks >= 30) {
                reconcileTicks = 0;
                refresh();
            }
            return;
        }
        DWORD code;
        if (WaitForSingleObject(child, 0) == WAIT_OBJECT_0 && GetExitCodeProcess(child, &code)) {
            if (code == 3 && replacing && GetTickCount64() - started < 10000) {
                // The old engine job may still be releasing the device mutex.
                retry();
            } else if (code == 3 || code == 4) {
                stop();
                paused = true;
                phase(code == 3 ? Phase::duplicate : Phase::invalidSettings);
            } else retry();
            if (testing) PostQuitMessage(2);
            return;
        }
        if (heartbeat == state.heartbeat) {
            recovery.interrupted();
            if (state.active && idleTicks >= 1) phase(Phase::stalled);
            if (++idleTicks > (state.active ? 5u : 70u)) retry();
            return;
        }
        replacing = false;
        auto health = progress.sample(state);
        if (progress.silentTicks >= 3) {
            retry();
            return;
        }
        state.phase = testing && health == Phase::streaming ? Phase::test : health;
        heartbeat = state.heartbeat;
        idleTicks = 0;
        if (progress.silentTicks) recovery.interrupted();
        else recovery.progress(GetTickCount64());
        if (testing && health == Phase::streaming) {
            // The test flag forces silence independently of both user controls.
            // Step once per healthy 1 s tick so low-latency render periods cannot skip phases.
            if (++testTicks > 5) PostQuitMessage(state.faults ? 3 : 0);
            else {
                state.mute = testTicks < 2;
                state.bypass = testTicks >= 1 && testTicks < 3;
            }
        }
        update();
    }

    TrayMenu* activeMenu = nullptr;

    void menu() {
        POINT pt{};
        GetCursorPos(&pt);
        SetWindowPos(window, nullptr, pt.x, pt.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        TrayMenu styled(GetDpiForWindow(window));
        auto popup = styled.createPopup();
        if (!popup) return;
        auto current = audioStatus(state);
        Diagnostics snapshot(state);
        auto report = L"Klasp " VSTMIC_VERSION_WSTR L"  |  " + std::wstring(current.text) +
                      L"\r\nEngine launches    " + std::to_wstring(launches) +
                      L"\r\nLatest engine\r\n" + snapshot.text();
        if (!previousReport.empty()) report += L"\r\nPrevious engine with audio\r\n" + previousReport;

        styled.addHeader(popup, L"Klasp", VSTMIC_VERSION_WSTR, current.text, current.rgb);
        styled.addAction(popup, settings, L"&Open Klasp", false, true, true, L'\uE8A7', 0, true);
        SetMenuDefaultItem(popup, settings, FALSE);
        styled.addSeparator(popup);
        styled.addAction(popup, mute, L"&Mute microphone", state.mute != 0, false, true, L'\uE720', L'\uF781');
        styled.addAction(popup, bypass, L"&Bypass all effects", state.bypass != 0, false, true, L'\uE739', L'\uE73E');
        styled.addSeparator(popup);
        styled.addAction(popup, refreshDevices, L"Refresh devices", false, false, true, L'\uE72C');
        styled.addAction(popup, restart, L"&Restart audio", false, false, true, L'\uE777');
        if (auto diagnostics = styled.addSubmenu(popup, L"&Diagnostics", L'\uE9D9')) {
            styled.addAction(diagnostics, copyReport, L"&Copy report", false, false, true, L'\uE8C8');
            styled.addSeparator(diagnostics);
            for (auto& line : snapshot.metrics) styled.addInfo(diagnostics, line);
            for (auto& plugin : snapshot.plugins) {
                if (auto detail = styled.addSubmenu(diagnostics, plugin.front()))
                    for (size_t i = 1; i < plugin.size(); ++i)
                        styled.addInfo(detail, plugin[i]);
            }
        }
        styled.addSeparator(popup);
        auto command = startupCommand();
        std::wstring registered;
        auto result = readStartup(registered);
        bool enabled = result == ERROR_SUCCESS && !_wcsicmp(registered.c_str(), command.c_str());
        bool moved = !enabled && registered.starts_with(L'"') &&
                     registered.ends_with(L"\\Klasp.exe\" --background") &&
                     registered.find(L'"', 1) == registered.size() - std::wstring_view(L"\" --background").size();
        bool available = !command.empty() && (enabled || moved || result == ERROR_FILE_NOT_FOUND);
        styled.addAction(popup, startup,
                         moved ? L"Update startup path" : L"Run at sign-&in",
                         enabled, false, available, L'\uE739', L'\uE73E');
        styled.addSeparator(popup);
        styled.addAction(popup, quit, L"&Quit", false, false, true, L'\uE7E8');

        struct MenuGuard {
            TrayMenu*& slot;
            explicit MenuGuard(TrayMenu*& s, TrayMenu* m) : slot(s) { slot = m; }
            ~MenuGuard() { slot = nullptr; }
        } guard(activeMenu, &styled);
        SetForegroundWindow(window);
        int action = TrackPopupMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, window, nullptr);
        DestroyMenu(popup);
        PostMessageW(window, WM_NULL, 0, 0);
        if (action == copyReport && !copyText(window, report)) MessageBeep(MB_ICONWARNING);
        if (action == refreshDevices && !preview) {
            state.devicesChanged.increment();
            recovery.reset();
            refresh();
        }
        if (action == settings) openSettings();
        if (action == quit) PostQuitMessage(0);
        if (action == mute) state.mute.toggle();
        if (action == bypass) state.bypass.toggle();
        if (action == startup && available) {
            std::wstring existing;
            auto check = readStartup(existing);
            if (check == result && existing == registered) {
                check = enabled ? RegDeleteKeyValueW(HKEY_CURRENT_USER, runKey, L"Klasp")
                                : RegSetKeyValueW(HKEY_CURRENT_USER, runKey, L"Klasp", REG_SZ,
                                                  command.c_str(), DWORD((command.size() + 1) * sizeof(wchar_t)));
            } else check = ERROR_RETRY;
            if (check != ERROR_SUCCESS)
                showNotification(icon, L"Klasp", L"Could not change sign-in registration. Check Windows startup settings.", NIIF_WARNING);
        }
        if (action == restart) {
            if (preview) return;
            phase(Phase::restarting);
            stop();
            recovery.reset();
            paused = false;
            refresh();
        }
        if (child) update();
    }

public:
    Tray(HWND target, bool test, bool previewOnly, bool takeover)
        : window(target), testing(test), preview(previewOnly), replacing(takeover) {
        state.mute = takeover;
        check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices)));
        try {
            auto initial = loadSettings();
            state.inputGain = LONG(std::lround(initial.inputGain * 10));
            state.outputGain = LONG(std::lround(initial.outputGain * 10));
        } catch (...) { /* refresh reports invalid settings */ }
        listener = Microsoft::WRL::Make<Notifications>(window);
        check(devices->RegisterEndpointNotificationCallback(listener.Get()));
        enableDarkMenus();
        icon.cbSize = sizeof(icon);
        icon.hWnd = window;
        icon.uID = 1;
        icon.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
        icon.uCallbackMessage = trayEvent;
        phase(preview ? Phase::preview : Phase::starting, true);
        SetTimer(window, 1, 1000, nullptr);
        PostMessageW(window, devicesChanged, 0, 0);
    }

    ~Tray() {
        devices->UnregisterEndpointNotificationCallback(listener.Get());
        Shell_NotifyIconW(NIM_DELETE, &icon);
        if (icon.hIcon) DestroyIcon(icon.hIcon);
        stop();
    }

    LRESULT handle(UINT msg, WPARAM w, LPARAM l) {
        if (msg == explorerStarted) {
            if (!Shell_NotifyIconW(NIM_ADD, &icon))
                Shell_NotifyIconW(NIM_MODIFY, &icon);
        }
        else if (msg == WM_MENUCHAR && activeMenu)
            return activeMenu->menuChar(reinterpret_cast<HMENU>(l), LOWORD(w));
        else if (msg == WM_MEASUREITEM && w == 0 && activeMenu) {
            activeMenu->measure(reinterpret_cast<MEASUREITEMSTRUCT*>(l));
            return TRUE;
        }
        else if (msg == WM_DRAWITEM && w == 0 && activeMenu) {
            activeMenu->draw(reinterpret_cast<DRAWITEMSTRUCT*>(l));
            return TRUE;
        }
        else if (msg == WM_POWERBROADCAST && w == PBT_APMRESUMEAUTOMATIC) {
            if (preview) return TRUE;
            stop();
            paused = false;
            recovery.reset();
            phase(Phase::restarting);
            SetTimer(window, 2, 500, nullptr);
            return TRUE;
        }
        else if (msg == devicesChanged) SetTimer(window, 2, 300, nullptr);
        else if (msg == WM_TIMER && w == 3) recheckUI();
        else if (msg == WM_TIMER && w == 2) { state.devicesChanged.increment(); refresh(); }
        else if (msg == WM_TIMER && w == 1) tick();
        else if (msg == WM_CLOSE || (msg == WM_ENDSESSION && w)) PostQuitMessage(0);
        else if (msg == showMenu || (msg == trayEvent && (l == WM_LBUTTONUP || l == NIN_BALLOONUSERCLICK))) openSettings();
        else if (msg == trayEvent && l == WM_RBUTTONUP) menu();
        else if (msg == ipc::restartAudioMessage) {
            if (preview) return 0;
            phase(Phase::restarting);
            stop();
            recovery.reset();
            paused = false;
            refresh();
        }
        else return DefWindowProcW(window, msg, w, l);
        return 0;
    }
};

LRESULT CALLBACK dispatch(HWND window, UINT msg, WPARAM w, LPARAM l) {
    auto tray = reinterpret_cast<Tray*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!tray) return DefWindowProcW(window, msg, w, l);
    try { return tray->handle(msg, w, l); }
    catch (...) { PostQuitMessage(5); return 0; }
}

int run(HINSTANCE instance, bool testing, bool preview, bool background) {
    bool takeover = false;
    Handle mutex(CreateMutexW(nullptr, FALSE, L"Local\\Klasp.Tray"));
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        auto existing = FindWindowW(ipc::trayWindowClass, nullptr);
        if (testing) return 6;
        if (background) return 0;
        auto result = reopenSupervisor(existing, showMenu, [] {
            return MessageBoxW(nullptr,
                L"Klasp is not responding. Restart it? Audio will stop briefly and unsaved edits "
                L"will be lost. The microphone will restart muted.",
                L"Klasp recovery", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) == IDYES;
        });
        if (result == Relaunch::forwarded || result == Relaunch::declined) return 0;
        if (result != Relaunch::replace) throw E_FAIL;
        takeover = true;
    }
    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpszClassName = ipc::trayWindowClass;
    cls.lpfnWndProc = dispatch;
    if (!RegisterClassW(&cls)) throw E_FAIL;
    auto window = CreateWindowExW(0, ipc::trayWindowClass, L"Klasp", 0, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!window) throw E_FAIL;
    MSG msg{};
    {
        Tray tray(window, testing, preview, takeover);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&tray));
        if (!background && (!testing || preview)) PostMessageW(window, showMenu, 0, 0);
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    }
    DestroyWindow(window);
    return int(msg.wParam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (std::wstring_view(command) == L"--version" || std::wstring_view(command) == L"-v") {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            constexpr char line[] = "Klasp " VSTMIC_VERSION_STR "\r\n";
            DWORD written = 0;
            WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, sizeof(line) - 1, &written, nullptr);
            FreeConsole();
        } else {
            MessageBoxW(nullptr, L"Klasp " VSTMIC_VERSION_WSTR, L"Klasp", MB_ICONINFORMATION);
        }
        return 0;
    }
    bool preview = std::wstring_view(command) == L"--preview";
    bool testing = preview || std::wstring_view(command) == L"--test";
    bool background = std::wstring_view(command) == L"--background";
    if (!testing && !background && *command) return 7;
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return 8;
    int status = 5;
    try { status = run(instance, testing, preview, background); } catch (...) {}
    if (!testing && status) MessageBoxW(nullptr, L"Klasp could not start audio. Check the engine files and restart.",
                                       L"Klasp", MB_ICONERROR);
    RoUninitialize();
    return status;
}

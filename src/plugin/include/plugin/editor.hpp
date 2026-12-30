#pragma once
#include "ipc/messages.hpp"
#include "ipc/handle.hpp"
#include "ipc/shared_word.hpp"
#include "plugin/snapshot.hpp"
#include <atomic>
#include <mutex>
#include <vector>
#include "pluginterfaces/gui/iplugview.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"

namespace vstmic {
using namespace Steinberg;
using namespace Steinberg::Vst;

// Coalescing parameter transfer: controller updates in place without dropping
// final values under heavy bursts; audio thread pops up to preallocated limit
// with try_to_lock and zero heap allocations.
class ParamTransfer {
    struct Entry { ParamID id; ParamValue value; };
    std::mutex mutex;
    std::vector<Entry> pending;
    unsigned submittedRev = 0;
public:
    void add(ParamID id, ParamValue value) {
        std::lock_guard lock(mutex);
        for (auto& e : pending) {
            if (e.id == id) { e.value = value; return; }
        }
        pending.push_back({id, value});
    }
    bool transferTo(ParameterChanges& dest, size_t limit, unsigned& outRev, unsigned submitted) {
        std::unique_lock lock(mutex, std::try_to_lock);
        if (!lock.owns_lock()) return false;
        size_t count = 0;
        while (!pending.empty() && count < limit) {
            auto e = pending.back();
            pending.pop_back();
            int32 idx = 0;
            if (auto* q = dest.addParameterData(e.id, idx))
                q->addPoint(0, e.value, idx);
            ++count;
        }
        if (pending.empty()) {
            outRev = submitted;
            return true;
        }
        return false;
    }
};

// Controller and view stay on the worker's STA. Only the parameter queue
// crosses into the processor thread.
class Editor final : public U::Implements<U::Directly<IComponentHandler, IPlugFrame>> {
    Snapshot& snapshot;
    Counter* busy;
    Counter* activity;
    bool edited = false;
    bool restoring = false;
    std::atomic<bool> latencyChanged{false};
    std::atomic<unsigned> submitted{0}, applied{0};
    std::atomic<ULONGLONG> lastPacketAt{0};
    IEditController* controller;
    IPtr<IPlugView> view;
    HWND hwnd{};
    static constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;

    void saveWhenApplied() {
        KillTimer(hwnd, 1);
        if (submitted.load() == applied.load()) {
            snapshot.save();
            return;
        }
        // During active streaming, the next audio packet delivers the edit.
        // Only request a standby silent flush once packets have been idle.
        if (GetTickCount64() - lastPacketAt.load(std::memory_order_relaxed) >= 50)
            SetEvent(flush.value);
        SetTimer(hwnd, 1, 50, nullptr);
    }
    static LRESULT CALLBACK dispatch(HWND window, UINT msg, WPARAM w, LPARAM l) {
        auto self = reinterpret_cast<Editor*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self && msg == ipc::openEditorMessage) {
            self->open();
            self->edited = true;
            return 0;
        }
        if (self && msg == ipc::discardEditorStateMessage) {
            KillTimer(window, 1);
            self->edited = false;
            self->snapshot.discard();
            ShowWindow(window, SW_HIDE);
            self->detach();
            return 0;
        }
        if (self && msg == WM_TIMER && w == 1) {
            self->saveWhenApplied();
            return 0;
        }
        if (self && msg == WM_CLOSE) {
            ShowWindow(window, SW_HIDE);
            self->saveWhenApplied();
            self->detach();
            return 0;
        }
        return DefWindowProcW(window, msg, w, l);
    }
    void size(const ViewRect& r) {
        RECT rect{0,0,r.right-r.left,r.bottom-r.top};
        AdjustWindowRect(&rect, style, FALSE);
        SetWindowPos(hwnd, nullptr, 0, 0, rect.right-rect.left, rect.bottom-rect.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    struct BusyGuard {
        Counter* flag;
        Counter* counter;
        BusyGuard(Counter* f, Counter* c) : flag(f), counter(c) {
            if (counter) counter->increment();
            if (flag) *flag = 1;
        }
        ~BusyGuard() {
            if (flag) *flag = 0;
            if (counter) counter->increment();
        }
    };
    void detach() {
        if (!view) return;
        BusyGuard guard(busy, activity);
        view->removed();
        view->setFrame(nullptr);
        view = nullptr;
    }
    bool attachView() {
        BusyGuard guard(busy, activity);
        view = owned(controller->createView(ViewType::kEditor));
        if (view) {
            ViewRect r{};
            view->setFrame(this);
            if (view->getSize(&r) == kResultOk) size(r);
            if (view->attached(hwnd, kPlatformTypeHWND) != kResultOk) {
                view->setFrame(nullptr);
                view = nullptr;
            } else if (view->getSize(&r) == kResultOk) size(r);
        }
        return view != nullptr;
    }
    void open() {
        if (!view && !attachView()) {
            MessageBoxW(hwnd, L"This plugin has no compatible Windows editor.", L"Klasp", MB_ICONINFORMATION);
            return;
        }
        ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
    }
public:
    Handle flush{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    ParamTransfer changes;
    unsigned pendingRevision() const { return submitted.load(); }
    void markApplied(unsigned revision) { applied.store(revision); }
    void noteAudioPacket() { lastPacketAt.store(GetTickCount64(), std::memory_order_relaxed); }
    Editor(IEditController* ctrl, const std::wstring& title, Snapshot& state,
           Counter* opening = nullptr, Counter* revision = nullptr)
        : snapshot(state), busy(opening), activity(revision), controller(ctrl) {
        if (!ctrl) return;
        WNDCLASSW cls{};
        cls.lpfnWndProc = dispatch;
        cls.lpszClassName = L"Klasp.PluginEditor";
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&cls);
        hwnd = CreateWindowW(cls.lpszClassName, title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
                             640, 420, nullptr, nullptr, cls.hInstance, nullptr);
        if (!hwnd) return;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        ctrl->setComponentHandler(this);
    }
    LONG handle() const { return HandleToLong(hwnd); }
    void setRestoring(bool active) { restoring = active; }
    void warmView() {
        if (!controller || view) return;
        const bool wasRestoring = restoring;
        restoring = true;
        auto probe = owned(controller->createView(ViewType::kEditor));
        probe = nullptr;
        restoring = wasRestoring;
    }
    void shutdown() {
        if (edited && submitted.load() == applied.load()) snapshot.save();
        detach();
        if (controller) controller->setComponentHandler(nullptr);
        if (hwnd) DestroyWindow(hwnd);
    }
    tresult PLUGIN_API resizeView(IPlugView* v, ViewRect* r) override {
        if (!r || !view || v != view.get()) return kInvalidArgument;
        size(*r);
        return v->onSize(r);
    }
    tresult PLUGIN_API beginEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID id, ParamValue value) override {
        changes.add(id, value);
        submitted.fetch_add(1, std::memory_order_release);
        if (!restoring) {
            edited = true;
            if (hwnd) SetTimer(hwnd, 1, 500, nullptr);
        }
        return kResultOk;
    }
    tresult PLUGIN_API endEdit(ParamID) override { return kResultOk; }
    bool takeLatencyChange() { return latencyChanged.exchange(false); }
    tresult PLUGIN_API restartComponent(int32 flags) override {
        if (flags & kLatencyChanged) {
            if (activity) activity->increment();
            latencyChanged.store(true);
        }
        return flags == kLatencyChanged ? kResultOk : kNotImplemented;
    }
};
}

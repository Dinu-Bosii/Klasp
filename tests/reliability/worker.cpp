#include "plugin/serve.hpp"
#include "ipc/winutil.hpp"
#include <atomic>
#include <new>
#include <thread>

using namespace Steinberg;
using namespace Steinberg::Vst;
using namespace vstmic;

namespace {
class FakePlugin final : public IComponent, public IAudioProcessor, public IEditController {
    std::atomic<uint32> refCount{1};
    unsigned activations = 0;
public:
    bool throwOnReactivate = false;
    bool rejectZeroSample = false;
    std::atomic<uint32> lookaheadFrames{0};
    std::atomic<unsigned> zeroSampleCalls{0};
    std::atomic<unsigned> zeroSampleHadBuses{0};
    std::atomic<unsigned> silent64Calls{0};
    std::atomic<int> receivedParams{0};
    std::atomic<bool> controllerDetached{false};

    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        QUERY_INTERFACE(iid, obj, FUnknown::iid, IComponent)
        QUERY_INTERFACE(iid, obj, IPluginBase::iid, IComponent)
        QUERY_INTERFACE(iid, obj, IComponent::iid, IComponent)
        QUERY_INTERFACE(iid, obj, IAudioProcessor::iid, IAudioProcessor)
        QUERY_INTERFACE(iid, obj, IEditController::iid, IEditController)
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return ++refCount; }
    uint32 PLUGIN_API release() override { return --refCount; }

    tresult PLUGIN_API initialize(FUnknown*) override { return kResultOk; }
    tresult PLUGIN_API terminate() override { return kResultOk; }
    tresult PLUGIN_API getControllerClassId(TUID) override { return kResultFalse; }
    tresult PLUGIN_API setIoMode(IoMode) override { return kResultOk; }
    int32 PLUGIN_API getBusCount(MediaType t, BusDirection) override { return t == kAudio ? 1 : 0; }
    tresult PLUGIN_API getBusInfo(MediaType, BusDirection, int32, BusInfo&) override { return kResultOk; }
    tresult PLUGIN_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kNotImplemented; }
    tresult PLUGIN_API activateBus(MediaType, BusDirection, int32, TBool) override { return kResultOk; }
    tresult PLUGIN_API setActive(TBool state) override {
        if (state && ++activations >= 2 && throwOnReactivate) throw std::bad_alloc();
        return kResultOk;
    }
    tresult PLUGIN_API setState(IBStream*) override { return kResultOk; }
    tresult PLUGIN_API getState(IBStream*) override { return kResultOk; }
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement*, int32, SpeakerArrangement*, int32) override { return kResultOk; }
    tresult PLUGIN_API getBusArrangement(BusDirection, int32, SpeakerArrangement&) override { return kResultOk; }
    tresult PLUGIN_API canProcessSampleSize(int32) override { return kResultTrue; }
    uint32 PLUGIN_API getLatencySamples() override { return lookaheadFrames.load(); }
    tresult PLUGIN_API setupProcessing(ProcessSetup&) override { return kResultOk; }
    tresult PLUGIN_API setProcessing(TBool) override { return kResultOk; }
    tresult PLUGIN_API process(ProcessData& data) override {
        if (data.numSamples == 0) {
            ++zeroSampleCalls;
            if (data.numInputs || data.numOutputs || data.inputs || data.outputs)
                ++zeroSampleHadBuses;
            if (rejectZeroSample) return kInvalidArgument;
        }
        if (data.inputParameterChanges && data.inputParameterChanges->getParameterCount() > 0) {
            receivedParams += data.inputParameterChanges->getParameterCount();
            lookaheadFrames.store(480);
        }
        if (data.numSamples == 0) return kResultOk;
        if (data.numSamples == 64 && data.inputs && data.inputs[0].channelBuffers32[0][0] == 0.f)
            ++silent64Calls;
        for (int32 i = 0; i < data.numSamples; ++i) {
            data.outputs[0].channelBuffers32[0][i] = data.inputs[0].channelBuffers32[0][i];
            data.outputs[0].channelBuffers32[1][i] = data.inputs[0].channelBuffers32[1][i];
        }
        return kResultOk;
    }
    uint32 PLUGIN_API getTailSamples() override { return 0; }
    tresult PLUGIN_API setComponentState(IBStream*) override { return kResultOk; }
    int32 PLUGIN_API getParameterCount() override { return 1; }
    tresult PLUGIN_API getParameterInfo(int32, ParameterInfo&) override { return kInvalidArgument; }
    tresult PLUGIN_API getParamStringByValue(ParamID, ParamValue, String128) override { return kNotImplemented; }
    tresult PLUGIN_API getParamValueByString(ParamID, TChar*, ParamValue&) override { return kNotImplemented; }
    ParamValue PLUGIN_API normalizedParamToPlain(ParamID, ParamValue v) override { return v; }
    ParamValue PLUGIN_API plainParamToNormalized(ParamID, ParamValue v) override { return v; }
    ParamValue PLUGIN_API getParamNormalized(ParamID) override { return 0; }
    tresult PLUGIN_API setParamNormalized(ParamID, ParamValue) override { return kResultOk; }
    tresult PLUGIN_API setComponentHandler(IComponentHandler* h) override {
        if (!h) controllerDetached.store(true);
        return kResultOk;
    }
    IPlugView* PLUGIN_API createView(FIDString) override { return nullptr; }
};

std::wstring uniqueChannel() { return L"Local\\VSTMic-WorkerTest-{" + newGuidString() + L"}"; }

void postTimer(Editor& editor, UINT ms, TIMERPROC proc) {
    SetTimer(static_cast<HWND>(LongToHandle(editor.handle())), 77, ms, proc);
}

bool waitReady(Channel& host, DWORD ms = 2000) {
    return WaitForSingleObject(host.ready.value, ms) == WAIT_OBJECT_0;
}

bool sendBlock(Channel& host, unsigned frames = 480) {
    host.block->frames = frames;
    std::fill_n(host.block->input, frames * 2, 0.5f);
    SetEvent(host.request.value);
    return frames == 0 || waitReady(host);
}

void shutdown(Channel& host) { sendBlock(host, 0); }

int checkReactivateException() {
    auto name = uniqueChannel();
    Channel host(name, true), worker(name, false);
    FakePlugin plugin;
    plugin.throwOnReactivate = true;
    Snapshot snap(L"", &plugin, &plugin, &worker.block->stateWarning);
    Editor editor(&plugin, L"ReactivateThrow", snap, &worker.block->editorBusy, &worker.block->editorActivity);
    std::atomic<bool> returned{false};
    std::jthread hostThread([&] {
        if (!waitReady(host)) return;
        Sleep(30);
        host.block->frames = 64;
        SetEvent(host.request.value);
    });
    postTimer(editor, 15, [](HWND h, UINT, UINT_PTR id, DWORD) {
        KillTimer(h, id);
        if (auto* ed = reinterpret_cast<Editor*>(GetWindowLongPtrW(h, GWLP_USERDATA)))
            ed->restartComponent(kLatencyChanged);
    });
    bool threw = false;
    try { serve(worker, &plugin, editor, snap); }
    catch (const std::bad_alloc&) { threw = true; }
    returned.store(true);
    return (threw && plugin.controllerDetached.load()) ? 0 : 10;
}

int checkSplitLatencyFlush() {
    auto name = uniqueChannel();
    Channel host(name, true), worker(name, false);
    FakePlugin plugin;
    Snapshot snap(L"", &plugin, &plugin, &worker.block->stateWarning);
    Editor editor(&plugin, L"SplitLatency", snap, &worker.block->editorBusy, &worker.block->editorActivity);
    std::atomic<bool> ok{false};
    std::jthread hostThread([&] {
        if (!waitReady(host)) return;
        Sleep(35);
        ok.store(sendBlock(host, 480) && LONG(host.block->latency) == 480);
        shutdown(host);
    });
    postTimer(editor, 10, [](HWND h, UINT, UINT_PTR id, DWORD) {
        KillTimer(h, id);
        if (auto* ed = reinterpret_cast<Editor*>(GetWindowLongPtrW(h, GWLP_USERDATA))) {
            ed->performEdit(1, 1.0);
            ed->restartComponent(kLatencyChanged);
        }
    });
    serve(worker, &plugin, editor, snap);
    return (ok.load() && plugin.zeroSampleCalls.load() == 1 && plugin.zeroSampleHadBuses.load() == 0) ? 0 : 20;
}

int checkZeroSampleRejected() {
    auto name = uniqueChannel();
    Channel host(name, true), worker(name, false);
    FakePlugin plugin;
    plugin.rejectZeroSample = true;
    Snapshot snap(L"", &plugin, &plugin, &worker.block->stateWarning);
    Editor editor(&plugin, L"ZeroReject", snap, &worker.block->editorBusy, &worker.block->editorActivity);
    std::atomic<bool> replied{false};
    std::jthread hostThread([&] {
        if (!waitReady(host)) return;
        Sleep(35);
        replied.store(sendBlock(host, 480) && LONG(host.block->latency) == 480);
        shutdown(host);
    });
    postTimer(editor, 10, [](HWND h, UINT, UINT_PTR id, DWORD) {
        KillTimer(h, id);
        if (auto* ed = reinterpret_cast<Editor*>(GetWindowLongPtrW(h, GWLP_USERDATA))) {
            ed->performEdit(1, 1.0);
            ed->restartComponent(kLatencyChanged);
        }
    });
    serve(worker, &plugin, editor, snap);
    return (replied.load() && plugin.zeroSampleCalls.load() == 1 && plugin.lookaheadFrames.load() == 480) ? 0 : 30;
}

int checkShutdownBurst() {
    auto name = uniqueChannel();
    Channel host(name, true), worker(name, false);
    FakePlugin plugin;
    Snapshot snap(L"", &plugin, &plugin, &worker.block->stateWarning);
    Editor editor(&plugin, L"Shutdown", snap);
    for (unsigned i = 0; i < 8192; ++i) editor.performEdit(i % 513, i / 8192.);
    std::jthread hostThread([&] { if (waitReady(host)) shutdown(host); });
    serve(worker, &plugin, editor, snap);
    return plugin.receivedParams == 513 ? 0 : 31;
}

int checkLiveCloseNoSilence() {
    auto name = uniqueChannel();
    Channel host(name, true), worker(name, false);
    FakePlugin plugin;
    Snapshot snap(L"", &plugin, &plugin, &worker.block->stateWarning);
    Editor editor(&plugin, L"LiveClose", snap, &worker.block->editorBusy, &worker.block->editorActivity);
    static std::atomic<bool> liveClosed{false};
    liveClosed.store(false);
    std::atomic<bool> ok{false};
    std::jthread hostThread([&] {
        if (!waitReady(host) || !sendBlock(host, 480)) return;
        auto deadline = GetTickCount64() + 500;
        while (!liveClosed.load() && GetTickCount64() < deadline) Sleep(2);
        Sleep(15);
        ok.store(sendBlock(host, 480));
        shutdown(host);
    });
    postTimer(editor, 10, [](HWND h, UINT, UINT_PTR id, DWORD) {
        KillTimer(h, id);
        if (auto* ed = reinterpret_cast<Editor*>(GetWindowLongPtrW(h, GWLP_USERDATA))) {
            ed->performEdit(1, 0.75);
            SendMessageW(h, WM_CLOSE, 0, 0);
            liveClosed.store(true);
        }
    });
    serve(worker, &plugin, editor, snap);
    return (ok.load() && plugin.silent64Calls.load() == 0 && plugin.lookaheadFrames.load() == 480) ? 0 : 40;
}

int checkStandbyEditFlushes() {
    auto name = uniqueChannel();
    Channel host(name, true), worker(name, false);
    FakePlugin plugin;
    Snapshot snap(L"", &plugin, &plugin, &worker.block->stateWarning);
    Editor editor(&plugin, L"StandbyFlush", snap, &worker.block->editorBusy, &worker.block->editorActivity);
    std::atomic<bool> flushedBeforeShutdown{false};
    std::jthread hostThread([&] {
        if (!waitReady(host)) return;
        auto deadline = GetTickCount64() + 350;
        while (GetTickCount64() < deadline) {
            if (plugin.silent64Calls.load() == 1 && plugin.lookaheadFrames.load() == 480) {
                flushedBeforeShutdown.store(true);
                break;
            }
            Sleep(10);
        }
        shutdown(host);
    });
    postTimer(editor, 70, [](HWND h, UINT, UINT_PTR id, DWORD) {
        KillTimer(h, id);
        if (auto* ed = reinterpret_cast<Editor*>(GetWindowLongPtrW(h, GWLP_USERDATA))) {
            ed->performEdit(1, 0.8);
            SendMessageW(h, WM_CLOSE, 0, 0);
        }
    });
    serve(worker, &plugin, editor, snap);
    return flushedBeforeShutdown.load() ? 0 : 50;
}

int checkChannelBoundary() {
    auto name = uniqueChannel();
    Handle mapping(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Block), name.c_str()));
    try {
        Channel orphan(name, false);
        return 60;
    } catch (const std::runtime_error&) {
        return 0;
    }
}

int checkSnapshotBoundaries() {
    FakePlugin plugin;
    Counter warning{};
    // Path-traversal IDs must not fail or touch disk.
    for (auto badId : {L"../evil", L"a\\b"}) {
        Snapshot bad(badId, &plugin, &plugin, &warning);
        if (!bad.restore() || bad.save()) return 61;
    }
    auto id = newGuidString();
    auto dir = executableDir() / L"PluginState";
    auto file = dir / (id + L".bin");
    auto bak = std::filesystem::path(file.wstring() + L".bak");
    std::filesystem::create_directories(dir);
    auto cleanup = [&] {
        std::error_code ec;
        std::filesystem::remove(file, ec);
        std::filesystem::remove(bak, ec);
    };
    {
        // Truncated snapshot (< 12 bytes) fails cleanly.
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << "VMS2";
    }
    {
        Snapshot s(id, &plugin, &plugin, &warning);
        if (s.restore() || LONG(warning) != 3) { cleanup(); return 62; }
    }
    {
        // Oversized header must not allocate or OOM.
        snapshot::Header h{snapshot::currentVersion, snapshot::partLimit + 1, 0};
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(&h), sizeof h);
    }
    {
        Snapshot s(id, &plugin, &plugin, &warning);
        if (s.restore() || LONG(warning) != 3) { cleanup(); return 63; }
    }
    {
        // Corrupted primary with valid backup restores backup and sets warning=1.
        snapshot::Header h{snapshot::currentVersion, 4, 0};
        const unsigned char payload[4]{1, 2, 3, 4};
        auto hash = snapshot::fnv1a(snapshot::fnv1aSeed, &h, sizeof h);
        hash = snapshot::fnv1a(hash, payload, sizeof payload);
        std::ofstream out(bak, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(&h), sizeof h);
        out.write(reinterpret_cast<const char*>(payload), sizeof payload);
        out.write(reinterpret_cast<const char*>(&hash), sizeof hash);
    }
    {
        // Leftover .tmp/.bak.tmp from a hard-killed save must be ignored by restore().
        std::ofstream(std::filesystem::path(file.wstring() + L".tmp"), std::ios::binary | std::ios::trunc) << "partial";
        std::ofstream(std::filesystem::path(file.wstring() + L".bak.tmp"), std::ios::binary | std::ios::trunc) << "partial";
        Snapshot s(id, &plugin, &plugin, &warning);
        if (!s.restore() || LONG(warning) != 1) { cleanup(); return 64; }
        std::error_code ec;
        std::filesystem::remove(file.wstring() + L".tmp", ec);
        std::filesystem::remove(file.wstring() + L".bak.tmp", ec);
    }
    cleanup();
    return 0;
}
}

int wmain() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    int rc = 0;
    if (!rc) rc = checkReactivateException();
    if (!rc) rc = checkSplitLatencyFlush();
    if (!rc) rc = checkZeroSampleRejected();
    if (!rc) rc = checkShutdownBurst();
    if (!rc) rc = checkLiveCloseNoSilence();
    if (!rc) rc = checkStandbyEditFlushes();
    if (!rc) rc = checkChannelBoundary();
    if (!rc) rc = checkSnapshotBoundaries();
    CoUninitialize();
    return rc;
}

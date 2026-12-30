#pragma once
#include "ipc/channel.hpp"
#include "ipc/winutil.hpp"
#include "audio/latency.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <thread>

namespace vstmic {
class Worker {
    static std::wstring uniqueName() {
        return L"Local\\Klasp-{" + newGuidString() + L"}";
    }

    std::wstring name = uniqueName();
    Channel ipc{name, true};
    Handle job{CreateJobObjectW(nullptr, nullptr)};
    HANDLE process = nullptr;
    ULONGLONG pendingSince = 0;
    ULONGLONG editorGraceUntil = 0;
    LONG lastEditorActivity = 0;
    bool hung = false;

public:
    Worker(const std::wstring& plugin, const std::wstring& executable, std::wstring const& id = {}) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof limits))
            throw std::runtime_error("Job setup failed");
        auto exe = executableDir() / executable;
        auto command = L"\"" + exe.wstring() + L"\" " + name + L" \"" + plugin + L"\"";
        if (!id.empty()) command += L" " + id;
        STARTUPINFOW startup{sizeof(STARTUPINFOW)};
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE,
                            CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &startup, &pi))
            throw std::runtime_error("Cannot launch plugin worker");
        Handle thread(pi.hThread);
        if (!AssignProcessToJobObject(job.value, pi.hProcess) || ResumeThread(thread.value) == DWORD(-1)) {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hProcess);
            throw std::runtime_error("Cannot supervise plugin worker");
        }
        process = pi.hProcess;
    }

    bool wait(DWORD timeout, HANDLE cancel = nullptr) {
        HANDLE events[]{ipc.ready.value, process, cancel};
        return WaitForMultipleObjects(cancel ? 3 : 2, events, FALSE, timeout) == WAIT_OBJECT_0;
    }

    bool pending() const { return pendingSince != 0; }

    bool processBlock(float* data, unsigned frames, DWORD timeout, HANDLE cancel = nullptr) {
        // Never overwrite shared input before its matching reply. A late reply
        // belongs to an already bypassed block and must never reach the cable.
        LONG activity = LONG(ipc.block->editorActivity);
        if (activity != lastEditorActivity) {
            lastEditorActivity = activity;
            editorGraceUntil = GetTickCount64() + 5000;
        }
        const bool editorActive = LONG(ipc.block->editorBusy) != 0 ||
                                  GetTickCount64() < editorGraceUntil;
        if (pendingSince) {
            if (!wait(0)) {
                const ULONGLONG hangLimit = editorActive ? 5000 : 100;
                if (GetTickCount64() - pendingSince >= hangLimit ||
                    WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
                    pendingSince = 0;
                    hung = true;
                }
                return false;
            }
            pendingSince = 0;
        }
        if (!frames || frames > Block::limit) return false;
        auto& b = *ipc.block;
        b.frames = frames;
        std::copy_n(data, frames * 2, b.input);
        if (!SetEvent(ipc.request.value)) return false;
        if (!wait(timeout, cancel)) {
            if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) pendingSince = GetTickCount64();
            return false;
        }
        for (unsigned i = 0; i < frames * 2; ++i)
            if (!std::isfinite(b.output[i])) return false;
        std::copy_n(b.output, frames * 2, data);
        return true;
    }

    LONG stateWarning() const { return LONG(ipc.block->stateWarning); }
    LONG editor() const { return LONG(ipc.block->editor); }
    bool alive() const { return process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT; }
    void pollPending() { if (pendingSince && wait(0)) pendingSince = 0; }
    DWORD pid() const { return process ? GetProcessId(process) : 0; }
    bool editorVisible() const {
        auto h = static_cast<HWND>(LongToHandle(editor()));
        return h && IsWindowVisible(h) != FALSE;
    }
    unsigned latency() const {
        LONG v = LONG(ipc.block->latency);
        return v > 0 ? unsigned(v) : 0u;
    }
    unsigned parameterRevision() const { return unsigned(LONG(ipc.block->parameterRevision)); }
    unsigned revision() const { return unsigned(LONG(ipc.block->latencyRevision)); }

    ~Worker() {
        // Only the manager tears down. Drain a late reply before reusing the
        // shared block for the final edit flush, within the original timeout.
        auto start = GetTickCount64();
        if (!hung && (!pendingSince || wait(100))) {
            ipc.block->frames = 0;
            SetEvent(ipc.request.value);
            auto elapsed = GetTickCount64() - start;
            if (elapsed < 500) WaitForSingleObject(process, DWORD(500 - elapsed));
        }
        CloseHandle(process);
    }
};

// One audio caller borrows the worker. Only the management thread destroys it,
// after the audio caller has published the failure and stopped touching it.
class Effect {
    std::wstring path, executable, instance;
    std::unique_ptr<Worker> worker;
    enum class Run { disabled, starting, offline, online };
    std::atomic<Run> run;

    // Loading or resuming must never overwrite a concurrent disable.
    bool finishStart(bool ready) {
        Run expected = Run::starting;
        return run.compare_exchange_strong(expected, ready ? Run::online : Run::offline);
    }
    bool enabled() const { return run.load() != Run::disabled; }
    bool online() const { return run.load() == Run::online; }
    std::atomic<LONG> editorHwnd{0};
    std::atomic<LONG> warningCode{0};
    std::atomic<DWORD> activeWorkerPid{0};
    const DWORD idleGraceMs;
    std::atomic<bool> failed{false};
    Handle cancel{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    Handle initialized{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    Handle observation{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    Handle stateChanged{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::unique_ptr<DelayProbe> probe = std::make_unique<DelayProbe>();
    std::unique_ptr<StageDelay> alignment = std::make_unique<StageDelay>();
    std::array<float, 2 * Block::limit> dry{};
    // Only the DSP thread applies calibration. The manager owns the probe
    // while measuring, then publishes its result for a packet boundary.
    std::atomic<bool> measuring{false};
    std::optional<unsigned> measured;
    bool awaiting = false, calibrated = false, newWorker = false;
    std::atomic<bool> resumedWarm{false};
    bool lastEnabled = true;
    bool recovering = false;
    unsigned parameterRevision = 0, revision = 0, generation = 0, observedGeneration = 0;
    unsigned cooldown = 0, retryDelay = 48000, delay = 0, previousReport = 0;
    std::jthread manager;

    void resetWorker() {
        editorHwnd.store(0);
        warningCode.store(0);
        activeWorkerPid.store(0);
        worker.reset();
    }

    bool waitWhileDisabled() {
        HANDLE events[]{cancel.value, stateChanged.value};
        if (worker) {
            ULONGLONG idleSince = GetTickCount64();
            const DWORD pollMs = std::max<DWORD>(20, std::min<DWORD>(200, idleGraceMs / 4));
            for (;;) {
                auto result = WaitForMultipleObjects(2, events, FALSE, pollMs);
                if (result == WAIT_OBJECT_0) return false;
                if (enabled()) return true;
                if (!worker->alive()) {
                    resetWorker();
                    break;
                }
                worker->pollPending();
                editorHwnd.store(worker->editor());
                warningCode.store(worker->stateWarning());
                if (worker->editorVisible()) {
                    idleSince = GetTickCount64();
                } else if (GetTickCount64() - idleSince >= idleGraceMs) {
                    resetWorker();
                    break;
                }
            }
        }
        for (;;) {
            auto result = WaitForMultipleObjects(2, events, FALSE, INFINITE);
            if (result == WAIT_OBJECT_0) return false;
            if (enabled()) return true;
        }
    }

    enum class WaitResult { cancelled, failed, disabled, resume };
    WaitResult waitForFailure() {
        HANDLE events[]{cancel.value, observation.value, stateChanged.value};
        for (;;) {
            auto result = WaitForMultipleObjects(3, events, FALSE, INFINITE);
            if (result == WAIT_OBJECT_0 + 1) {
                measured = probe->measure();
                measuring.store(false);
                continue;
            }
            if (result == WAIT_OBJECT_0 + 2) {
                auto state = run.load();
                if (state == Run::online) continue;
                // A toggle can coalesce with a failure. Never resume that worker.
                if (failed.exchange(false)) return WaitResult::failed;
                return state == Run::disabled ? WaitResult::disabled : WaitResult::resume;
            }
            return WaitResult::cancelled;
        }
    }

    bool waitRetry(DWORD delayMs) {
        if (run.load() != Run::offline) return true;
        HANDLE events[]{cancel.value, stateChanged.value};
        auto start = GetTickCount64();
        for (;;) {
            auto elapsed = GetTickCount64() - start;
            if (elapsed >= delayMs) return true;
            auto result = WaitForMultipleObjects(2, events, FALSE, DWORD(delayMs - elapsed));
            if (result == WAIT_OBJECT_0) return false;
            if (result == WAIT_OBJECT_0 + 1 && run.load() != Run::offline)
                return true;
        }
    }

    bool load() {
        try {
            worker = std::make_unique<Worker>(path, executable, instance);
            float silence[960]{};
            if (worker->wait(30000, cancel.value) && worker->processBlock(silence, 480, 2000, cancel.value)) {
                std::wcout << path << L" ready, latency in samples: " << worker->latency() << std::endl;
                editorHwnd.store(worker->editor());
                warningCode.store(worker->stateWarning());
                activeWorkerPid.store(worker->pid());
                newWorker = true;
                return true;
            }
        } catch (const std::exception& e) {
            std::cerr << e.what() << '\n';
        } catch (...) {}
        resetWorker();
        std::wcerr << L"Bypassed " << path << L'\n';
        return false;
    }

public:
    LONG stateWarning() const { return warningCode.load(); }
    LONG editor() const { return editorHwnd.load(); }
    DWORD workerPid() const { return activeWorkerPid.load(); }
    // Written by the DSP thread and read only after it joins.
    unsigned processed = 0, bypassed = 0;
    unsigned offline = 0, noBudget = 0, pendingReply = 0, failedWorker = 0;
    std::wstring label() const { return std::filesystem::path(path).stem().wstring(); }
    explicit Effect(std::wstring file, std::wstring binary = L"Klasp.Plugin.exe",
                    std::wstring id = {}, bool initialEnabled = true, DWORD graceMs = 20000)
        : path(std::move(file)), executable(std::move(binary)), instance(std::move(id)),
          run(initialEnabled ? Run::starting : Run::disabled), idleGraceMs(graceMs),
          lastEnabled(initialEnabled) {
        manager = std::jthread([this](std::stop_token stop) {
            // The chain signals every manager before joining any of them. Flush
            // each worker here, while the other managers can still do the same.
            struct ReleaseWorker {
                Effect& effect;
                ~ReleaseWorker() { effect.resetWorker(); }
            } release{*this};
            try {
                unsigned failures = 0;
                if (!enabled()) {
                    SetEvent(initialized.value);
                    if (!waitWhileDisabled()) return;
                }
                while (!stop.stop_requested()) {
                    if (!enabled()) {
                        if (!waitWhileDisabled()) return;
                        continue;
                    }
                    Run expected = Run::offline;
                    run.compare_exchange_strong(expected, Run::starting);
                    if (!enabled()) continue;
                    bool started = worker && worker->alive();
                    if (started) resumedWarm.store(true, std::memory_order_release);
                    else {
                        resetWorker();
                        started = load();
                    }
                    const bool active = finishStart(started);
                    SetEvent(initialized.value);
                    if (started) {
                        if (!active) {
                            if (!waitWhileDisabled()) return;
                            continue;
                        }
                        auto since = GetTickCount64();
                        auto result = waitForFailure();
                        if (result == WaitResult::cancelled) return;
                        if (GetTickCount64() - since >= 60000) failures = 0;
                        if (result == WaitResult::resume) continue;
                        if (result == WaitResult::disabled) {
                            if (!waitWhileDisabled()) return;
                            continue;
                        }
                        resetWorker();
                    }
                    if (!enabled()) continue;
                    constexpr DWORD delays[]{0, 1000, 5000, 15000, 60000, 300000};
                    if (!waitRetry(delays[failures])) return;
                    if (failures + 1 < std::size(delays)) ++failures;
                }
            } catch (...) {
                run.store(Run::offline);
                resetWorker();
                SetEvent(initialized.value);
            }
        });
    }

    // Only probes and offline tests wait for initialization.
    bool waitUntilLoaded() const {
        return WaitForSingleObject(initialized.value, 33000) == WAIT_OBJECT_0 && online();
    }

    bool apply(float* samples, unsigned frames, DWORD budgetMs = 10) {
        if (!online()) ++offline;
        else if (!budgetMs) ++noBudget;
        else {
            if (worker->processBlock(samples, frames, budgetMs)) {
                warningCode.store(worker->stateWarning());
                ++processed;
                return true;
            }
            if (worker->pending()) ++pendingReply;
            else {
                ++failedWorker;
                failed.store(true);
                run.store(Run::offline);
                SetEvent(stateChanged.value);
            }
        }
        ++bypassed;
        return false;
    }

    unsigned latency() const { return lastEnabled ? delay : 0; }
    bool hasMeasurement() const { return calibrated; }
    bool loading() const { return run.load() == Run::starting; }

    bool process(float* samples, unsigned frames, DWORD budgetMs, bool enabled = true) {
        if (!frames || frames > Block::limit) return false;
        std::copy_n(samples, 2*frames, dry.data());
        if (!enabled) {
            if (lastEnabled) {
                run.store(Run::disabled);
                SetEvent(stateChanged.value);
            }
            lastEnabled = false;
            recovering = false;
            if (!awaiting) probe->reset();
            alignment->mix(dry.data(), samples, frames, 0, false);
            return false;
        }
        if (!lastEnabled) {
            lastEnabled = true;
            run.store(Run::starting);
            SetEvent(stateChanged.value);
        }
        if (online() && resumedWarm.exchange(false, std::memory_order_acquire)) {
            alignment->refill();
        }
        const bool starting = loading();
        bool success = apply(samples, frames, budgetMs);
        if (success && (newWorker || revision != worker->revision())) {
            const auto reported = worker->latency();
            // Keep the last measured delay across a like-for-like restart
            // until the new worker provides a fresh observation.
            if (!newWorker || !generation || reported != previousReport)
                delay = reported <= DelayProbe::limit ? reported : 0;
            previousReport = reported;
            newWorker = false;
            revision = worker->revision();
            parameterRevision = worker->parameterRevision();
            ++generation;
            alignment->refill();
            calibrated = false;
            cooldown = 0;
            retryDelay = 48000;
            if (!awaiting) probe->reset();
        }
        // Some effects change lookahead without notifying the host. Keep
        // the old tap until a new observation after the edit is conclusive.
        if (success && parameterRevision != worker->parameterRevision()) {
            parameterRevision = worker->parameterRevision();
            ++generation;
            calibrated = false;
            cooldown = 4800;
            retryDelay = 48000;
            if (!awaiting) probe->reset();
        }
        if (awaiting && !measuring.load()) {
            awaiting = false;
            if (observedGeneration == generation && measured) {
                delay = *measured;
                calibrated = true;
            }
        }
        if (!awaiting && !calibrated) {
            if (!success) probe->reset();
            else if (cooldown) cooldown -= std::min(frames, cooldown);
            else if (probe->append(dry.data(), samples, frames)) {
                awaiting = true;
                observedGeneration = generation;
                measuring.store(true);
                cooldown = retryDelay;
                retryDelay = std::min(retryDelay * 2, 720000u);
                SetEvent(observation.value);
            }
        }
        // A worker reply can still leave the entire packet dry. Keep a real
        // failure visible through refill, without faulting normal startup.
        if (alignment->mix(dry.data(), samples, frames, latency(), success)) recovering = false;
        else if (!success && !starting) recovering = true;
        return success && !recovering;
    }

    void beginStop() {
        manager.request_stop();
        SetEvent(cancel.value);
    }

    ~Effect() {
        beginStop();
    }
};
}

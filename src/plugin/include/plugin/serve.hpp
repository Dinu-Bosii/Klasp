#pragma once
#include "platform/windows/priority.hpp"
#include "ipc/channel.hpp"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "plugin/editor.hpp"
#include <algorithm>
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace vstmic {
inline void requireSuccess(tresult result) {
    if (result != kResultOk) throw std::runtime_error("Plugin rejected processing configuration");
}

inline void serve(Channel& ipc, IComponent* component, Editor& editor, Snapshot& snapshot) {
    FUnknownPtr<IAudioProcessor> processor(component);
    if (!processor) throw std::runtime_error("No audio processor");
    SpeakerArrangement layout = SpeakerArr::kStereo;
    requireSuccess(processor->setBusArrangements(&layout, 1, &layout, 1));
    requireSuccess(component->activateBus(kAudio, kInput, 0, true));
    requireSuccess(component->activateBus(kAudio, kOutput, 0, true));
    ProcessSetup setup{kRealtime, kSample32, Block::limit, 48000};
    requireSuccess(processor->setupProcessing(setup));
    editor.setRestoring(true);
    if (!snapshot.restore()) std::cerr << "Plugin rejected saved settings. Original snapshot preserved.\n";
    editor.setRestoring(false);
    requireSuccess(component->setActive(true));
    // Some plugins defer restoring controller-linked modes until createView() runs after activation.
    if (snapshot.restored()) editor.warmView();
    auto pumpMessages = [] {
        MSG msg{};
        for (int i = 0; i < 32 && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    };
    pumpMessages();
    if (editor.takeLatencyChange()) {
        requireSuccess(component->setActive(false));
        requireSuccess(component->setActive(true));
    }
    // Activation and latency queries belong to the controller thread.
    ipc.block->latency = LONG(processor->getLatencySamples());
    Handle requestChange(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    Handle resumed(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    std::atomic<bool> activated{true};
    ipc.block->editor = editor.handle();
    Handle finished(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    struct Cleanup {
        Editor& editor;
        IComponent* component;
        std::atomic<bool>& activated;
        ~Cleanup() {
            editor.shutdown();
            if (activated) {
                try { component->setActive(false); } catch (...) {}
            }
        }
    } cleanup{editor, component, activated};
    std::jthread audio([&] {
        struct FinishGuard {
            HANDLE event;
            ~FinishGuard() { SetEvent(event); }
        } guard{finished.value};
        try {
            ParameterChanges params(256);
            float samples[4][Block::limit]{};
            float* in[]{samples[0], samples[1]};
            float* out[]{samples[2], samples[3]};
            AudioBusBuffers input, output;
            input.numChannels = output.numChannels = 2;
            input.channelBuffers32 = in;
            output.channelBuffers32 = out;
            ProcessData data;
            data.inputs = &input;
            data.outputs = &output;
            data.numInputs = data.numOutputs = 1;
            auto& block = *ipc.block;
            processor->setProcessing(true);
            AudioPriority priority;
            SetEvent(ipc.ready.value);
            HANDLE work[]{ipc.request.value, editor.flush.value};
            unsigned applied = 0;
            unsigned batchRev = 0;
            bool batchComplete = false;
            bool hasPending = false;
            data.inputParameterChanges = &params;
            for (;;) {
                auto wake = WaitForMultipleObjects(2, work, FALSE, INFINITE);
                if (wake != WAIT_OBJECT_0 && wake != WAIT_OBJECT_0 + 1) break;
                const bool flush = wake == WAIT_OBJECT_0 + 1;
                auto n = flush ? 0u : block.frames;
                if (n > Block::limit) break;
                if (n) editor.noteAudioPacket();
                const bool change = n && editor.takeLatencyChange();
                if (!hasPending) {
                    params.clearQueue();
                    unsigned rev = editor.pendingRevision();
                    batchComplete = editor.changes.transferTo(params, 256, batchRev, rev);
                    hasPending = params.getParameterCount() > 0;
                }
                if (batchComplete && batchRev != applied) block.parameterRevision.increment();
                if (change || !n) {
                    // A split controller delivers its edit through process().
                    // Flush before reactivation without advancing the audio stream.
                    bool delivered = true;
                    if (params.getParameterCount()) {
                        if (n) {
                            ProcessData flushData{};
                            flushData.processMode = kRealtime;
                            flushData.symbolicSampleSize = kSample32;
                            flushData.numSamples = 0;
                            flushData.inputParameterChanges = &params;
                            // Some plugins reject 0-sample flushes; keep pending edits for the next normal call.
                            delivered = processor->process(flushData) == kResultOk;
                        } else {
                            data.numSamples = 64;
                            input.silenceFlags = output.silenceFlags = 0;
                            for (auto channel : in) std::fill_n(channel, 64, 0.f);
                            if (processor->process(data) != kResultOk) break;
                        }
                        if (delivered) {
                            params.clearQueue();
                            hasPending = false;
                        }
                    }
                    if (delivered && batchComplete) {
                        applied = batchRev;
                        editor.markApplied(batchRev);
                        batchComplete = false;
                    }
                    if (flush) continue;
                    if (!n) break;
                    processor->setProcessing(false);
                    SetEvent(requestChange.value);
                    if (WaitForSingleObject(resumed.value, INFINITE) != WAIT_OBJECT_0 || !activated)
                        return;
                    processor->setProcessing(true);
                }
                data.numSamples = int32(n);
                input.silenceFlags = output.silenceFlags = 0;
                for (unsigned i = 0; i < n; ++i) {
                    in[0][i] = block.input[i * 2];
                    in[1][i] = block.input[i * 2 + 1];
                    out[0][i] = out[1][i] = 0;
                }
                if (processor->process(data) != kResultOk) break;
                params.clearQueue();
                hasPending = false;
                if (batchComplete && batchRev != applied) {
                    applied = batchRev;
                    editor.markApplied(batchRev);
                    batchComplete = false;
                }
                for (unsigned i = 0; i < n; ++i) {
                    block.output[i * 2] = out[0][i];
                    block.output[i * 2 + 1] = out[1][i];
                }
                SetEvent(ipc.ready.value);
            }
            processor->setProcessing(false);
        } catch (...) {
            try { processor->setProcessing(false); } catch (...) {}
        }
    });
    HANDLE events[]{finished.value, requestChange.value};
    for (;;) {
        // MWMO_INPUTAVAILABLE can keep reporting a nonempty paint queue.
        auto wake = WaitForMultipleObjects(2, events, FALSE, 0);
        if (wake == WAIT_TIMEOUT)
            wake = MsgWaitForMultipleObjectsEx(2, events, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (wake == WAIT_OBJECT_0) break;
        if (wake == WAIT_OBJECT_0 + 1) {
            try {
                activated = component->setActive(false) == kResultOk && component->setActive(true) == kResultOk;
                if (activated) {
                    ipc.block->latency = LONG(processor->getLatencySamples());
                    ipc.block->latencyRevision.increment();
                }
            } catch (...) {
                activated = false;
                SetEvent(resumed.value);
                throw;
            }
            SetEvent(resumed.value);
            continue;
        }
        if (wake != WAIT_OBJECT_0 + 2) {
            activated = false;
            ipc.block->frames = 0;
            SetEvent(resumed.value);
            SetEvent(ipc.request.value);
            break;
        }
        pumpMessages();
    }
}
}

#include "plugin/serve.hpp"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include <filesystem>
#include <iostream>

using namespace Steinberg;
using namespace Steinberg::Vst;
using namespace vstmic;

static void run(Channel& channel, const wchar_t* path, const wchar_t* id) {
    auto host = owned(new HostApplication);
    PluginContextFactory::instance().setPluginContext(host.get());
    std::string error;
    auto utf8 = std::filesystem::path(path).u8string();
    auto module = VST3::Hosting::Module::create(reinterpret_cast<const char*>(utf8.c_str()), error);
    if (!module) throw std::runtime_error(error);
    auto& factory = module->getFactory();
    for (auto& info : factory.classInfos()) {
        if (info.category() != kVstAudioEffectClass) continue;
        PlugProvider provider(factory, info);
        if (!provider.initialize()) throw std::runtime_error("Plugin initialization failed");
        Snapshot snapshot(id, provider.getComponentPtr().get(), provider.getControllerPtr().get(),
                          &channel.block->stateWarning);
        auto editor = owned(new Editor(provider.getControllerPtr().get(),
                                       std::filesystem::path(path).stem().wstring() + L"  |  VSTMic", snapshot,
                                       &channel.block->editorBusy, &channel.block->editorActivity));
        serve(channel, provider.getComponentPtr().get(), *editor, snapshot);
        return;
    }
    throw std::runtime_error("No VST3 effect found");
}

int wmain(int argc, wchar_t** argv) {
    if ((argc != 3 && argc != 4) || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    int status = 0;
    try {
        Channel channel(argv[1], false);
        run(channel, argv[2], argc == 4 ? argv[3] : L"");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        status = 1;
    }
    CoUninitialize();
    return status;
}

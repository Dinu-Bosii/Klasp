#pragma once
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <iostream>
#include <string>
#include <vector>
using Microsoft::WRL::ComPtr;
using namespace std::literals;

inline void check(HRESULT hr) {
    if (FAILED(hr)) throw hr;
}

struct Endpoint {
    std::wstring name, id;
    ComPtr<IMMDevice> device;
};

inline std::vector<Endpoint> endpoints(IMMDeviceEnumerator* enumerator, EDataFlow flow,
                                       std::wstring_view watchedId = {}) {
    ComPtr<IMMDeviceCollection> collection;
    check(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection));
    UINT n;
    check(collection->GetCount(&n));
    std::vector<Endpoint> list;
    for (UINT i = 0; i < n; ++i) {
        Endpoint e;
        if (FAILED(collection->Item(i, &e.device)) || !e.device) {
            if (!watchedId.empty()) throw E_FAIL;
            continue;
        }
        LPWSTR id = nullptr;
        if (FAILED(e.device->GetId(&id)) || !id) {
            if (!watchedId.empty()) throw E_FAIL;
            continue;
        }
        struct IdGuard {
            LPWSTR p;
            ~IdGuard() { CoTaskMemFree(p); }
        } idGuard{id};
        e.id = id;
        ComPtr<IPropertyStore> props;
        PROPVARIANT value{};
        if (SUCCEEDED(e.device->OpenPropertyStore(STGM_READ, &props)) && props &&
            SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &value)) &&
            value.vt == VT_LPWSTR && value.pwszVal) e.name = value.pwszVal;
        PropVariantClear(&value);
        if (e.name.empty()) {
            // A failed property read is not proof the selected endpoint left.
            if (e.id == watchedId) throw E_FAIL;
            continue;
        }
        list.push_back(std::move(e));
    }
    return list;
}

// A friendly name can become unique when the intended microphone is unplugged.
// Only an explicit CLI request or a legacy output may resolve by name.
inline constexpr int missingEndpoint = -1, chooseEndpoint = -2;
inline int endpointIndex(const std::vector<Endpoint>& devices, std::wstring_view chosen, bool allowName) {
    int match = missingEndpoint;
    if (chosen.empty()) return match;
    for (size_t i = 0; i < devices.size(); ++i) {
        if (devices[i].id == chosen) return int(i);
        if (devices[i].name == chosen)
            match = allowName && match == missingEndpoint ? int(i) : chooseEndpoint;
    }
    return match;
}

inline IMMDevice* selectDevice(const std::vector<Endpoint>& devices, std::wstring_view name,
                               bool allowName = true) {
    int match = endpointIndex(devices, name, allowName);
    if (match == chooseEndpoint) throw E_INVALIDARG;
    if (match == missingEndpoint) {
        std::wcerr << L"Unavailable endpoint: " << name << L'\n';
        throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    return devices[match].device.Get();
}

inline bool feedback(std::wstring_view source, std::wstring_view destination) {
    return source.find(L"VB-Audio Virtual Cable") != source.npos &&
           destination.find(L"VB-Audio Virtual Cable") != destination.npos;
}


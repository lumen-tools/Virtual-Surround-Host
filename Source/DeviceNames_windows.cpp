// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Windows: endpoint IDs (see DeviceNames.h).
#include "DeviceNames.h"
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <wrl/client.h>

namespace
{
// PKEY_Device_FriendlyName (functiondiscoverykeys_devpkey.h), defined here to avoid initguid.
const PROPERTYKEY nameKey = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };

std::string narrow (const wchar_t* w)
{
    const int n = WideCharToMultiByte (CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s (n > 1 ? (size_t) n - 1 : 0, 0);
    if (n > 1)
        WideCharToMultiByte (CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}
}

std::vector<std::pair<std::string, std::string>> devicenames::connected()
{
    using Microsoft::WRL::ComPtr;
    std::vector<std::pair<std::string, std::string>> result;
    const HRESULT init = CoInitializeEx (nullptr, COINIT_APARTMENTTHREADED);
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        ComPtr<IMMDeviceCollection> devices;
        UINT count = 0;
        if (SUCCEEDED (CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS (&enumerator)))
            && SUCCEEDED (enumerator->EnumAudioEndpoints (eRender, DEVICE_STATE_ACTIVE, &devices)))
            devices->GetCount (&count);
        for (UINT i = 0; i < count; ++i)
        {
            ComPtr<IMMDevice> device;
            ComPtr<IPropertyStore> props;
            LPWSTR id = nullptr;
            if (FAILED (devices->Item (i, &device)) || FAILED (device->OpenPropertyStore (STGM_READ, &props)) || FAILED (device->GetId (&id)))
                continue;
            PROPVARIANT value;
            PropVariantInit (&value);
            if (SUCCEEDED (props->GetValue (nameKey, &value)) && value.vt == VT_LPWSTR)
                result.emplace_back (narrow (value.pwszVal), narrow (id));
            PropVariantClear (&value);
            CoTaskMemFree (id);
        }
    }
    if (SUCCEEDED (init))
        CoUninitialize();
    return result;
}

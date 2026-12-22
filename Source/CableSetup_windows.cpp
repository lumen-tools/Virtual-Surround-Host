// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Windows: IPolicyConfig, the interface the sound settings use themselves (see CableSetup.h). Not documented
// by Microsoft, but unchanged since Windows 7.
#include "CableSetup.h"
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <wrl/client.h>
#include <cwchar>

using Microsoft::WRL::ComPtr;

namespace
{
const PROPERTYKEY nameKey = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };
const PROPERTYKEY speakersKey = { { 0x1da5d803, 0xd492, 0x4edd, { 0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e } }, 3 };
const CLSID policyClient = { 0x870af99c, 0x171d, 0x4f9e, { 0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9 } };
const GUID pcm = { 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
const GUID ieeeFloat = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

struct __declspec (uuid ("f8679f50-850a-41cf-9c72-430f290290c8")) IPolicyConfig : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat (PCWSTR, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat (PCWSTR, INT, WAVEFORMATEX**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat (PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat (PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod (PCWSTR, INT, INT64*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod (PCWSTR, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode (PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode (PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue (PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue (PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint (PCWSTR, int) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility (PCWSTR, INT) = 0;
};

std::wstring idOf (const std::string& name)
{
    std::wstring wanted ((size_t) MultiByteToWideChar (CP_UTF8, 0, name.c_str(), -1, nullptr, 0), 0), found;
    MultiByteToWideChar (CP_UTF8, 0, name.c_str(), -1, wanted.data(), (int) wanted.size());
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDeviceCollection> devices;
    UINT count = 0;
    if (FAILED (CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS (&enumerator)))
        || FAILED (enumerator->EnumAudioEndpoints (eRender, DEVICE_STATE_ACTIVE, &devices)) || FAILED (devices->GetCount (&count)))
        return {};
    for (UINT i = 0; i < count && found.empty(); ++i)
    {
        ComPtr<IMMDevice> device;
        ComPtr<IPropertyStore> props;
        if (FAILED (devices->Item (i, &device)) || FAILED (device->OpenPropertyStore (STGM_READ, &props)))
            continue;
        PROPVARIANT value;
        PropVariantInit (&value);
        LPWSTR id = nullptr;
        if (SUCCEEDED (props->GetValue (nameKey, &value)) && value.vt == VT_LPWSTR && std::wcscmp (value.pwszVal, wanted.c_str()) == 0
            && SUCCEEDED (device->GetId (&id)))
        {
            found = id;
            CoTaskMemFree (id);
        }
        PropVariantClear (&value);
    }
    return found;
}

WAVEFORMATEXTENSIBLE makeFormat (int channels, DWORD mask, DWORD rate, WORD container, WORD valid, const GUID& type)
{
    WAVEFORMATEXTENSIBLE f {};
    f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    f.Format.nChannels = (WORD) channels;
    f.Format.nSamplesPerSec = rate;
    f.Format.wBitsPerSample = container;
    f.Format.nBlockAlign = (WORD) (channels * container / 8);
    f.Format.nAvgBytesPerSec = rate * f.Format.nBlockAlign;
    f.Format.cbSize = 22;
    f.Samples.wValidBitsPerSample = valid;
    f.dwChannelMask = mask;
    f.SubFormat = type;
    return f;
}
}

bool cablesetup::set (const std::string& name, int speakers)
{
    const HRESULT init = CoInitializeEx (nullptr, COINIT_APARTMENTTHREADED);
    bool ok = false;
    {
        const auto id = idOf (name);
        ComPtr<IPolicyConfig> policy;
        WAVEFORMATEX* now = nullptr;
        if (! id.empty() && SUCCEEDED (CoCreateInstance (policyClient, nullptr, CLSCTX_ALL, IID_PPV_ARGS (&policy)))
            && SUCCEEDED (policy->GetDeviceFormat (id.c_str(), FALSE, &now)) && now != nullptr)
        {
            const DWORD mask = speakers == 8 ? 0x63f : speakers == 6 ? 0x60f : 0x3;
            const bool extensible = now->wFormatTag == WAVE_FORMAT_EXTENSIBLE && now->cbSize >= 22;
            const WORD container = now->wBitsPerSample;
            const WORD valid = extensible ? reinterpret_cast<WAVEFORMATEXTENSIBLE*> (now)->Samples.wValidBitsPerSample : container;
            const GUID type = extensible ? reinterpret_cast<WAVEFORMATEXTENSIBLE*> (now)->SubFormat
                                         : now->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ? ieeeFloat : pcm;
            auto device = makeFormat (speakers, mask, now->nSamplesPerSec, container, valid, type);
            auto mix = makeFormat (speakers, mask, now->nSamplesPerSec, 32, 32, ieeeFloat);
            CoTaskMemFree (now);

            PROPVARIANT value;
            PropVariantInit (&value);
            value.vt = VT_UI4;
            value.ulVal = mask;
            PROPVARIANT before;
            PropVariantInit (&before);
            const bool known = SUCCEEDED (policy->GetPropertyValue (id.c_str(), speakersKey, &before)) && before.vt == VT_UI4;
            policy->SetPropertyValue (id.c_str(), speakersKey, &value);
            ok = SUCCEEDED (policy->SetDeviceFormat (id.c_str(), &device.Format, &mix.Format));
            // A device that cannot do it keeps the speakers it had.
            if (! ok && known)
                policy->SetPropertyValue (id.c_str(), speakersKey, &before);
            PropVariantClear (&before);
        }
    }
    if (SUCCEEDED (init))
        CoUninitialize();
    return ok;
}

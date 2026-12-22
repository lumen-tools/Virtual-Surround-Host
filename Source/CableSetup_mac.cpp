// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// macOS: the preferred channel layout of the device's output side (see CableSetup.h).
#include "CableSetup.h"
#include <CoreAudio/CoreAudio.h>
#include <cstddef>
#include <vector>

bool cablesetup::set (const std::string& name, int speakers)
{
    AudioObjectPropertyAddress list { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, 0 };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize (kAudioObjectSystemObject, &list, 0, nullptr, &size) != noErr)
        return false;
    std::vector<AudioObjectID> ids (size / sizeof (AudioObjectID));
    if (ids.empty() || AudioObjectGetPropertyData (kAudioObjectSystemObject, &list, 0, nullptr, &size, ids.data()) != noErr)
        return false;
    for (auto id : ids)
    {
        AudioObjectPropertyAddress what { kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, 0 };
        CFStringRef text = nullptr;
        size = sizeof (text);
        if (AudioObjectGetPropertyData (id, &what, 0, nullptr, &size, &text) != noErr || text == nullptr)
            continue;
        char buffer[512] = {};
        CFStringGetCString (text, buffer, sizeof (buffer), kCFStringEncodingUTF8);
        CFRelease (text);
        if (name != buffer)
            continue;

        AudioObjectPropertyAddress layoutOf { kAudioDevicePropertyPreferredChannelLayout, kAudioObjectPropertyScopeOutput, 0 };
        if (AudioObjectGetPropertyDataSize (id, &layoutOf, 0, nullptr, &size) != noErr)
            return false;
        constexpr size_t head = offsetof (AudioChannelLayout, mChannelDescriptions);
        std::vector<char> raw (size < sizeof (AudioChannelLayout) ? sizeof (AudioChannelLayout) : size);
        if (AudioObjectGetPropertyData (id, &layoutOf, 0, nullptr, &size, raw.data()) != noErr)
            return false;
        const auto channels = reinterpret_cast<AudioChannelLayout*> (raw.data())->mNumberChannelDescriptions;
        if ((int) channels < speakers)
            return false;
        raw.assign (head + channels * sizeof (AudioChannelDescription), 0);
        auto* layout = reinterpret_cast<AudioChannelLayout*> (raw.data());
        layout->mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelDescriptions;
        layout->mNumberChannelDescriptions = channels;
        // L R C LFE side left/right, and for 7.1 rear left/right: as Audio MIDI Setup writes it.
        static constexpr AudioChannelLabel order[] { 1, 2, 3, 4, 5, 6, kAudioChannelLabel_RearSurroundLeft, kAudioChannelLabel_RearSurroundRight };
        for (UInt32 c = 0; c < channels; ++c)
            layout->mChannelDescriptions[c].mChannelLabel = (int) c < speakers ? order[c] : kAudioChannelLabel_Unknown;
        return AudioObjectSetPropertyData (id, &layoutOf, 0, nullptr, (UInt32) raw.size(), raw.data()) == noErr;
    }
    return false;
}

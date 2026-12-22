// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
// macOS: the preferred channel layout of the device's output side.

#include "SpeakerSetup.h"
#include <CoreAudio/CoreAudio.h>
#include <cstddef>
#include <vector>

namespace
{
template <typename T> std::vector<T> read (AudioObjectID id, AudioObjectPropertySelector what, AudioObjectPropertyScope scope)
{
    AudioObjectPropertyAddress a { what, scope, 0 };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize (id, &a, 0, nullptr, &size) != noErr || size < sizeof (T))
        return {};
    std::vector<T> v (size / sizeof (T));
    if (AudioObjectGetPropertyData (id, &a, 0, nullptr, &size, v.data()) != noErr)
        return {};
    return v;
}

// After "Configure Speakers" only the chosen channels have a name. Never configured, BlackHole numbers
// its channels through (1, 2, 3 ...): that says nothing.
int speakersIn (const std::vector<char>& raw)
{
    constexpr size_t head = offsetof (AudioChannelLayout, mChannelDescriptions);
    if (raw.size() < head)
        return 0;
    const auto* layout = reinterpret_cast<const AudioChannelLayout*> (raw.data());
    if (layout->mChannelLayoutTag == kAudioChannelLayoutTag_UseChannelBitmap)
        return 0;
    if (layout->mChannelLayoutTag != kAudioChannelLayoutTag_UseChannelDescriptions)
        return (int) AudioChannelLayoutTag_GetNumberOfChannels (layout->mChannelLayoutTag);
    int named = 0;
    bool numbered = true;
    for (UInt32 i = 0; i < layout->mNumberChannelDescriptions && head + (i + 1) * sizeof (AudioChannelDescription) <= raw.size(); ++i)
    {
        const auto label = layout->mChannelDescriptions[i].mChannelLabel;
        if (label == kAudioChannelLabel_Unused || label == kAudioChannelLabel_Unknown || label >= 0x10000u) // (discrete)
            continue;
        numbered = numbered && label == i + 1;
        ++named;
    }
    return numbered && named > 6 ? 0 : named;
}
}

int speakersetup::of (const std::string& name)
{
    for (auto id : read<AudioObjectID> (kAudioObjectSystemObject, kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal))
    {
        const auto n = read<CFStringRef> (id, kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal);
        if (n.empty() || n[0] == nullptr)
            continue;
        char text[512] = {};
        CFStringGetCString (n[0], text, sizeof (text), kCFStringEncodingUTF8);
        CFRelease (n[0]);
        if (name == text)
            return speakersIn (read<char> (id, kAudioDevicePropertyPreferredChannelLayout, kAudioObjectPropertyScopeOutput));
    }
    return 0;
}

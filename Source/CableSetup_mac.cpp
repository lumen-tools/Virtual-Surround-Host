// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// macOS: the preferred channel layout of the device's output side (see CableSetup.h).
#include "CableSetup.h"
#include <CoreAudio/CoreAudio.h>
#include <cstddef>
#include <vector>

namespace
{
constexpr AudioObjectPropertyAddress layoutOf { kAudioDevicePropertyPreferredChannelLayout, kAudioObjectPropertyScopeOutput, 0 };
constexpr size_t head = offsetof (AudioChannelLayout, mChannelDescriptions);

// L R C LFE side left/right, and for 7.1 rear left/right: "7.1 Rear Surround" in Audio MIDI Setup.
constexpr AudioChannelLabel order[] { 1, 2, 3, 4, 5, 6, kAudioChannelLabel_RearSurroundLeft, kAudioChannelLabel_RearSurroundRight };

AudioObjectID find (const std::string& name)
{
    AudioObjectPropertyAddress list { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, 0 };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize (kAudioObjectSystemObject, &list, 0, nullptr, &size) != noErr)
        return kAudioObjectUnknown;
    std::vector<AudioObjectID> ids (size / sizeof (AudioObjectID));
    if (ids.empty() || AudioObjectGetPropertyData (kAudioObjectSystemObject, &list, 0, nullptr, &size, ids.data()) != noErr)
        return kAudioObjectUnknown;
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
        if (name == buffer)
            return id;
    }
    return kAudioObjectUnknown;
}

// The labels of the layout that is set now; empty if it has no descriptions.
std::vector<AudioChannelLabel> labelsOf (AudioObjectID id)
{
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize (id, &layoutOf, 0, nullptr, &size) != noErr || size < head)
        return {};
    std::vector<char> raw (size < sizeof (AudioChannelLayout) ? sizeof (AudioChannelLayout) : size);
    if (AudioObjectGetPropertyData (id, &layoutOf, 0, nullptr, &size, raw.data()) != noErr)
        return {};
    const auto* layout = reinterpret_cast<const AudioChannelLayout*> (raw.data());
    std::vector<AudioChannelLabel> labels;
    if (layout->mChannelLayoutTag == kAudioChannelLayoutTag_UseChannelDescriptions)
        for (UInt32 i = 0; i < layout->mNumberChannelDescriptions && head + (i + 1) * sizeof (AudioChannelDescription) <= raw.size(); ++i)
            labels.push_back (layout->mChannelDescriptions[i].mChannelLabel);
    return labels;
}

int outputChannelsOf (AudioObjectID id)
{
    AudioObjectPropertyAddress what { kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeOutput, 0 };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize (id, &what, 0, nullptr, &size) != noErr || size < sizeof (UInt32))
        return 0;
    std::vector<char> raw (size < sizeof (AudioBufferList) ? sizeof (AudioBufferList) : size);
    if (AudioObjectGetPropertyData (id, &what, 0, nullptr, &size, raw.data()) != noErr)
        return 0;
    const auto* list = reinterpret_cast<const AudioBufferList*> (raw.data());
    int channels = 0;
    for (UInt32 i = 0; i < list->mNumberBuffers; ++i)
        channels += (int) list->mBuffers[i].mNumberChannels;
    return channels;
}

// Exactly as many entries as speakers, also on a cable with more channels: players such as VLC only tell the
// side and the rear pair apart in a layout of exactly 8.
bool write (AudioObjectID id, int speakers)
{
    std::vector<char> raw (head + (size_t) speakers * sizeof (AudioChannelDescription), 0);
    auto* layout = reinterpret_cast<AudioChannelLayout*> (raw.data());
    layout->mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelDescriptions;
    layout->mNumberChannelDescriptions = (UInt32) speakers;
    for (int c = 0; c < speakers; ++c)
        layout->mChannelDescriptions[c].mChannelLabel = order[c];
    return AudioObjectSetPropertyData (id, &layoutOf, 0, nullptr, (UInt32) raw.size(), raw.data()) == noErr;
}
}

bool cablesetup::set (const std::string& name, int speakers)
{
    const auto id = find (name);
    return id != kAudioObjectUnknown && speakers >= 2 && speakers <= 8 && outputChannelsOf (id) >= speakers && write (id, speakers);
}

bool cablesetup::repair (const std::string& name)
{
    const auto id = find (name);
    if (id == kAudioObjectUnknown)
        return false;
    // The speakers of this program's own layouts, then only nameless entries.
    const auto labels = labelsOf (id);
    int named = 0;
    while (named < 8 && named < (int) labels.size() && labels[(size_t) named] == order[named])
        ++named;
    if ((named != 2 && named != 6 && named != 8) || (int) labels.size() == named)
        return false;
    for (size_t i = (size_t) named; i < labels.size(); ++i)
        if (labels[i] != kAudioChannelLabel_Unknown)
            return false;
    return write (id, named);
}

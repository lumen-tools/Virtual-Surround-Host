// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// macOS: device UIDs (see DeviceNames.h).
#include "DeviceNames.h"
#include <CoreAudio/CoreAudio.h>

static std::string textOf (AudioObjectID id, AudioObjectPropertySelector what)
{
    AudioObjectPropertyAddress a { what, kAudioObjectPropertyScopeGlobal, 0 };
    CFStringRef s = nullptr;
    UInt32 size = sizeof (s);
    if (AudioObjectGetPropertyData (id, &a, 0, nullptr, &size, &s) != noErr || s == nullptr)
        return {};
    char text[1024] = {};
    CFStringGetCString (s, text, sizeof (text), kCFStringEncodingUTF8);
    CFRelease (s);
    return text;
}

std::vector<std::pair<std::string, std::string>> devicenames::connected()
{
    std::vector<std::pair<std::string, std::string>> result;
    AudioObjectPropertyAddress a { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, 0 };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize (kAudioObjectSystemObject, &a, 0, nullptr, &size) != noErr)
        return result;
    std::vector<AudioObjectID> ids (size / sizeof (AudioObjectID));
    if (ids.empty() || AudioObjectGetPropertyData (kAudioObjectSystemObject, &a, 0, nullptr, &size, ids.data()) != noErr)
        return result;
    for (auto id : ids)
        result.emplace_back (textOf (id, kAudioObjectPropertyName), textOf (id, kAudioDevicePropertyDeviceUID));
    return result;
}

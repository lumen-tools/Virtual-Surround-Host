// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Sets a virtual cable up for stereo, 5.1 or 7.1, as "Configure" in the Windows sound settings and
// "Configure Speakers" in Audio MIDI Setup do.
#pragma once
#include <string>

namespace cablesetup
{
// speakers: 2, 6 or 8. The sample rate and bit depth stay as they are. False if the system refuses.
bool set (const std::string& deviceName, int speakers);

// macOS: puts a layout right that an earlier version wrote (side and rear mixed up in VLC). True if it was changed.
bool repair (const std::string& deviceName);
}

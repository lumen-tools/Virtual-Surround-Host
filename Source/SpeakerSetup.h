// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// The speaker setup (stereo, 5.1, 7.1 ...) a device is configured for in the system: "Configure" in the
// Windows sound settings, "Configure Speakers" in Audio MIDI Setup on the Mac. That is not the number of
// channels: BlackHole 16ch always has 16, whatever is set up.

#pragma once
#include <string>

namespace speakersetup
{
// 2 = stereo, 6 = 5.1, 8 = 7.1 ..., 0 = unknown (e.g. BlackHole that was never configured).
int of (const std::string& deviceName);
}

// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
// Windows: the channels of the device's mix format follow "Configure" in the sound settings.

#include "SpeakerSetup.h"
#include "LoopbackCapture.h"

int speakersetup::of (const std::string& name)
{
    loopback::Format format;
    return loopback::queryFormat (name, format) ? format.channels : 0;
}

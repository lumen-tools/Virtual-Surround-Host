// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Every output keeps its own volume, so changing the output never makes anything loud all of a sudden.
#pragma once

namespace vsh
{
// An output without a volume of its own (ASIO) that was never set starts at most at this volume (0..1).
inline constexpr float firstVolume = 0.3f;

// The volume the cable gets when an output starts, before anything is heard.
// now: the cable's volume (it belongs to the output used before), own: the output's volume in the system (below 0: it
// has none), kept: what was set and stored for this output (below 0: nothing yet).
inline float startVolume (float now, float own, float kept)
{
    if (own >= 0.0f)
        return kept >= 0.0f ? own : (own < now ? own : now);        // the system remembers it
    if (kept >= 0.0f)
        return kept;
    return now < firstVolume ? now : firstVolume;
}

// Only a volume that was really set is kept: choosing an output (perhaps by mistake) is not using it.
// started: the volume this output started with.
inline bool worthKeeping (float now, float started, float kept)
{
    const auto differ = [] (float a, float b) { return a > b + 0.005f || b > a + 0.005f; };
    return kept >= 0.0f ? differ (now, kept) : started >= 0.0f && differ (now, started);
}
}

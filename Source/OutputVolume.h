// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Every output keeps its own volume, so changing the output never makes anything loud all of a sudden.
#pragma once

namespace vsh
{
// An output used for the first time that has no volume of its own (ASIO) starts at most at this volume (0..1).
inline constexpr float firstVolume = 0.3f;

// The volume the cable gets when an output starts, before anything is heard.
// now: the cable's volume (it belongs to the output used before), own: the output's volume in the system (below 0: it
// has none), kept: what was stored for this output (below 0: used for the first time).
inline float startVolume (float now, float own, float kept)
{
    if (own >= 0.0f)
        return kept >= 0.0f ? own : (own < now ? own : now);        // the system remembers it
    if (kept >= 0.0f)
        return kept;
    return now < firstVolume ? now : firstVolume;
}
}

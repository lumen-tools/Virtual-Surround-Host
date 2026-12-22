// Virtual Surround Host
// Copyright (C) 2026 lumen-tools and contributors
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace builtin
{
// Turns two channels down together when they would get too loud, without a crackle: it looks 2 ms ahead, goes down
// gradually, stays down for 25 ms (longer than half a wave of a bass note) and comes back slowly. The old way, down within
// a single sample at every peak, put audible edges into a hard kick.
struct CleanLimiter
{
    void prepare (double rate)
    {
        ahead = std::max (1, (int) (0.002 * rate));
        holdFor = std::max (ahead, (int) (0.025 * rate));
        release = (float) std::exp (-1.0 / (0.15 * rate));
        for (auto* v : { &left, &right }) v->assign ((size_t) ahead, 0.0f);
        gains.assign ((size_t) ahead, 1.0f);
        sum = ahead; gain = 1.0f; hold = pos = 0;
    }
    int latency() const { return ahead - 1; }
    void process (float* l, float* r, int n, float ceiling)
    {
        if (gains.empty()) return;
        for (int i = 0; i < n; ++i)
        {
            const float peak = std::max (std::abs (l[i]), std::abs (r[i]));
            const float need = peak > ceiling ? ceiling / peak : 1.0f;
            if (need <= gain)       { gain = need; hold = holdFor; }
            else if (hold > 0)      --hold;
            else                    gain = need + (gain - need) * release;
            sum += (double) gain - gains[(size_t) pos];
            gains[(size_t) pos] = gain; left[(size_t) pos] = l[i]; right[(size_t) pos] = r[i];
            pos = pos + 1 < ahead ? pos + 1 : 0;        // now the oldest one
            const float g = (float) (sum / ahead);
            l[i] = left[(size_t) pos] * g;
            r[i] = right[(size_t) pos] * g;
        }
    }
private:
    std::vector<float> left, right, gains;
    double sum = 1.0;
    float gain = 1.0f, release = 0.9998f;
    int ahead = 1, holdFor = 1, hold = 0, pos = 0;
};
} // namespace builtin

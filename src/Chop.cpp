// SPDX-License-Identifier: GPL-3.0-or-later
#include "beatflow/Chop.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace beatflow {

void Peaks::begin(uint32_t n, uint32_t sampleRate, uint32_t finest) {
    frames = n;
    rate = sampleRate;
    for (hop = finest; n / hop > 16384; hop *= 2) {}
    level.clear();
    level.reserve(n / hop + 1);
}

void Peaks::add(const int16_t* pcm, uint32_t n, uint8_t channels) {
    const uint32_t ch = channels == 2 ? 2 : 1;
    for (uint32_t f = 0; f < n; f += hop) {
        int peak = 0;
        for (uint32_t i = f * ch, e = std::min(f + hop, n) * ch; i < e; ++i) peak = std::max(peak, std::abs((int)pcm[i]));
        level.push_back((uint16_t)peak);
    }
}

Peaks peaksOf(const SampleBuf& buf) {
    Peaks p;
    p.begin(buf.frames, buf.rate);
    p.add(buf.data, buf.frames, buf.channels);
    return p;
}

void chopEqual(uint32_t frames, uint8_t n, Slices& out) {
    out = Slices{};
    n = (uint8_t)std::clamp<int>(n, 1, Slices::kMax);
    out.count = n;
    out.end = frames;
    for (uint8_t i = 0; i < n; ++i) out.start[i] = (uint32_t)((uint64_t)frames * i / n);
}

/* An attack is where the level jumps: the rise of each hop's log level over
 * the one before. The strongest rises, at least a 32nd of the sample (and
 * 50 ms) apart, are the cuts; the sample's start is always the first. */
void chopAuto(const Peaks& p, Slices& out) {
    const uint32_t hops = (uint32_t)p.level.size();
    if (hops < 4) {
        chopEqual(p.frames, 16, out);
        return;
    }
    std::vector<float> rise(hops, 0.0f);
    float prev = 0.0f;
    for (uint32_t h = 0; h < hops; ++h) {
        const float lvl = std::log1p((float)p.level[h]);
        rise[h] = std::max(0.0f, lvl - prev);
        prev = lvl;
    }
    const uint32_t gap = std::max<uint32_t>(hops / 32, (uint32_t)(0.05f * (float)p.rate / (float)p.hop) + 1);
    std::vector<uint32_t> cuts;
    cuts.push_back(0);
    std::vector<uint16_t> order(hops);
    for (uint32_t h = 0; h < hops; ++h) order[h] = (uint16_t)h;
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return rise[a] > rise[b]; });
    const float floor = rise[order[0]] * 0.15f;
    for (uint32_t h : order) {
        if ((int)cuts.size() >= Slices::kMax || rise[h] <= floor) break;
        bool clear = true;
        for (uint32_t c : cuts)
            if ((h > c ? h - c : c - h) < gap) { clear = false; break; }
        if (clear) cuts.push_back(h);
    }
    std::sort(cuts.begin(), cuts.end());
    out = Slices{};
    out.end = p.frames;
    out.count = (uint8_t)cuts.size();
    for (size_t i = 0; i < cuts.size(); ++i) out.start[i] = cuts[i] * p.hop;
}

void chop(const Peaks& p, ChopMode mode, Slices& out) {
    switch (mode) {
        case ChopMode::Equal8: chopEqual(p.frames, 8, out); break;
        case ChopMode::Auto:   chopAuto(p, out); break;
        default:               chopEqual(p.frames, 16, out); break;
    }
}

void moveCut(Slices& s, int i, int32_t delta) {
    if (i < 0 || i >= s.count) return;
    const int64_t lo = i > 0 ? (int64_t)s.start[i - 1] + 64 : 0;
    const int64_t hi = (int64_t)s.endOf(i) - 64;
    if (hi < lo) return;
    s.start[i] = (uint32_t)std::clamp<int64_t>((int64_t)s.start[i] + delta, lo, hi);
}

void overview(const Peaks& p, uint8_t* cols, int n) {
    const uint32_t hops = (uint32_t)p.level.size();
    for (int c = 0; c < n; ++c) {
        const uint32_t a = (uint32_t)((uint64_t)hops * c / n), b = std::max(a + 1, (uint32_t)((uint64_t)hops * (c + 1) / n));
        uint32_t peak = 0;
        for (uint32_t h = a; h < std::min(b, hops); ++h) peak = std::max<uint32_t>(peak, p.level[h]);
        cols[c] = (uint8_t)(peak * 100 / 32768);
    }
}

namespace {
/// How many of @p p's hops @p ms are, one at least.
size_t hopsOf(const Peaks& p, float ms) { return std::max<size_t>(1, (size_t)(ms * 0.001f * (float)p.rate / (float)p.hop + 0.5f)); }

/* Where the attack that crosses @p over at hop @p at begins: back while the
 * level is above @p quiet, @p most hops at most. */
size_t attackOf(const std::vector<uint16_t>& v, size_t first, size_t at, float quiet, size_t most) {
    const size_t stop = at - std::min(at - first, most);
    while (at > stop && v[at - 1] > quiet) --at;
    return at;
}
} // namespace

/* A pad held to record is heard by the mics itself: a knock that dies away at
 * the start, another as it is let go. Both are left out, and neither counts
 * as the peak. Between them, the sound begins where the level leaves the
 * room's, and ends where it is back in it. */
Trim trimTake(const Peaks& p) {
    Trim t;
    t.end = p.frames;
    const std::vector<uint16_t>& v = p.level;
    const auto most = [&v](size_t a, size_t b) { return a < b ? (float)*std::max_element(v.begin() + (long)a, v.begin() + (long)b) : 0.0f; };
    size_t a = 0, b = v.size();
    if (most(0, b) < 200) return t;   // nothing but noise: as it is
    const size_t head = hopsOf(p, 20), fall = hopsOf(p, 220), step = hopsOf(p, 12), tail = hopsOf(p, 100);
    if (b > fall + tail * 2) {
        // The press: loud at once, far quieter within a moment, and something louder after it.
        const float knock = most(0, head);
        size_t low = 0;
        float least = knock;
        for (size_t h = head; h + step <= fall; h += step / 2 + 1) {
            const float l = most(h, h + step);
            if (l < least * 0.9f) { least = l; low = h; }
            else if (l > least * 2.0f) break;          // the sound itself comes in
        }
        if (low && least * 2.5f < knock && most(low, b - tail) > knock * 1.1f) a = low;
        // The release: a rise in the last moment, whether it has died away by the end or not.
        size_t up = b - tail;
        least = most(up, up + step);
        for (size_t h = up + 1; h + step <= b; ++h) {
            const float l = most(h, h + step);
            if (l <= least) { least = l; up = h; }
            else if (l > least * 1.8f) { b = up + step; break; }
        }
    }
    const float peak = most(a, b);
    if (peak <= 0) return t;
    std::vector<uint16_t> sorted(v.begin() + (long)a, v.begin() + (long)b);
    std::nth_element(sorted.begin(), sorted.begin() + (long)(sorted.size() / 10), sorted.end());
    const float room = (float)sorted[sorted.size() / 10];
    if (peak > room * 4.0f) {
        const float over = std::max(room * 3.0f, peak / 16.0f);
        size_t at = a;
        const size_t click = hopsOf(p, 15), hold = hopsOf(p, 45);
        for (; at < b; ++at) {
            if (v[at] < over) continue;
            /* A click is over at once and nothing next to the rest: the pad
             * settling soon after the press, lips right before a voice.
             * Anywhere else it is a soft first hit, and the start. */
            if (at + hold >= b) break;
            const float soft = most(at, at + click);
            size_t next = at + click;
            while (next < b && v[next] < over) ++next;
            const bool settles = at <= fall && soft * 6.0f < peak && most(at + click, at + hold) < over * 0.7f;
            bool lips = soft * 4.0f < peak && next > at + click + 2 && next <= at + hopsOf(p, 90);
            if (lips) lips = *std::min_element(v.begin() + (long)(at + click), v.begin() + (long)next) < over * 0.6f;
            if (!settles && !lips) break;
            at += click;
        }
        a = attackOf(v, a, at, std::max(room * 1.7f, peak / 80.0f), hopsOf(p, 40));
        /* The end on the level's average: single hops of a room's noise stand
         * out of it by far more than the last of a sound does. */
        const size_t avg = hopsOf(p, 15), from = at + 1;
        std::vector<float> mean;
        float sum = 0;
        for (size_t h = a; h < b; ++h) {
            sum += v[h];
            if (h >= a + avg) sum -= v[h - avg];
            if (h + 1 >= a + avg) mean.push_back(sum / (float)avg);      // of the avg hops that end at h
        }
        const float gone = std::max(room * 2.2f, peak / 250.0f);
        size_t n = mean.size();
        while (n && mean[n - 1] < gone) --n;
        if (n) b = std::min(b, std::max(from, a + avg - 1 + n + hopsOf(p, 20)));
    }
    t.start = (uint32_t)a * p.hop;
    t.end = std::min(p.frames, (uint32_t)b * p.hop);
    t.gain = 29200.0f / peak;
    return t;
}

void snapStart(Trim& t, const Peaks& fine, uint32_t from) {
    const std::vector<uint16_t>& v = fine.level;
    if (v.empty() || t.start < from) return;
    const size_t first = (t.start - from) / fine.hop, near = std::min(v.size(), first + hopsOf(fine, 12));
    if (first >= near) return;
    /* The first moment of the attack, to a fraction of a millisecond: what is
     * before it is a tenth of what comes in the next few. */
    const float top = (float)*std::max_element(v.begin() + (long)first, v.begin() + (long)near), before = (float)v[first];
    if (top < before * 3.0f) return;            // no edge here: a sound that swells
    size_t at = first;
    while (at < near && v[at] < std::max(top * 0.08f, before * 1.5f)) ++at;
    const size_t lead = hopsOf(fine, 1);
    if (at > first + lead) t.start = from + (uint32_t)(at - lead) * fine.hop;
}

} // namespace beatflow

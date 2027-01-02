#include <catch2/catch_test_macros.hpp>

#include "beatflow/Chop.hpp"
#include "beatflow/MasterBus.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace beatflow;

namespace {
constexpr uint32_t kBeat = 22050;   // 120 BPM

/// @p frames of a sine at @p amp through @p m, in the board's blocks; the peak and the RMS after the first quarter.
struct Heard { float peak = 0, rms = 0; };
Heard run(MasterBus& m, uint32_t frames, float amp, float hz = 220.0f, uint32_t* at = nullptr) {
    static uint32_t zero;
    if (!at) { zero = 0; at = &zero; }
    Heard h;
    double sum = 0;
    uint32_t n = 0;
    for (uint32_t done = 0; done < frames; done += 64) {
        float b[128];
        for (uint32_t i = 0; i < 64; ++i, ++*at) b[2 * i] = b[2 * i + 1] = amp * std::sin(6.2831853f * hz * (float)*at / 44100.0f);
        m.process(b, 64, kBeat, done);
        for (float x : b) {
            REQUIRE(std::isfinite(x));
            h.peak = std::max(h.peak, std::fabs(x));
            if (done > frames / 4) { sum += (double)x * x; ++n; }
        }
    }
    h.rms = n ? (float)std::sqrt(sum / n) : 0.0f;
    return h;
}
MasterSettings flat() {
    MasterSettings s;
    s.knob[kPress] = s.knob[kDrive] = 0;
    return s;
}
}

TEST_CASE("MasterBus: off and with nothing held it is a wire", "[beatflow]") {
    MasterBus m;
    const Heard h = run(m, 44100, 0.5f);
    CHECK(std::fabs(h.peak - 0.5f) < 0.001f);
    CHECK(std::fabs(m.takePeak() - 0.5f) < 0.001f);
}

TEST_CASE("MasterBus: flat knobs change nothing below the ceiling, the limiter holds above it", "[beatflow]") {
    MasterBus m;
    m.set(flat());
    CHECK(std::fabs(run(m, 44100, 0.5f).peak - 0.5f) < 0.01f);
    CHECK(run(m, 44100, 3.0f).peak <= 0.971f);
}

TEST_CASE("MasterBus: PRESS brings a quiet beat up and never past the ceiling", "[beatflow]") {
    MasterBus a, b;
    a.set(flat());
    MasterSettings s = flat();
    s.knob[kPress] = 100;
    b.set(s);
    CHECK(run(b, 44100, 0.1f).rms > 1.3f * run(a, 44100, 0.1f).rms);
    CHECK(run(b, 44100, 0.9f).peak <= 0.971f);
    s.knob[kDrive] = s.knob[kLow] = s.knob[kHigh] = s.knob[kWidth] = s.knob[kLoud] = 100;
    b.set(s);
    CHECK(run(b, 44100, 1.0f, 60.0f).peak <= 0.971f);
}

TEST_CASE("MasterBus: every effect held stays in bounds and lets go again", "[beatflow]") {
    for (uint8_t fx = 0; fx < kMasterFxCount; ++fx) {
        MasterBus m;
        REQUIRE(m.enableFx());
        m.setAmount(100);
        uint32_t at = 0;
        run(m, 44100, 0.5f, 220.0f, &at);
        m.holdFx(fx, true);
        CHECK(run(m, 88200, 0.5f, 220.0f, &at).peak < 2.0f);
        m.holdFx(fx, false);
        if (fx == kFxEcho || fx == kFxDub) run(m, 10 * 44100, 0.0f, 220.0f, &at);   // what it rings on for
        else run(m, 11025, 0.5f, 220.0f, &at);
        const float after = run(m, 11008, 0.5f, 220.0f, &at).peak;
        INFO("fx " << (int)fx);
        CHECK(std::fabs(after - 0.5f) < 0.01f);
    }
}

TEST_CASE("MasterBus: SILENCE is silent, TAPE STOP comes to rest, a stutter goes on without the beat", "[beatflow]") {
    MasterBus m;
    REQUIRE(m.enableFx());
    uint32_t at = 0;
    run(m, 44100, 0.5f, 220.0f, &at);
    m.holdFx(kFxCut, true);
    run(m, 4410, 0.5f, 220.0f, &at);
    CHECK(run(m, 4410, 0.5f, 220.0f, &at).peak < 0.001f);
    m.holdFx(kFxCut, false);
    run(m, 44100, 0.5f, 220.0f, &at);
    m.holdFx(kFxTapeStop, true);
    run(m, 44100, 0.5f, 220.0f, &at);
    CHECK(run(m, 4410, 0.5f, 220.0f, &at).peak < 0.001f);
    m.holdFx(kFxTapeStop, false);
    run(m, 44100, 0.5f, 220.0f, &at);
    m.holdFx(kFxStutter16, true);
    run(m, 4410, 0.0f, 220.0f, &at);
    CHECK(run(m, 44100, 0.0f, 220.0f, &at).rms > 0.2f);   // nothing comes in: what was heard repeats
}

namespace {
/// A take of @p ms in a room, the pad's knocks at both ends, and what @p sound adds.
struct FakeTake {
    std::vector<int16_t> d;
    explicit FakeTake(int ms, float room = 60) : d((size_t)ms * 441 / 10) {
        unsigned r = 1;
        for (auto& x : d) x = (int16_t)(room * ((float)((r = r * 1664525u + 1013904223u) >> 16) / 32768.0f - 1.0f));
    }
    void add(float ms, float level, float hz, float decayMs, float attackMs = 0) {
        for (size_t i = (size_t)(ms * 44.1f), n = 0; i < d.size(); ++i, ++n) {
            const float t = (float)n / 44.1f;
            d[i] = (int16_t)std::clamp((float)d[i] + level * std::min(1.0f, attackMs > 0 ? t / attackMs : 1.0f) * std::exp(-t / decayMs) * std::cos(6.2832f * hz * t / 1000.0f), -32767.0f, 32767.0f);
        }
    }
    void knocks(float level) { add(0, level, 140, 25); add((float)d.size() / 44.1f - 30, level, 180, 15); }
    Trim trim() const {
        const uint32_t n = (uint32_t)d.size();
        Peaks p;
        p.begin(n, 44100, 64);
        p.add(d.data(), n, 1);
        Trim t = trimTake(p);
        Peaks f;
        const uint32_t few = std::min(kSnapFrames, n - t.start);
        f.begin(few, 44100, kSnapHop);
        f.add(d.data() + t.start, few, 1);
        snapStart(t, f, t.start);
        return t;
    }
};
float ms(uint32_t frames) { return (float)frames / 44.1f; }
} // namespace

TEST_CASE("trimTake: a take starts at its attack, without the knocks of the pad held for it", "[beatflow]") {
    for (const float knock : {1500.0f, 4000.0f, 9000.0f}) {
        FakeTake a(1500);
        a.knocks(knock);
        a.add(600, 12000, 200, 120);
        const Trim t = a.trim();
        INFO("knock " << knock << ": " << ms(t.start) << " .. " << ms(t.end));
        CHECK(ms(t.start) > 597.0f);                 // right before it, and never into it
        CHECK(ms(t.start) <= 600.0f);
        CHECK(ms(t.end) > 900.0f);
        CHECK(ms(t.end) < 1471.0f);
        CHECK(std::fabs(t.gain - 29200.0f / 12000.0f) < 0.1f);   // the knocks are not its peak
    }
    SECTION("a voice that swells keeps its beginning") {
        FakeTake a(2000);
        a.knocks(3000);
        a.add(500, 9000, 180, 2000, 60);
        const Trim t = a.trim();
        CHECK(ms(t.start) > 460.0f);
        CHECK(ms(t.start) < 510.0f);
    }
    SECTION("a click of the pad on its way is not the sound") {
        FakeTake a(1500);
        a.knocks(3000);
        a.add(160, 1800, 900, 2);
        a.add(700, 12000, 200, 200);
        CHECK(ms(a.trim().start) > 697.0f);
    }
    SECTION("a softer first hit is the start all the same") {
        FakeTake a(1300);
        a.knocks(2500);
        a.add(313, 5000, 400, 12);
        for (const float at : {488.0f, 860.0f, 1060.0f}) a.add(at, 18000, 300, 20);
        CHECK(ms(a.trim().start) > 310.0f);
        CHECK(ms(a.trim().start) <= 313.0f);
    }
    SECTION("lips that part before a voice are not its start") {
        FakeTake a(1000);
        a.add(300, 1500, 900, 2);
        a.add(350, 9000, 150, 300, 15);
        CHECK(ms(a.trim().start) > 335.0f);
        CHECK(ms(a.trim().start) < 355.0f);
    }
    SECTION("the release goes when it has died away before the end, too") {
        FakeTake a(930);
        a.add(345, 9000, 150, 200, 20);
        a.add(890, 5000, 300, 6);
        CHECK(ms(a.trim().end) < 891.0f);
        CHECK(ms(a.trim().end) > 800.0f);
    }
    SECTION("played at once, it is all there") {
        FakeTake a(600);
        a.add(2, 14000, 120, 90);
        const Trim t = a.trim();
        CHECK(ms(t.start) < 2.1f);
        CHECK(ms(t.end) > 250.0f);
    }
    SECTION("nothing but the room, or one even sound: as it is") {
        const FakeTake quiet(700);
        CHECK((quiet.trim().start == 0 && quiet.trim().end == quiet.d.size()));
        FakeTake pad(700);
        pad.add(0, 8000, 220, 100000);
        CHECK(pad.trim().start < 100);
        CHECK(ms(pad.trim().end) > 690.0f);
    }
    SECTION("the shortest there can be") {
        for (const int n : {1, 20, 60, 120, 300}) {
            FakeTake a(n);
            a.add(0, 9000, 300, 30);
            const Trim t = a.trim();
            CHECK(t.start < t.end);
            CHECK(t.end <= a.d.size());
        }
    }
}

TEST_CASE("trimTake: the silence round a hit goes, and it is as loud as it can be", "[beatflow]") {
    std::vector<int16_t> d(44100, 5);
    for (int i = 0; i < 4000; ++i) d[(size_t)(20000 + i)] = (int16_t)(6000 * std::sin(i * 0.1) * std::exp(-i / 900.0));
    Peaks p;
    p.begin(44100, 44100, 64);
    p.add(d.data(), 44100, 1);
    const Trim t = trimTake(p);
    CHECK(t.start <= 20000);
    CHECK(t.start > 19700);
    CHECK(t.end >= 23500);
    CHECK(t.end < 26000);
    CHECK(std::fabs(t.gain - 29200.0f / 5890.0f) < 0.2f);
}

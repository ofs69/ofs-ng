#include "Core/OverlaySettings.h"
#include "Core/ScriptAxisAction.h"
#include "Core/TimeGrid.h"
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <string>

using ofs::snapAuthoredTime;
using ofs::TimeGrid;

namespace {

// The rates a script is realistically authored against, NTSC ones as their exact rationals (container
// fps reports 29.97002997…, not 29.97).
constexpr double kRates[] = {
    24000.0 / 1001.0, 24.0, 25.0, 30000.0 / 1001.0, 30.0, 50.0, 60000.0 / 1001.0, 60.0, 120.0, 240.0};

constexpr double kThreeHours = 3.0 * 60.0 * 60.0;
constexpr double kExact = 1e-9;

} // namespace

// Every frame of a three-hour video, at every common rate, must survive the round trip an authored point
// takes: snapped onto the frame, then rounded to the whole millisecond a funscript stores. The rounded
// time has to stay on its own frame, re-snapping must not move it on disk, and a frame step from it must
// move exactly one frame. The last is the trap: 33 ms (frame 1 at 30 fps, stored) is below the 33.333 ms
// line, so plain floor() arithmetic would call it frame 0 and "next frame" would land back on frame 1.
TEST_CASE("Frame grid: every millisecond-stored frame time stays on its frame for hours of video") {
    for (const double fps : kRates) {
        CAPTURE(fps);
        const TimeGrid g = TimeGrid::frames(fps);
        const auto frameCount = static_cast<int64_t>(kThreeHours * fps);

        int64_t failures = 0;
        int64_t firstFailure = -1;
        for (int64_t k = 0; k < frameCount; ++k) {
            const double line = g.lineTime(k);
            const double stored = snapAuthoredTime(g.snap(line));
            const bool ok = g.nearestIndex(stored) == k && g.isOnLine(stored) &&
                            std::abs(g.snap(stored) - line) < kExact && snapAuthoredTime(g.snap(stored)) == stored &&
                            std::abs(g.step(stored, +1, 1) - g.lineTime(k + 1)) < kExact &&
                            (k == 0 || std::abs(g.step(stored, -1, 1) - g.lineTime(k - 1)) < kExact);
            if (!ok) {
                if (firstFailure < 0)
                    firstFailure = k;
                ++failures;
            }
        }
        CAPTURE(firstFailure);
        CHECK(failures == 0);
    }
}

TEST_CASE("Frame grid: line times and snapping") {
    const TimeGrid g = TimeGrid::frames(30.0);
    CHECK(g.interval == doctest::Approx(1.0 / 30.0));
    CHECK(g.lineTime(0) == doctest::Approx(0.0));
    CHECK(g.lineTime(30) == doctest::Approx(1.0));

    CHECK(g.snap(0.010) == doctest::Approx(0.0));        // nearer frame 0
    CHECK(g.snap(0.020) == doctest::Approx(1.0 / 30.0)); // nearer frame 1
    CHECK(g.snap(1.0) == doctest::Approx(1.0));
    CHECK(g.snap(-0.5) == doctest::Approx(0.0)); // never before the start of the media

    CHECK(g.isOnLine(1.0 / 30.0));
    CHECK(g.isOnLine(0.033)); // the millisecond-stored copy of frame 1
    CHECK_FALSE(g.isOnLine(0.020));
}

TEST_CASE("Frame grid: stepping from between lines lands on the adjacent line, not one interval on") {
    const TimeGrid g = TimeGrid::frames(30.0);
    const double between = 0.050; // between frame 1 (33.3 ms) and frame 2 (66.7 ms)

    CHECK(g.step(between, +1, 1) == doctest::Approx(2.0 / 30.0));
    CHECK(g.step(between, -1, 1) == doctest::Approx(1.0 / 30.0));
    CHECK(g.step(between, +1, 3) == doctest::Approx(4.0 / 30.0));
    CHECK(g.step(between, -1, 2) == doctest::Approx(0.0));
}

TEST_CASE("Frame grid: repeated steps count from the line the time is on") {
    const TimeGrid g = TimeGrid::frames(30.0);
    // Just below frame 10 (the millisecond-stored copy) and just above it are both "on" frame 10.
    const double below = std::floor(g.lineTime(10) * 1000.0) / 1000.0;
    const double above = g.lineTime(10) + 0.0004;
    CHECK(g.step(below, +1, 3) == doctest::Approx(g.lineTime(13)));
    CHECK(g.step(above, +1, 3) == doctest::Approx(g.lineTime(13)));
    CHECK(g.step(below, -1, 3) == doctest::Approx(g.lineTime(7)));
    CHECK(g.step(above, -1, 3) == doctest::Approx(g.lineTime(7)));
    CHECK(g.step(g.lineTime(10), +1, 0) == doctest::Approx(g.lineTime(11))); // reps < 1 counts as one
}

TEST_CASE("Frame grid: stepping back never goes before time zero") {
    const TimeGrid g = TimeGrid::frames(30.0);
    CHECK(g.step(0.0, -1, 1) == doctest::Approx(0.0));
    CHECK(g.step(g.lineTime(2), -1, 5) == doctest::Approx(0.0));
}

TEST_CASE("Grid origin shifts every line") {
    const TimeGrid g{.interval = 0.5, .origin = 0.25};
    CHECK(g.lineTime(0) == doctest::Approx(0.25));
    CHECK(g.lineTime(-1) == doctest::Approx(-0.25));
    CHECK(g.snap(0.6) == doctest::Approx(0.75));
    CHECK(g.snap(0.1) == doctest::Approx(0.25));
    // The nearest line is before zero; snap takes the first line at or after it instead.
    CHECK(g.snap(0.0) == doctest::Approx(0.25));
    CHECK(g.step(0.25, +1, 1) == doctest::Approx(0.75));
    CHECK(g.step(0.5, -1, 1) == doctest::Approx(0.25));
}

TEST_CASE("On-line tolerance stays well inside the grid spacing") {
    // Wide enough to absorb the half-millisecond rounding of a stored time, narrow enough that two lines
    // never both claim a time, at every supported rate up to the overlay's 240 fps ceiling.
    for (const double fps : kRates) {
        CAPTURE(fps);
        const TimeGrid g = TimeGrid::frames(fps);
        CHECK(g.tolerance() > ofs::kActionTimeStep / 2.0);
        CHECK(g.tolerance() < g.interval / 2.0);
    }
    const TimeGrid fine{.interval = 0.002};
    CHECK(fine.tolerance() < fine.interval / 2.0);
}

TEST_CASE("Tempo grid follows the overlay's beat subdivision and offset") {
    ofs::OverlayState s;
    s.overlay = ofs::ScriptingOverlay::Tempo;
    s.tempoBpm = 120.0f;     // 0.5 s per beat
    s.tempoMeasureIndex = 2; // 1/4: one line per beat
    s.tempoOffsetSeconds = 0.1f;

    const TimeGrid g = ofs::tempoGrid(s);
    CHECK(g.interval == doctest::Approx(0.5));
    CHECK(g.origin == doctest::Approx(0.1));
    CHECK(g.snap(0.55) == doctest::Approx(0.6));
}

TEST_CASE("Frame overlay rate follows the video unless set to a custom rate") {
    ofs::OverlayState s;
    CHECK(s.frameFpsSource == ofs::FrameFpsSource::Video); // new projects follow the video
    s.frameFps = 30.0f;

    CHECK(ofs::effectiveFrameFps(s, 60000.0 / 1001.0) == doctest::Approx(60000.0 / 1001.0).epsilon(1e-12));
    CHECK(ofs::effectiveFrameFps(s, 0.0) == doctest::Approx(30.0)); // no media (or rate unknown) yet
    CHECK(ofs::stepTime(s, 60.0) == doctest::Approx(1.0 / 60.0));

    s.frameFpsSource = ofs::FrameFpsSource::Custom;
    CHECK(ofs::effectiveFrameFps(s, 60.0) == doctest::Approx(30.0));
    CHECK(ofs::stepTime(s, 60.0) == doctest::Approx(1.0 / 30.0));

    s.overlay = ofs::ScriptingOverlay::Tempo;
    s.tempoBpm = 120.0f;
    s.tempoMeasureIndex = 2;
    CHECK(ofs::stepTime(s, 60.0) == doctest::Approx(0.5)); // the tempo grid ignores the frame rate
}

TEST_CASE("Frame overlay rate keeps full precision from the video") {
    // The custom field is a float; the video's rate must not round-trip through it, or a long video
    // drifts off its real frames (29.97f vs 30000/1001 is ~3.6 ms apart after an hour).
    ofs::OverlayState s;
    const double ntsc = 30000.0 / 1001.0;
    const TimeGrid g = TimeGrid::frames(ofs::effectiveFrameFps(s, ntsc));
    CHECK(g.lineTime(107892) == doctest::Approx(107892.0 * 1001.0 / 30000.0).epsilon(1e-12));
}

TEST_CASE("Overlay grid is the frame grid or the tempo grid, whichever overlay is active") {
    ofs::OverlayState s;
    s.frameFps = 30.0f;
    const TimeGrid frames = ofs::overlayGrid(s, 60.0);
    CHECK(frames.interval == doctest::Approx(1.0 / 60.0));
    CHECK(frames.origin == doctest::Approx(0.0));

    s.overlay = ofs::ScriptingOverlay::Tempo;
    s.tempoBpm = 120.0f;
    s.tempoMeasureIndex = 2;
    s.tempoOffsetSeconds = 0.1f;
    const TimeGrid beats = ofs::overlayGrid(s, 60.0);
    CHECK(beats.interval == doctest::Approx(0.5));
    CHECK(beats.origin == doctest::Approx(0.1));
}

TEST_CASE("Last line before / first line after a time skip the line the time is on") {
    const TimeGrid g = TimeGrid::frames(30.0);
    // A point stored on frame 10 (millisecond-rounded): the free lines either side are frames 9 and 11.
    const double onTen = std::floor(g.lineTime(10) * 1000.0) / 1000.0;
    CHECK(g.lastLineBefore(onTen) == doctest::Approx(g.lineTime(9)));
    CHECK(g.firstLineAfter(onTen) == doctest::Approx(g.lineTime(11)));
    // Between lines: the adjacent lines themselves.
    CHECK(g.lastLineBefore(0.35) == doctest::Approx(g.lineTime(10)));
    CHECK(g.firstLineAfter(0.35) == doctest::Approx(g.lineTime(11)));
}

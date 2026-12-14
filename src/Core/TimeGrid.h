#pragma once

#include "Core/ScriptAxisAction.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ofs {

// A regular grid of time lines: line k sits at origin + k * interval. It is the one implementation of
// snapping and stepping for both the frame grid (a video's frame boundaries) and the tempo grid (beat
// subdivisions), so the two can never disagree about where a line is.
//
// "On a line" is decided with a tolerance, not exactly. An authored action is stored on the whole-
// millisecond grid (snapAuthoredTime), so a point placed on frame 1 at 30 fps (33.333 ms) is saved as
// 33 ms, below its line. Exact floor() arithmetic would put it on frame 0, and "next frame" from it would
// land back on the frame it already sits on.
struct TimeGrid {
    double interval = 0.0; // seconds between lines; must be > 0
    double origin = 0.0;   // time of line 0

    static TimeGrid frames(double fps, double origin = 0.0) { return {.interval = 1.0 / fps, .origin = origin}; }

    // How far from a line a time may be and still count as on it: a full millisecond, so it covers the
    // half-millisecond rounding of a stored time with margin, capped well inside the spacing so two
    // lines can never both claim a time on a very fine grid.
    [[nodiscard]] double tolerance() const { return std::min(kActionTimeStep, interval / 4.0); }

    [[nodiscard]] double lineTime(int64_t index) const { return origin + static_cast<double>(index) * interval; }

    [[nodiscard]] int64_t nearestIndex(double t) const { return std::llround((t - origin) / interval); }

    [[nodiscard]] bool isOnLine(double t) const { return std::abs(t - lineTime(nearestIndex(t))) <= tolerance(); }

    // The nearest line, or the first line at or after time 0 when the nearest one lies before it.
    [[nodiscard]] double snap(double t) const {
        int64_t index = nearestIndex(t);
        if (lineTime(index) < 0.0)
            index = static_cast<int64_t>(std::ceil(-origin / interval));
        return std::max(0.0, lineTime(index));
    }

    // The nearest line strictly before / after `t`, skipping the line `t` is on (within tolerance): the
    // free lines either side of an action sitting at `t`.
    [[nodiscard]] double lastLineBefore(double t) const {
        return lineTime(static_cast<int64_t>(std::ceil((t - tolerance() - origin) / interval)) - 1);
    }
    [[nodiscard]] double firstLineAfter(double t) const {
        return lineTime(static_cast<int64_t>(std::floor((t + tolerance() - origin) / interval)) + 1);
    }

    // `reps` lines away in the sign of `direction`. From a time on a line, counting starts at that line;
    // from between lines, the first step lands on the adjacent line in the step direction. Never returns
    // a time before 0.
    [[nodiscard]] double step(double t, int direction, int reps) const {
        const int64_t n = std::max(1, reps);
        int64_t target = 0;
        if (isOnLine(t)) {
            target = nearestIndex(t) + (direction >= 0 ? n : -n);
        } else {
            const double pos = (t - origin) / interval;
            target =
                direction >= 0 ? static_cast<int64_t>(std::floor(pos)) + n : static_cast<int64_t>(std::ceil(pos)) - n;
        }
        return std::max(0.0, lineTime(target));
    }
};

} // namespace ofs

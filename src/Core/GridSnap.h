#pragma once

#include "Core/OverlaySettings.h"
#include "Core/ScriptProject.h"
#include "Core/StandardAxis.h"
#include "Core/TimeGrid.h"

#include <algorithm>
#include <iterator>
#include <optional>

namespace ofs {

// The grid that user-picked times snap to — the active overlay's frame or tempo lines — or nullopt when
// snapping is off (AppSettings::snapToGrid). Only coordinates a person picks go through these helpers: the
// edit, navigation and playhead seams call them, never the mutation handlers that also apply generated
// actions.
inline std::optional<TimeGrid> pickedTimeGrid(const ScriptProject &project, bool snapToGrid) {
    if (!snapToGrid)
        return std::nullopt;
    return overlayGrid(project.overlay, project.playback.videoFps);
}

// The playhead as a picked time: the target of "add a point / move a point to the playhead". The cursor
// can sit between lines (a scrub, a pan, playback), so it is snapped like any other pick.
inline double pickedPlayheadTime(const ScriptProject &project, bool snapToGrid) {
    const double t = project.playback.cursorPos;
    if (const auto grid = pickedTimeGrid(project, snapToGrid))
        return grid->snap(t);
    return t;
}

// Where a point dragged from `fromTime` to `toTime` on `axis` lands. A move that keeps the point's time
// changes only its position and is left alone. Otherwise the destination snaps to the grid, bounded by
// the last free line on each side: the data layer stops a point 1 ms short of a neighbour, which would
// leave it between lines. With no free line between the neighbours the point keeps its time.
//
// The timeline predicts the landing with this same function: a point is addressed by its time, so the
// drag must know where its point went to name it again on the next frame.
inline double pickedMoveTime(const ScriptProject &project, bool snapToGrid, StandardAxis axis, double fromTime,
                             double toTime) {
    const auto grid = pickedTimeGrid(project, snapToGrid);
    if (!grid || toTime == fromTime || axis >= StandardAxis::Count)
        return toTime;
    const double snapped = grid->snap(toTime);
    const auto &actions = project.axes[static_cast<size_t>(axis)].actions;
    const auto it = actions.find(ScriptAxisAction{fromTime, 0});
    if (it == actions.end())
        return snapped;
    const auto next = std::next(it);
    const double lo = it == actions.begin() ? grid->snap(0.0) : grid->firstLineAfter(std::prev(it)->at);
    const double hi = next == actions.end() ? std::max(lo, snapped) : grid->lastLineBefore(next->at);
    return lo > hi ? fromTime : std::clamp(snapped, lo, hi);
}

} // namespace ofs

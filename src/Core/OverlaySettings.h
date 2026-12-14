#pragma once

#include "Core/TimeGrid.h"

#include <algorithm>
#include <cstdint>
#include <nlohmann/json_fwd.hpp>

namespace ofs {

enum class ScriptingOverlay : int32_t {
    Frame,
    Tempo,
};

inline constexpr int kTempoSubdivisionCount = 10;

// Beats per grid line for each snap subdivision (4 beats == one 4/4 measure). beatTime =
// (60 / bpm) * kTempoBeatMultiples[i]; a measure (downbeat) line falls every
// (4 / kTempoBeatMultiples[i]) grid lines. Order must match kTempoSubdivisionNames and the
// AppCol_TempoLine0..9 theme slots.
inline constexpr float kTempoBeatMultiples[kTempoSubdivisionCount] = {
    4.f * 1.f,          4.f * (1.f / 2.f),  4.f * (1.f / 4.f),  4.f * (1.f / 8.f),  4.f * (1.f / 12.f),
    4.f * (1.f / 16.f), 4.f * (1.f / 24.f), 4.f * (1.f / 32.f), 4.f * (1.f / 48.f), 4.f * (1.f / 64.f),
};

inline constexpr const char *kTempoSubdivisionNames[kTempoSubdivisionCount] = {
    "1/1 (measure)", "1/2", "1/4", "1/8", "1/12", "1/16", "1/24", "1/32", "1/48", "1/64",
};

// Where the Frame overlay takes its rate from: the loaded video's own frame rate, or the project's
// `frameFps`. Persisted by name; see effectiveFrameFps for the fallback when no video rate is known.
enum class FrameFpsSource : int32_t {
    Video,
    Custom,
};

struct OverlayState {
    ScriptingOverlay overlay = ScriptingOverlay::Frame;

    // Frame Overlay Settings
    FrameFpsSource frameFpsSource = FrameFpsSource::Video;
    float frameFps = 30.0f; // the Custom rate, and the fallback while no video rate is known

    // Tempo Overlay Settings
    float tempoBpm = 120.0f;
    float tempoOffsetSeconds = 0.0f; // phase-shift the whole beat grid to align beat 1 with the music
    int tempoMeasureIndex = 2;       // index into kTempoBeatMultiples; default 1/4 (one grid line per beat)
};

// Seconds per tempo grid line, honoring the measure subdivision. The single source of truth for the
// beat duration (the time-nudge step, the Frame navigator channel, and the tempo grid all derive from it).
inline double tempoBeatTime(const OverlayState &s) {
    const int mi = std::clamp(s.tempoMeasureIndex, 0, kTempoSubdivisionCount - 1);
    return (60.0 / static_cast<double>(s.tempoBpm)) * kTempoBeatMultiples[mi];
}

// The tempo overlay's lines: one per beat subdivision, phase-shifted by the beat offset.
inline TimeGrid tempoGrid(const OverlayState &s) {
    return {.interval = tempoBeatTime(s), .origin = static_cast<double>(s.tempoOffsetSeconds)};
}

// The Frame overlay's rate in frames per second. `videoFps` is the loaded media's rate at full precision
// (ScriptProject::playback.videoFps; 0 while no media is loaded or its rate is unknown). Following the
// video uses that value directly rather than the float `frameFps`, so an NTSC rate stays exact
// (30000/1001) and the grid doesn't drift off the real frames over a long video.
inline double effectiveFrameFps(const OverlayState &s, double videoFps) {
    if (s.frameFpsSource == FrameFpsSource::Video && videoFps > 0.0)
        return videoFps;
    return s.frameFps > 0.0f ? static_cast<double>(s.frameFps) : 30.0;
}

// The active overlay's lines: frame boundaries at the effective frame rate, or the tempo grid. This is
// the grid user-picked times snap to.
inline TimeGrid overlayGrid(const OverlayState &s, double videoFps) {
    if (s.overlay == ScriptingOverlay::Tempo)
        return tempoGrid(s);
    return TimeGrid::frames(effectiveFrameFps(s, videoFps));
}

// Seconds one move/step travels under the active overlay: a frame interval, or a tempo beat. This is the
// unit a multi-point time-nudge (MoveSelectionTime) shifts the selection by. Stepping the playhead, and
// nudging a single point with grid snapping on, move from line to line of overlayGrid() instead.
inline double stepTime(const OverlayState &s, double videoFps) {
    switch (s.overlay) {
    case ScriptingOverlay::Frame:
        return 1.0 / effectiveFrameFps(s, videoFps);
    case ScriptingOverlay::Tempo:
        return tempoBeatTime(s);
    }
    return 1.0 / effectiveFrameFps(s, videoFps); // unreachable (enum is exhaustive); matches Frame default
}

void to_json(nlohmann::json &j, const OverlayState &s);
void from_json(const nlohmann::json &j, OverlayState &s);

} // namespace ofs

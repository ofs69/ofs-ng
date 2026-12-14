#include "Services/NavigatorRouter.h"

#include "Core/EventQueue.h"
#include "Core/Events.h"
#include "Core/GridSnap.h"
#include "Core/IntentEvents.h"
#include "Core/OverlaySettings.h"
#include "Core/ProjectLifecycleEvents.h"
#include "Core/ScriptProject.h"
#include "Format/AppSettings.h"
#include "Services/ModeLifecycle.h"
#include "Services/NavigatorRegistry.h"
#include "Services/PluginApi.h"
#include "Services/PluginEvents.h"
#include "Util/Log.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <optional>
#include <utility>

namespace ofs {

namespace {
// Time-equality tolerance (seconds) for action stepping: treat the caret as "on" an action within this
// slop so a step always moves off it rather than landing back on the current position.
constexpr double kStepEpsilon = 0.001;

// Frame channel: turn a Step into an absolute target by deferring to the current overlay. Always lands
// somewhere, so it returns a value. The tempo grid is always stepped line to line; the frame grid is too
// when snapping is on, and otherwise moves one frame interval from wherever the cursor is.
double resolveFrameStep(const ScriptProject &project, const StepRequestEvent &event, bool snap) {
    const auto &modeState = project.overlay;
    const double currentTime = project.playback.cursorPos;
    const int direction = static_cast<int>(event.direction);
    const int reps = std::max(1, event.reps);
    const TimeGrid grid = overlayGrid(modeState, project.playback.videoFps);
    if (snap || modeState.overlay == ScriptingOverlay::Tempo)
        return grid.step(currentTime, direction, reps);
    return std::max(0.0, currentTime + static_cast<double>(direction * reps) * grid.interval);
}

// Action channel: step to the reps-th adjacent action on the active axis. nullopt when there is no such
// action (empty axis / already at the end).
std::optional<double> resolveActionStep(const ScriptProject &project, const StepRequestEvent &event) {
    if (project.state.activeAxis >= StandardAxis::Count)
        return std::nullopt;
    const auto &axis = project.axes[static_cast<size_t>(project.state.activeAxis)];
    if (axis.actions.empty())
        return std::nullopt;

    const int reps = std::max(1, event.reps);
    if (event.direction == StepDirection::Forward) {
        auto it = axis.actions.upperBound(ScriptAxisAction{project.playback.cursorPos, 0});
        if (it == axis.actions.end())
            return std::nullopt;
        for (int k = 1; k < reps && std::next(it) != axis.actions.end(); ++k)
            ++it;
        return it->at;
    }
    auto it = axis.actions.lowerBound(ScriptAxisAction{project.playback.cursorPos - kStepEpsilon, 0});
    if (it == axis.actions.begin())
        return std::nullopt;
    --it;
    for (int k = 1; k < reps && it != axis.actions.begin(); ++k)
        --it;
    return it->at;
}

// ActionAllAxes channel: step to the single nearest adjacent action across every axis (reps ignored — a
// single nearest-across-axes step). Returns the landed time and the axis that owns it, so the caller can
// activate that axis. nullopt when no axis has an action in the step direction.
std::optional<std::pair<double, StandardAxis>> resolveActionStepAllAxes(const ScriptProject &project,
                                                                        const StepRequestEvent &event) {
    const double currentTime = project.playback.cursorPos;
    StandardAxis bestAxis = StandardAxis::Count;
    if (event.direction == StepDirection::Forward) {
        double best = std::numeric_limits<double>::max();
        for (size_t i = 0; i < kStandardAxisCount; ++i) {
            auto it = project.axes[i].actions.upperBound(ScriptAxisAction{currentTime, 0});
            if (it != project.axes[i].actions.end() && it->at < best) {
                best = it->at;
                bestAxis = static_cast<StandardAxis>(i);
            }
        }
        if (bestAxis == StandardAxis::Count)
            return std::nullopt;
        return std::pair{best, bestAxis};
    }
    double best = -1.0;
    for (size_t i = 0; i < kStandardAxisCount; ++i) {
        auto it = project.axes[i].actions.lowerBound(ScriptAxisAction{currentTime - kStepEpsilon, 0});
        if (it != project.axes[i].actions.begin()) {
            --it;
            if (it->at > best) {
                best = it->at;
                bestAxis = static_cast<StandardAxis>(i);
            }
        }
    }
    if (bestAxis == StandardAxis::Count)
        return std::nullopt;
    return std::pair{best, bestAxis};
}

// The native navigator (follow-overlay): dispatch a Step to its channel's built-in resolution. Returns
// the landed time and the axis to activate. Frame/Action stepping keeps the active axis; ActionAllAxes
// lands on whichever axis owns the nearest action and reports it, so the caller can switch to it.
std::optional<std::pair<double, StandardAxis>> resolveNativeStep(const ScriptProject &project,
                                                                 const StepRequestEvent &event, bool snap) {
    const StandardAxis active = project.state.activeAxis;
    switch (event.granularity) {
    case StepGranularity::Frame:
        return std::pair{resolveFrameStep(project, event, snap), active};
    case StepGranularity::Action:
        if (const auto t = resolveActionStep(project, event))
            return std::pair{*t, active};
        return std::nullopt;
    case StepGranularity::ActionAllAxes:
        return resolveActionStepAllAxes(project, event); // already (time, owning axis)
    }
    return std::nullopt;
}

// Push the resolved Seek, and — when the step switches axes — an AxisSelectedEvent. Shared by the native
// resolution and a plugin navigator's Seek so both express "seek (and maybe activate an axis)" through
// one path. A multi-axis step lands on the axis owning the nearest action and activates it, so the user
// keeps editing the script they just stepped onto. onAxisSelected ignores an off-panel/out-of-range axis
// defensively, but skip the redundant event when the step stays on the active axis.
void pushSeek(EventQueue &eq, StandardAxis activeAxis, double time, StandardAxis axis) {
    eq.push(SeekEvent{std::max(0.0, time)});
    if (axis != activeAxis && axis < StandardAxis::Count)
        eq.push(AxisSelectedEvent{axis});
}
} // namespace

NavigatorRouter::NavigatorRouter(ScriptProject &project, EventQueue &eq, NavigatorRegistry &registry,
                                 const AppSettings &settings)
    : project(project), eq(eq), registry(registry), settings(settings) {
    eq.on<StepRequestEvent>([this](const StepRequestEvent &e) { onStepRequest(e); });
    eq.on<SeekRequestEvent>([this](const SeekRequestEvent &e) { onSeekRequest(e); });
    eq.on<SetActiveNavigatorEvent>([this](const SetActiveNavigatorEvent &e) { onSetActiveNavigator(e); });
    eq.on<RegisterNavigatorEvent>([this](const RegisterNavigatorEvent &e) { onRegisterNavigator(e); });
    eq.on<UnregisterNavigatorsEvent>([this](const UnregisterNavigatorsEvent &e) { onUnregisterNavigators(e); });
    eq.on<LoadProjectEvent>([this](const LoadProjectEvent &e) { onProjectLoaded(e); });
}

void NavigatorRouter::pushNativeStep(const StepRequestEvent &event) {
    if (const auto r = resolveNativeStep(project, event, settings.snapToGrid))
        pushSeek(eq, project.state.activeAxis, r->first, r->second);
}

void NavigatorRouter::onStepRequest(const StepRequestEvent &event) {
    // The native follow-overlay navigator (and an unknown active id — a weak reference whose plugin has
    // gone) resolves through the built-in channel resolution. A plugin navigator resolves the Step
    // itself, or Passes a granularity it doesn't redefine back to the native resolution.
    const NavigatorEntry *nav = registry.find(project.activeNavigator);
    if (nav == nullptr || nav->onStep == nullptr) {
        pushNativeStep(event);
        return;
    }

    // Pre-seed the result axis with the current active axis so a navigator that only seeks (never touches
    // axis) leaves the active axis as-is; a navigator overwrites axis only to *switch* axes.
    const StandardAxis activeAxis = project.state.activeAxis;
    const OfsNavIntent step{.direction = static_cast<int>(event.direction),
                            .reps = std::max(1, event.reps),
                            .time = 0.0,
                            .granularity = static_cast<int>(event.granularity),
                            .axis = static_cast<int>(activeAxis)};
    OfsNavIntent out{.axis = static_cast<int>(activeAxis)};
    switch (nav->onStep(nav->userData, &step, &out)) {
    case OfsNavResultSeek:
        // Nav.Seek(time) → seek; Nav.Seek(time, axis) → also switch axes, reproducing the native
        // ActionAllAxes step through the same path.
        pushSeek(eq, activeAxis, out.time, static_cast<StandardAxis>(out.axis));
        break;
    case OfsNavResultPass:
        // The navigator declined this granularity; fall back to the native resolution for it.
        pushNativeStep(event);
        break;
    case OfsNavResultNone:
    default:
        break; // Nav.None → no movement
    }
}

void NavigatorRouter::onSeekRequest(const SeekRequestEvent &event) {
    double time = std::max(0.0, event.time);
    if (const auto grid = pickedTimeGrid(project, settings.snapToGrid))
        time = grid->snap(time);
    eq.push(SeekEvent{time});
}

void NavigatorRouter::onSetActiveNavigator(const SetActiveNavigatorEvent &event) {
    // The footer selector is the only writer of activeNavigator/storedNavigator (see ModeLifecycle.h).
    mode_lifecycle::setActive(registry, project.activeNavigator, project.storedNavigator, event.id);
}

void NavigatorRouter::onRegisterNavigator(const RegisterNavigatorEvent &event) {
    // Sole owner of the registry's plugin entries: publish the navigator so the footer lists it.
    // Registration never activates it (no plugin-callable setter), except to restore the authored
    // selection a project-load fallback left on native — see mode_lifecycle::onEntryRegistered.
    registry.add(event.entry);
    mode_lifecycle::onEntryRegistered(registry, project.activeNavigator, project.storedNavigator, event.entry.id);
}

void NavigatorRouter::onUnregisterNavigators(const UnregisterNavigatorsEvent &event) {
    mode_lifecycle::unregisterPlugin(registry, project.activeNavigator, event.pluginName, kFollowOverlayNavigatorId);
}

void NavigatorRouter::onProjectLoaded(const LoadProjectEvent &) {
    mode_lifecycle::onProjectLoaded(registry, project.activeNavigator, project.storedNavigator,
                                    kFollowOverlayNavigatorId, "Navigator");
}

} // namespace ofs

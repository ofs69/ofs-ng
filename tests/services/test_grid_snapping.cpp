// Grid snapping of user-picked times. With AppSettings::snapToGrid on (the default) the EditIntentRouter
// snaps the coordinates a person picks — an added point, a drag destination, a nudge, a paste anchor, the
// playhead an add resolves to — onto the active overlay grid before any edit mode sees them. Everything a
// program generates keeps its exact time: plugin commits, baked graph output, and the points a plugin
// edit mode adds of its own. These tests pin both halves of that contract.

#include "Core/Events.h"
#include "Core/IntentEvents.h"
#include "Core/OverlaySettings.h"
#include "Core/ScriptAxisAction.h"
#include "Core/StandardAxis.h"
#include "Core/VectorSet.h"
#include "Format/AppSettings.h"
#include "Services/EditIntentRouter.h"
#include "Services/EditModeRegistry.h"
#include "Services/EffectRegistry.h"
#include "Services/JobSystem.h"
#include "Services/PluginApi.h"
#include "Services/PluginEvents.h"
#include "Services/ProjectManager.h"
#include "Services/UndoSystem.h"
#include "helpers/EventCapture.h"
#include "helpers/TestProject.h"
#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using namespace ofs;
using ofs::test::TestProject;

namespace {

constexpr StandardAxis L0 = StandardAxis::L0;
constexpr StandardAxis R0 = StandardAxis::R0;

// Frame n of a 30 fps grid as a script stores it (whole milliseconds).
double frame30(int n) {
    return snapAuthoredTime(static_cast<double>(n) / 30.0);
}

struct SnapFixture {
    TestProject tp;
    AppSettings appSettings;
    JobSystem jobSystem;
    EffectRegistryState effectReg;
    ExportMemory exportMemory;
    UndoSystem undo; // before pm: its snapshot handlers must register first
    ProjectManager pm;
    EditModeRegistry editReg;
    EditIntentRouter edit;
    test::EventCapture<NotifyEvent> toasts;

    SnapFixture()
        : undo(tp.project, tp.eq), pm(tp.project, tp.eq, appSettings, exportMemory, jobSystem, effectReg),
          edit(tp.project, tp.eq, editReg, appSettings) {
        appSettings.autoBackupEnabled = false;
        toasts.attach(tp.eq);
        tp.eq.freeze();
        jobSystem.start();
        tp.project.state.activeAxis = L0;
        tp.project.axes[static_cast<size_t>(L0)].showInStrip = true;
        tp.project.overlay.overlay = ScriptingOverlay::Frame;
        tp.project.overlay.frameFps = 30.0f; // no video loaded: the custom rate is the grid
    }

    AxisState &axis(StandardAxis r = L0) { return tp.project.axes[static_cast<size_t>(r)]; }

    template <class E> void send(E e) {
        tp.eq.push(std::move(e));
        tp.eq.drain();
    }

    void request(EditIntent intent, GesturePhase gesture = GesturePhase::OneShot) {
        send(EditRequestEvent{.intent = intent, .gesture = gesture});
    }

    void seed(std::initializer_list<ScriptAxisAction> acts, StandardAxis r = L0) {
        tp.project.mutate(
            r,
            [&](AxisState &a) {
                for (const auto &x : acts)
                    a.actions.insert(x);
            },
            tp.eq);
        tp.eq.drain();
    }

    void select(std::initializer_list<ScriptAxisAction> acts, StandardAxis r = L0) {
        VectorSet<ScriptAxisAction> sel;
        for (const auto &x : acts)
            sel.insert(x);
        send(SetAxisSelectionEvent{.axis = r, .selection = sel});
    }

    bool has(double at, StandardAxis r = L0) { return axis(r).actions.contains(ScriptAxisAction{at, 0}); }

    void activateMode(const char *id, OfsEditIntentFn fn, void *userData = nullptr) {
        EditModeEntry mode;
        mode.id = id;
        mode.owningPlugin = "test";
        mode.onEditIntent = fn;
        mode.userData = userData;
        send(RegisterEditModeEvent{mode});
        send(SetActiveEditModeEvent{.id = id});
        REQUIRE(tp.project.activeEditMode == id);
    }
};

// ── Fake plugin edit modes ──────────────────────────────────────────────────────────────────────────

// Records the intent it was consulted with, then passes.
struct Seen {
    bool called = false;
    int kind = -1;
    double time = 0.0;
};
int captureAndPass(void *ud, const OfsEditIntent *in, OfsEmitEdit, void *) {
    auto *s = static_cast<Seen *>(ud);
    s->called = true;
    s->kind = in->kind;
    s->time = in->time;
    return OfsEditPass;
}

// An AddPoint becomes the clicked point plus two generated companions 7.3 ms and 21.1 ms later — times
// no frame grid would produce, standing in for a mode that shapes a stroke around the click.
int addWithCompanions(void *, const OfsEditIntent *in, OfsEmitEdit emit, void *sink) {
    if (in->kind != OfsEditAddPoint)
        return OfsEditPass;
    OfsEditIntent out = *in;
    emit(sink, &out);
    out.time = in->time + 0.0073;
    out.pos = 70;
    emit(sink, &out);
    out.time = in->time + 0.0211;
    out.pos = 30;
    emit(sink, &out);
    return OfsEditReplace;
}

} // namespace

// ── Adding points ──────────────────────────────────────────────────────────────────────────────────

TEST_CASE("Snapping: an added point lands on the nearest frame") {
    SnapFixture f;
    REQUIRE(f.appSettings.snapToGrid);
    f.request({.kind = EditIntentKind::AddPoint, .axis = L0, .time = 1.012, .pos = 40});
    f.request({.kind = EditIntentKind::AddPoint, .axis = L0, .time = 1.020, .pos = 60});
    REQUIRE(f.axis().actions.size() == 2);
    CHECK(f.has(frame30(30))); // 1.012 → frame 30 (1.000)
    CHECK(f.has(frame30(31))); // 1.020 → frame 31 (1.033)
}

TEST_CASE("Snapping off: an added point keeps the picked time") {
    SnapFixture f;
    f.appSettings.snapToGrid = false;
    f.request({.kind = EditIntentKind::AddPoint, .axis = L0, .time = 1.012, .pos = 40});
    CHECK(f.has(1.012));
}

TEST_CASE("Snapping: a point added at the playhead lands on the playhead's nearest frame") {
    SnapFixture f;
    f.tp.project.playback.cursorPos = 2.0123;
    f.request({.kind = EditIntentKind::AddPointAtPlayhead, .pos = 50});
    REQUIRE(f.axis().actions.size() == 1);
    CHECK(f.has(frame30(60)));
}

TEST_CASE("Snapping off: a point added at the playhead lands exactly on the playhead") {
    SnapFixture f;
    f.appSettings.snapToGrid = false;
    f.tp.project.playback.cursorPos = 2.0123;
    f.request({.kind = EditIntentKind::AddPointAtPlayhead, .pos = 50});
    CHECK(f.has(2.012)); // only the millisecond rounding every stored time gets
}

TEST_CASE("Snapping: an added point near an existing point's frame updates that point") {
    SnapFixture f;
    f.seed({{frame30(30), 20}});
    f.request({.kind = EditIntentKind::AddPoint, .axis = L0, .time = 1.008, .pos = 90});
    REQUIRE(f.axis().actions.size() == 1);
    CHECK(f.axis().actions[0].pos == 90);
}

TEST_CASE("Snapping follows the video's frame rate and the tempo grid") {
    SnapFixture f;
    f.send(VideoFpsChangedEvent{60.0});
    f.request({.kind = EditIntentKind::AddPoint, .axis = L0, .time = 1.012, .pos = 40});
    CHECK(f.has(snapAuthoredTime(61.0 / 60.0)));

    f.tp.project.overlay.overlay = ScriptingOverlay::Tempo;
    f.tp.project.overlay.tempoBpm = 120.0f; // 0.5 s beats
    f.tp.project.overlay.tempoMeasureIndex = 2;
    f.request({.kind = EditIntentKind::AddPoint, .axis = L0, .time = 3.2, .pos = 40});
    CHECK(f.has(3.0));
}

TEST_CASE("Snapping: an add on the active axis lands on the same frame across the edit group") {
    SnapFixture f;
    f.axis(R0).showInStrip = true;
    AxisRoles group;
    group.set(static_cast<size_t>(L0));
    group.set(static_cast<size_t>(R0));
    f.send(SetAxisGroupingEvent{.roles = group, .lead = L0});
    REQUIRE(f.tp.project.effectiveEditSet().count() == 2);
    f.request({.kind = EditIntentKind::AddPoint, .axis = L0, .time = 1.012, .pos = 40});
    CHECK(f.has(frame30(30), L0));
    CHECK(f.has(frame30(30), R0));
}

// ── Dragging ───────────────────────────────────────────────────────────────────────────────────────

TEST_CASE("Snapping: a dragged point lands on the nearest frame, wherever it started") {
    SnapFixture f;
    f.seed({{1.0123, 20}, {9.0, 80}}); // an off-grid point (e.g. from a plugin) is grabbed by its real time
    f.request({.kind = EditIntentKind::MovePoint, .axis = L0, .time = 2.0123, .fromTime = 1.0123, .pos = 40},
              GesturePhase::Begin);
    REQUIRE(f.axis().actions.size() == 2);
    CHECK(f.has(frame30(60)));
    CHECK_FALSE(f.has(1.0123));
}

TEST_CASE("Snapping: a drag into a neighbour stops on the last free frame before it") {
    SnapFixture f;
    f.seed({{frame30(30), 20}, {frame30(60), 80}});

    // Forward past the neighbour at frame 60: stops on frame 59, not one millisecond short of it.
    f.request({.kind = EditIntentKind::MovePoint, .axis = L0, .time = 2.3, .fromTime = frame30(30), .pos = 20},
              GesturePhase::Begin);
    CHECK(f.has(frame30(59)));
    CHECK(f.has(frame30(60)));

    // Backward past a neighbour: stops on the first free frame after it.
    f.seed({{frame30(10), 50}});
    f.request({.kind = EditIntentKind::MovePoint, .axis = L0, .time = 0.1, .fromTime = frame30(59), .pos = 20},
              GesturePhase::Begin);
    CHECK(f.has(frame30(11)));
    CHECK(f.axis().actions.size() == 3);
}

TEST_CASE("Snapping: a drag with no free frame before the neighbour keeps its time but takes the position") {
    SnapFixture f;
    f.seed({{frame30(30), 20}, {frame30(31), 80}});
    f.request({.kind = EditIntentKind::MovePoint, .axis = L0, .time = 1.2, .fromTime = frame30(30), .pos = 55},
              GesturePhase::Begin);
    REQUIRE(f.axis().actions.size() == 2);
    CHECK(f.axis().actions[0].at == doctest::Approx(frame30(30)));
    CHECK(f.axis().actions[0].pos == 55);
    CHECK(f.axis().actions[1].pos == 80);
}

// ── Nudging ────────────────────────────────────────────────────────────────────────────────────────

TEST_CASE("Snapping: nudging one point moves it to the adjacent frame line") {
    SnapFixture f;
    f.seed({{1.012, 20}});
    f.select({{1.012, 20}});
    f.request({.kind = EditIntentKind::MoveSelection, .axis = L0, .direction = StepDirection::Forward, .reps = 1});
    CHECK(f.has(frame30(31))); // the next line after 1.012, not 1.012 + 1/30

    f.request({.kind = EditIntentKind::MoveSelection, .axis = L0, .direction = StepDirection::Forward, .reps = 1});
    CHECK(f.has(frame30(32))); // from a stored frame: exactly one frame

    f.request({.kind = EditIntentKind::MoveSelection, .axis = L0, .direction = StepDirection::Backward, .reps = 3});
    CHECK(f.has(frame30(29)));
    CHECK(f.axis().actions.size() == 1);
}

TEST_CASE("Snapping: nudging with nothing selected moves the point nearest the playhead to a frame line") {
    SnapFixture f;
    f.seed({{1.012, 20}, {5.0, 80}});
    f.tp.project.playback.cursorPos = 1.1;
    f.request({.kind = EditIntentKind::MoveSelection, .axis = L0, .direction = StepDirection::Backward, .reps = 1});
    CHECK(f.has(frame30(30)));
    CHECK(f.has(5.0));
}

TEST_CASE("Snapping: nudging several points shifts them together and keeps their spacing") {
    SnapFixture f;
    // A generated pattern between frames: the block moves by whole frames, its shape intact.
    f.seed({{1.012, 20}, {1.0193, 80}, {1.5123, 40}});
    f.select({{1.012, 20}, {1.0193, 80}, {1.5123, 40}});
    f.request({.kind = EditIntentKind::MoveSelection, .axis = L0, .direction = StepDirection::Forward, .reps = 3});
    CHECK(f.has(snapAuthoredTime(1.012 + 0.1)));
    CHECK(f.has(snapAuthoredTime(1.0193 + 0.1)));
    CHECK(f.has(snapAuthoredTime(1.5123 + 0.1)));
}

TEST_CASE("Snapping off: nudging one point moves it by one frame interval") {
    SnapFixture f;
    f.appSettings.snapToGrid = false;
    f.seed({{1.012, 20}});
    f.select({{1.012, 20}});
    f.request({.kind = EditIntentKind::MoveSelection, .axis = L0, .direction = StepDirection::Forward, .reps = 1});
    CHECK(f.has(snapAuthoredTime(1.012 + 1.0 / 30.0)));
}

// ── Pasting and moving to the playhead ─────────────────────────────────────────────────────────────

TEST_CASE("Snapping: a paste anchors on a frame and keeps the clip's internal spacing") {
    SnapFixture f;
    f.seed({{5.0, 10}, {5.2501, 90}});
    f.select({{5.0, 10}, {5.2501, 90}});
    f.send(CopySelectionEvent{});
    f.send(CommitAxisActionsEvent{.axis = L0, .actions = {}});

    f.request({.kind = EditIntentKind::Paste, .time = 10.012});
    CHECK(f.has(frame30(300)));                    // anchor 10.012 → frame 300 (10.000)
    CHECK(f.has(snapAuthoredTime(10.0 + 0.2501))); // spacing kept, not snapped
    f.send(CommitAxisActionsEvent{.axis = L0, .actions = {}});

    f.request({.kind = EditIntentKind::Paste, .time = 0.0, .exact = true}); // at the original times
    CHECK(f.has(5.0));
    CHECK(f.has(5.2501)); // an exact paste restores the clip verbatim
}

TEST_CASE("Snapping: moving a point to the playhead lands it on the playhead's nearest frame") {
    SnapFixture f;
    f.seed({{3.0, 40}});
    f.tp.project.playback.cursorPos = 2.0123;
    f.send(MoveActionToCurrentTimeEvent{.axis = L0});
    CHECK(f.has(frame30(60)));
}

// ── Plugin edit modes ──────────────────────────────────────────────────────────────────────────────

TEST_CASE("Snapping: a plugin edit mode is consulted with the snapped time, and Pass uses it too") {
    SnapFixture f;
    Seen seen;
    f.activateMode("snap.capture", &captureAndPass, &seen);
    f.request({.kind = EditIntentKind::AddPoint, .axis = L0, .time = 1.012, .pos = 40});
    REQUIRE(seen.called);
    CHECK(seen.time == doctest::Approx(1.0));
    CHECK(f.has(frame30(30)));
}

TEST_CASE(
    "A plugin edit mode sees a single-point nudge as a move to the adjacent line, or one step with snapping off") {
    for (const bool snap : {true, false}) {
        CAPTURE(snap);
        SnapFixture f;
        f.appSettings.snapToGrid = snap;
        Seen seen;
        f.activateMode("snap.capture", &captureAndPass, &seen);
        f.seed({{1.012, 20}});
        f.select({{1.012, 20}});
        f.request({.kind = EditIntentKind::MoveSelection, .axis = L0, .direction = StepDirection::Forward, .reps = 1});
        REQUIRE(seen.called);
        CHECK(seen.kind == OfsEditMovePoint);
        CHECK(seen.time == doctest::Approx(snap ? 31.0 / 30.0 : 1.012 + 1.0 / 30.0));
    }
}

TEST_CASE("Snapping: points a plugin edit mode adds of its own keep their exact times") {
    SnapFixture f;
    f.activateMode("snap.companions", &addWithCompanions);
    f.request({.kind = EditIntentKind::AddPoint, .axis = L0, .time = 1.012, .pos = 40});
    REQUIRE(f.axis().actions.size() == 3);
    CHECK(f.has(frame30(30)));                    // the clicked point, snapped
    CHECK(f.has(snapAuthoredTime(1.0 + 0.0073))); // generated: between frames, kept
    CHECK(f.has(snapAuthoredTime(1.0 + 0.0211)));
}

// ── Generated actions are never snapped ────────────────────────────────────────────────────────────

TEST_CASE("Snapping leaves a plugin's committed actions at their exact times") {
    SnapFixture f;
    VectorSet<ScriptAxisAction> generated;
    for (const double t : {1.0123, 1.0191, 1.0457})
        generated.insert({t, 50});
    f.send(CommitAxisActionsEvent{.axis = L0, .actions = generated});
    CHECK(f.has(1.012));
    CHECK(f.has(1.019));
    CHECK(f.has(1.046));
}

TEST_CASE("Snapping leaves baked processing-graph output at its exact times") {
    SnapFixture f;
    f.seed({{0.0, 0}, {10.0, 100}});
    f.send(CreateRegionEvent{.axisRole = L0, .startTime = 2.0, .endTime = 6.0});
    REQUIRE(f.tp.project.regions.size() == 1);
    const int id = f.tp.project.regions[0].id;

    ResolvedActions resolved;
    resolved.actions.insert({3.0123, 33});
    resolved.actions.insert({4.0191, 55});
    f.axis().resolved = resolved;
    f.send(BakeRegionEvent{id});
    CHECK(f.has(3.0123)); // baked output keeps full precision — not even millisecond-rounded
    CHECK(f.has(4.0191));
}

TEST_CASE("Snapping leaves removal by time untouched") {
    SnapFixture f;
    f.seed({{1.012, 20}}); // between frames 30 and 31; removed by its own time, not the nearest frame's
    f.request({.kind = EditIntentKind::RemovePoint, .axis = L0, .time = 1.012});
    CHECK(f.axis().actions.empty());
}

// ── Quantize selection ─────────────────────────────────────────────────────────────────────────────

TEST_CASE("Quantize moves the selected points onto the nearest frame and leaves the rest") {
    SnapFixture f;
    f.seed({{1.012, 20}, {1.519, 80}, {2.0123, 40}});
    f.select({{1.012, 20}, {1.519, 80}});
    f.send(QuantizeSelectionEvent{.axis = L0});

    REQUIRE(f.axis().actions.size() == 3);
    CHECK(f.has(frame30(30)));
    CHECK(f.has(frame30(46)));               // 1.519 → 1.5333
    CHECK(f.has(2.0123));                    // not selected: untouched
    REQUIRE(f.axis().selection.size() == 2); // the selection follows the moved points
    CHECK(f.axis().selection.contains(ScriptAxisAction{frame30(30), 0}));
    CHECK(f.axis().selection.contains(ScriptAxisAction{frame30(46), 0}));
    CHECK(f.toasts.received.empty()); // nothing merged, nothing to report
}

TEST_CASE("Quantize works with snapping off — it is an explicit request") {
    SnapFixture f;
    f.appSettings.snapToGrid = false;
    f.seed({{1.012, 20}});
    f.select({{1.012, 20}});
    f.send(QuantizeSelectionEvent{.axis = L0});
    CHECK(f.has(frame30(30)));
}

TEST_CASE("Quantize follows the tempo grid") {
    SnapFixture f;
    f.tp.project.overlay.overlay = ScriptingOverlay::Tempo;
    f.tp.project.overlay.tempoBpm = 120.0f; // 0.5 s beats
    f.tp.project.overlay.tempoMeasureIndex = 2;
    f.seed({{3.2, 20}, {3.3, 80}});
    f.select({{3.2, 20}, {3.3, 80}});
    f.send(QuantizeSelectionEvent{.axis = L0});
    REQUIRE(f.axis().actions.size() == 2);
    CHECK(f.has(3.0));
    CHECK(f.has(3.5));
}

TEST_CASE("Quantize keeps the point closest to a line when several land on it, and reports the merge") {
    SnapFixture f;
    // 1.005 and 1.012 both round to frame 30; 1.005 is closer. 1.040 alone goes to frame 31.
    f.seed({{1.005, 20}, {1.012, 90}, {1.040, 50}});
    f.select({{1.005, 20}, {1.012, 90}, {1.040, 50}});
    f.send(QuantizeSelectionEvent{.axis = L0});

    REQUIRE(f.axis().actions.size() == 2);
    REQUIRE(f.has(frame30(30)));
    CHECK(f.axis().actions[0].pos == 20); // the closer point's position survives
    CHECK(f.has(frame30(31)));
    REQUIRE(f.toasts.received.size() == 1);
    CHECK(f.toasts.received[0].message.find('1') != std::string::npos);
}

TEST_CASE("Quantize keeps an unselected point already on the line over a selected one landing there") {
    SnapFixture f;
    f.seed({{frame30(30), 20}, {1.012, 90}});
    f.select({{1.012, 90}});
    f.send(QuantizeSelectionEvent{.axis = L0});
    REQUIRE(f.axis().actions.size() == 1);
    CHECK(f.axis().actions[0].pos == 20);
    CHECK(f.axis().selection.empty());
    CHECK(f.toasts.received.size() == 1);
}

TEST_CASE("Quantize lets a selected point nearer the line replace an unselected one in its slot") {
    SnapFixture f;
    // Frame 31 is at 1.03333…; its millisecond slot is 1.033. The unselected point sitting in that slot is
    // 0.33 ms off the line, the selected one at 1.0334 only 0.07 ms: the selected one wins the slot.
    f.seed({{1.033, 20}, {1.0334, 90}});
    f.select({{1.0334, 90}});
    f.send(QuantizeSelectionEvent{.axis = L0});
    REQUIRE(f.axis().actions.size() == 1);
    CHECK(f.axis().actions[0].at == doctest::Approx(1.033));
    CHECK(f.axis().actions[0].pos == 90);
    CHECK(f.axis().selection.size() == 1);
    CHECK(f.toasts.received.size() == 1);
}

TEST_CASE("Quantize leaves a selection already on the grid untouched") {
    SnapFixture f;
    f.seed({{frame30(30), 20}, {frame30(45), 80}});
    f.select({{frame30(30), 20}, {frame30(45), 80}});
    const auto revision = f.tp.project.editRevision;
    f.send(QuantizeSelectionEvent{.axis = L0});
    CHECK(f.tp.project.editRevision == revision);
    CHECK(f.toasts.received.empty());
}

TEST_CASE("Quantize fans across the edit group and undoes in one step") {
    SnapFixture f;
    f.axis(R0).showInStrip = true;
    AxisRoles group;
    group.set(static_cast<size_t>(L0));
    group.set(static_cast<size_t>(R0));
    f.send(SetAxisGroupingEvent{.roles = group, .lead = L0});
    f.seed({{1.012, 20}}, L0);
    f.seed({{2.019, 70}}, R0);
    f.select({{1.012, 20}}, L0);
    f.select({{2.019, 70}}, R0);

    f.send(QuantizeSelectionEvent{.axis = L0});
    CHECK(f.has(frame30(30), L0));
    CHECK(f.has(frame30(61), R0));

    f.send(UndoEvent{});
    CHECK(f.has(1.012, L0));
    CHECK(f.has(2.019, R0));
}

TEST_CASE("Quantize with nothing selected changes nothing") {
    SnapFixture f;
    f.seed({{1.012, 20}});
    const auto revision = f.tp.project.editRevision;
    f.send(QuantizeSelectionEvent{.axis = L0});
    CHECK(f.has(1.012));
    CHECK(f.tp.project.editRevision == revision);
    CHECK(f.toasts.received.empty());
}

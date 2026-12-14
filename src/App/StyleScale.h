#pragma once
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <imgui_internal.h> // GetStyleVarInfo

namespace ofs::style {

// Rebuild the unscaled (1×) themed base after theme::apply(), for DPI re-scaling.
//
// `applied` is the live ImGui style theme::apply() just wrote: its Colors[] and every ImGuiStyleVar_*
// field hold the themed values at 1×, but theme::apply() writes *only* those. The remaining size fields
// ImGuiStyle::ScaleAllSizes() touches — notably the internal ImGuiStyle::_MainScale — are left untouched,
// so they still carry the DPI scale baked in by the previous frame. Capturing `applied` verbatim as the
// DPI base (then ScaleAllSizes()-ing it again every theme apply) re-scales those fields each time and
// compounds them: (int)_MainScale grows by one per apply, which thickens the FrameBorderSize==0
// color-button border and the FIXME-DPI caret 1px at a time at any content scale > 1× (at exactly 1× the
// multiplier is 1.0, so nothing visibly drifts — which is why the bug only shows above 100% display
// scaling).
//
// Fix: start from `pristine` — the app's style at 1× DPI, captured once before any ScaleAllSizes() or
// theme apply — so all non-theme fields (including _MainScale == 1) reset to their true 1× value, then
// overlay the themed Colors[] and style-vars from `applied`. The result is a clean 1× themed base that
// ScaleAllSizes() can be applied to without drift, and it preserves any app-level (non-theme) style the
// pristine baseline carries.
inline ImGuiStyle unscaledThemeBase(const ImGuiStyle &applied, const ImGuiStyle &pristine) {
    ImGuiStyle base = pristine;
    for (int i = 0; i < ImGuiCol_COUNT; ++i)
        base.Colors[i] = applied.Colors[i];
    for (int i = 0; i < ImGuiStyleVar_COUNT; ++i) {
        const ImGuiStyleVarInfo *info = ImGui::GetStyleVarInfo(i);
        auto *dst = static_cast<float *>(info->GetVarPtr(&base));
        const auto *src = static_cast<const float *>(info->GetVarPtr(const_cast<ImGuiStyle *>(&applied)));
        dst[0] = src[0];
        if (info->Count == 2)
            dst[1] = src[1];
    }
    return base;
}

// Snap a content scale that is a whole number up to framebuffer pixel-rounding noise onto that number.
//
// With a HIGH_PIXEL_DENSITY window on a scaled display (Wayland fractional scaling, macOS) the content
// scale is displayScale / (pixelWidth / windowWidth). It should be exactly 1, but the integer pixel size
// is rounded, so it lands a hair either side depending on the window size (1.25 / (1254 / 1003) ≈
// 0.9998). Below 1 the 1px FIXME-DPI lines vanish (see applyContentScale), and because the noise moves
// with the window size, a resize would also register as a display-scale change and revert the layout.
// The noise is about half a pixel over the window width, far below the tolerance; a genuine fractional
// scale (Windows 125%, where the framebuffer scale is exactly 1) is nowhere near a whole number and
// passes through.
inline float snapContentScale(float scale) {
    constexpr float kTolerance = 0.01f;
    const float nearest = std::round(scale);
    if (nearest >= 1.f && std::abs(scale - nearest) <= kTolerance)
        return nearest;
    return scale;
}

// Scale the 1× style to `scale` (ScaleAllSizes + FontScaleDpi). ImGui draws its hairlines — the title-bar
// close cross, the text-link underline, the borderless color-button outline — at (int)_MainScale px
// (marked FIXME-DPI upstream), so a content scale below 1 truncates them to 0px and they disappear.
// Floor that multiplier at 1 so they stay one pixel wide; every other size still follows `scale`.
inline void applyContentScale(ImGuiStyle &style, float scale) {
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    style._MainScale = std::max(style._MainScale, 1.f);
}

} // namespace ofs::style

#pragma once
#include <CZ/Core/CZTypes.h>
#include <CZ/Core/CZAnimation.h>
#include <Louvre/Roles/LToplevelRole.h>
#include <Louvre/Seat/LOutput.h>
#include <CZ/skia/core/SkRect.h>
#include <CZ/skia/core/SkImage.h>
#include <CZ/AK/Nodes/AKCanvas.h>
#include <CZ/Ream/RImage.h>
#include <memory>

namespace CZ {
class Output;
}

// r6: native macOS-like Genie minimize/restore using projective (3x3 homography)
// transforms drawn in Skia on a single AKCanvas node (replaces r5 axis-aligned strips).
class MinimizeAnimation
{
public:
    static void Start(CZ::LToplevelRole &toplevel, bool minimizing) noexcept;
    static void StartFrom(CZ::LToplevelRole &toplevel, const SkRect &source) noexcept;
    static bool HidesSurface(const CZ::LSurface *surface) noexcept;
    static void ProcessPending(CZ::Output &output) noexcept;
    static void Clear() noexcept;

    MinimizeAnimation(CZ::LToplevelRole &toplevel, bool minimizing, const SkRect &source = SkRect::MakeEmpty()) noexcept;
    ~MinimizeAnimation();

    struct FunnelGeom
    {
        int side { 0 };
        double wa0 { 0 }, wa1 { 0 }, wb0 { 0 }, wb1 { 0 };
        double ia0 { 0 }, ia1 { 0 }, ib { 0 };
        double funnelDepth { 1 }, bEnd { 0 };
        double c1 { 0 }, c2 { 0 };
    };

private:
    static int detectSide(const SkRect &win, const SkRect &icon) noexcept;
    static FunnelGeom buildFunnel(int side, const SkRect &win, const SkRect &icon) noexcept;
    static SkRect funnelRectToLocal(const FunnelGeom &g, double a0, double a1, double b0, double b1) noexcept;

    SkRect windowRect() const noexcept;
    SkRect dockRect() const noexcept;
    bool bake(CZ::Output &output) noexcept;
    void drawFrame(SkCanvas &canvas, const SkSize &size) noexcept;
    void update(CZ::Float64 t) noexcept;

    CZ::LToplevelRole *m_toplevel { nullptr };
    CZ::LSurface *m_surface { nullptr };
    bool m_minimizing { true };
    SkRect m_source { SkRect::MakeEmpty() };
    SkRect m_window { SkRect::MakeEmpty() };
    SkRect m_lastDock { SkRect::MakeEmpty() };
    SkIRect m_margins { SkIRect::MakeEmpty() };
    CZ::LOutput *m_dockOutput { nullptr };
    bool m_baked { false };
    bool m_finished { false };

    std::shared_ptr<CZ::RImage> m_image;
    sk_sp<SkImage> m_skImage;
    std::unique_ptr<CZ::AKCanvas> m_canvas;
    SkRect m_fullRect { SkRect::MakeEmpty() };
    SkRect m_canvasRect { SkRect::MakeEmpty() };
    int m_side { 0 };
    double m_p { 0.0 };

    CZ::CZAnimation m_anim;
};

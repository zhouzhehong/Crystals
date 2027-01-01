#ifndef MINIMIZEANIMATION_H
#define MINIMIZEANIMATION_H

#include <Core/Types.h>
#include <AK/Nodes/AKCanvas.h>
#include <Core/CZLinearAnimation.h>
#include <Core/CZWeak.h>
#include <Core/CZObject.h>
#include <Ream/RImage.h>
#include <CZ/skia/core/SkImage.h>
#include <CZ/skia/core/SkCanvas.h>
#include <vector>
#include <memory>

class Output;

/**
 * @brief Minimize / unminimize animation of a toplevel ("Genie" funnel effect).
 *
 * Faithful C++ port of SekiroKenjii/macos-genie (genie.js + geometry.js):
 * the window (with title bar, decorations and shadow) is baked once into an RImage.
 * On every frame a single Skia-backed AKCanvas draws N clipped slices of that snapshot,
 * each projected by the exact 3x3 homography (M = fromF * H * pre) used by macos-genie,
 * mapping every slice onto its true funnel trapezoid with skewed, continuous edges.
 *
 * The spot is the rect set by a taskbar/dock through wlr-foreign-toplevel-management
 * (set_rectangle), read every frame so the dock may still be moving/growing its item.
 */
class MinimizeAnimation final : public CZObject
{
public:
    /// Starts the animation for a toplevel that was just (un)minimized, replacing any running one.
    static void Start(LToplevelRole &toplevel, bool minimizing) noexcept;

    /**
     * @brief Shows a toplevel growing from @p source (global coordinates), like when it's
     *        unminimized but from there instead of the dock (e.g. a desktop icon, see OpenFromIcon).
     */
    static void StartFrom(LToplevelRole &toplevel, const SkRect &source) noexcept;

    /// Bakes pending snapshots and drops finished animations. Called from Output::paintGL().
    static void ProcessPending(Output &output) noexcept;

    /// Whether the surface is being unminimized (its view stays hidden until the animation ends).
    static bool HidesSurface(const LSurface *surface) noexcept;

    /// Drops all animations and the auxiliary scene (call before the scene is destroyed).
    static void Clear() noexcept;

    ~MinimizeAnimation();

private:
    MinimizeAnimation(LToplevelRole &toplevel, bool minimizing, const SkRect &source = SkRect::MakeEmpty()) noexcept;
    bool bake(Output &output) noexcept;
    void update(Float64 t) noexcept;
    void drawFrame(SkCanvas &canvas, const SkSize &size) noexcept;
    SkRect windowRect() const noexcept;
    SkRect dockRect() const noexcept;

    // Funnel geometry in window-local coordinates (macos-genie geometry.js).
    struct FunnelGeom
    {
        int side { 0 }; // Side: BOTTOM=0, TOP=1, RIGHT=2, LEFT=3
        double wa0 { 0 }, wa1 { 0 }, wb0 { 0 }, wb1 { 0 };
        double ia0 { 0 }, ia1 { 0 }, ib { 0 };
        double funnelDepth { 1 }, bEnd { 0 };
        double c1 { 0 }, c2 { 0 };
    };

    static FunnelGeom buildFunnel(int side, const SkRect &win, const SkRect &icon) noexcept;
    static SkRect funnelRectToLocal(const FunnelGeom &g, double a0, double a1, double b0, double b1) noexcept;
    static int detectSide(const SkRect &win, const SkRect &icon) noexcept;

    CZWeak<LToplevelRole> m_toplevel;
    LSurface *m_surface;
    bool m_minimizing;
    bool m_baked { false };
    bool m_finished { false };
    SkRect m_window {};     // Captured when it starts
    SkRect m_lastDock {};   // Last known dock rect (kept if the dock goes away)
    SkRect m_source {};     // Fixed rect used instead of the dock's (see StartFrom())
    const LOutput *m_dockOutput { nullptr }; // Where the cursor was when it started: that screen's dock
    SkIRect m_margins {};   // The decorations' shadow around the window in the image (LTRB)

    // Declared before m_anim so m_anim is destroyed first (stops callbacks before nodes die).
    std::shared_ptr<CZ::RImage> m_image;
    sk_sp<SkImage> m_skImage;
    std::unique_ptr<AKCanvas> m_canvas;
    SkRect m_fullRect {};   // Screen rect of the whole snapshot image (window + shadow margins)
    SkRect m_canvasRect {}; // Fixed canvas rect on screen enclosing the funnel sweep
    int m_side { 0 };       // Funnel direction locked at bake time
    double m_p { 0.0 };     // Current layout progress (0 = window rect, 1 = absorbed in icon)
    CZLinearAnimation m_anim;
};

#endif // MINIMIZEANIMATION_H

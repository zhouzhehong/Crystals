#ifndef MINIMIZEANIMATION_H
#define MINIMIZEANIMATION_H

#include <Core/Types.h>
#include <AK/Nodes/AKImage.h>
#include <Core/CZLinearAnimation.h>
#include <Core/CZWeak.h>
#include <Core/CZObject.h>
#include <vector>
#include <memory>

class Output;

/**
 * @brief Minimize / unminimize animation of a toplevel ("Genie" funnel effect).
 *
 * The toplevel (with its subsurfaces, decorations and shadow) is baked into a single image using
 * an auxiliary AKScene (same snapshot pipeline as before). That image is then shown by 128
 * slice AKImage nodes sharing the image (each sampling its own customSrcRect slice), positioned
 * every frame with the funnel geometry of macos-genie (https://github.com/SekiroKenjii/macos-genie,
 * geometry.js and genie.js defaults).
 *
 * The spot is the rect set by a taskbar/dock through wlr-foreign-toplevel-management
 * (set_rectangle), read every frame so the dock may still be moving/growing its item. With a dock
 * on each screen, the one of the screen the cursor was on when it started. Without one,
 * the window shrinks towards the bottom center of its output.
 */
class MinimizeAnimation final : public CZObject
{
public:
    /// Starts the animation for a toplevel that was just (un)minimized, replacing any running one.
    /// A window of a group of tabs: the group's, to its spot in the dock (see Tabs::DockRect()).
    static void Start(LToplevelRole &toplevel, bool minimizing) noexcept;

    /**
     * @brief Shows a toplevel growing from @p source (global coordinates), like when it's
     *        unminimized but from there instead of the dock (e.g. a desktop icon, see OpenFromIcon).
     */
    static void StartFrom(LToplevelRole &toplevel, const SkRect &source) noexcept;

    /// Bakes pending snapshots and drops finished animations. Called from Output::paintGL() (the
    /// rendering thread) before the scene is rendered.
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
    std::vector<std::unique_ptr<AKImage>> m_strips;
    SkRect m_fullRect {};   // Screen rect of the whole snapshot image (window + shadow margins)
    int m_side { 0 };       // Funnel direction locked at bake time (matches source slicing)
    CZLinearAnimation m_anim;
};

#endif // MINIMIZEANIMATION_H

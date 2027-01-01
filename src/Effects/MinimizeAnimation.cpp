#include <Effects/MinimizeAnimation.h>
#include <Effects/Snapshot.h>
#include <Louvre/Roles/LLayerRole.h>
#include <Louvre/Cursor/LCursor.h>
#include <Roles/Surface.h>
#include <Roles/ToplevelRole.h>
#include <Decorations/SSD.h>
#include <Decorations/SSDTheme.h>
#include <Core/Tabs.h>
#include <Scene/Scene.h>
#include <Seat/Output.h>
#include <AK/AKScene.h>
#include <AK/AKTarget.h>
#include <AK/Nodes/AKContainer.h>
#include <Ream/RSurface.h>
#include <Ream/RImage.h>
#include <Louvre/Roles/LToplevelRole.h>
#include <Louvre/Roles/LForeignToplevelController.h>
#include <Louvre/Seat/LOutput.h>
#include <Louvre/LCompositor.h>
#include <algorithm>
#include <cmath>
#include <list>
#include <memory>

// macos-genie (https://github.com/SekiroKenjii/macos-genie) schema defaults.
// - minimize-duration: 560 ms, restore-duration: 480 ms
// - curvature: 0.85, lead-fraction: 0.58, trail-fraction: 0.38
// - absorb-depth: 0.6, tail-fade: 0.08, mesh-resolution: 128
// - timeline easing: Clutter EASE_IN_OUT_SINE
static constexpr UInt32 MinimizeDurationMs { 560 };
static constexpr UInt32 RestoreDurationMs { 480 };
static constexpr int StripCount { 128 };
static constexpr double Curvature { 0.85 };
static constexpr double LeadFrac { 0.58 };
static constexpr double TrailFrac { 0.38 };
static constexpr double AbsorbDepth { 0.6 };
static constexpr double TailFade { 0.08 };
static constexpr double Pi { 3.14159265358979323846264338327950288 };

static double Clampd(double x, double lo, double hi) noexcept
{
    return std::min(hi, std::max(lo, x));
}

static double Lerpd(double a, double b, double t) noexcept
{
    return a + (b - a) * t;
}

static double Smooth(double t) noexcept
{
    return t * t * (3.0 - 2.0 * t); // smoothstep (input already clamped)
}

static double SideCurve(double t, double c1, double c2) noexcept
{
    const double mt { 1.0 - t };
    return 3.0 * mt * mt * t * c1 + 3.0 * mt * t * t * c2 + t * t * t;
}

// Clutter.AnimationMode.EASE_IN_OUT_SINE
static double EaseInOutSine(double t) noexcept
{
    return 0.5 - 0.5 * std::cos(Pi * t);
}

static std::list<std::unique_ptr<MinimizeAnimation>> &Animations() noexcept
{
    static std::list<std::unique_ptr<MinimizeAnimation>> list;
    return list;
}

void MinimizeAnimation::Clear() noexcept
{
    Animations().clear();
}

void MinimizeAnimation::Start(LToplevelRole &toplevel, bool minimizing) noexcept
{
    auto &list { Animations() };
    list.remove_if([&toplevel](const auto &a){ return a->m_toplevel == &toplevel; });
    list.emplace_back(new MinimizeAnimation(toplevel, minimizing));
}

void MinimizeAnimation::StartFrom(LToplevelRole &toplevel, const SkRect &source) noexcept
{
    auto &list { Animations() };
    list.remove_if([&toplevel](const auto &a){ return a->m_toplevel == &toplevel; });
    list.emplace_back(new MinimizeAnimation(toplevel, false, source));
}

bool MinimizeAnimation::HidesSurface(const LSurface *surface) noexcept
{
    for (const auto &a : Animations())
        if (!a->m_minimizing && !a->m_finished && a->m_surface == surface)
            return true;

    return false;
}

void MinimizeAnimation::ProcessPending(Output &output) noexcept
{
    auto &list { Animations() };
    list.remove_if([](const auto &a){ return a->m_finished || !a->m_toplevel; });

    for (auto &a : list)
    {
        if (a->m_baked)
            continue;

        if (!a->bake(output))
        {
            a->m_finished = true;
            continue;
        }

        a->m_baked = true;
        a->update(0.0);
        a->m_anim.start();
    }
}

MinimizeAnimation::MinimizeAnimation(LToplevelRole &toplevel, bool minimizing, const SkRect &source) noexcept :
    m_toplevel(&toplevel),
    m_surface(toplevel.surface()),
    m_minimizing(minimizing),
    m_source(source),
    m_anim(minimizing ? MinimizeDurationMs : RestoreDurationMs,
        [this](CZAnimation *a) { update(a->value()); },
        [this](CZAnimation *) {
            update(1.0);
            m_finished = true;

            for (auto &s : m_strips)
                if (s)
                    s->setVisible(false);

            // Show the unminimized window again (see HidesSurface()).
            if (m_toplevel)
            {
                static_cast<Surface*>(m_toplevel->surface())->view.syncVisibility();

                // Its client may be waiting for a frame callback since it was minimized: let it
                // draw again, keeping its damage (not rendered yet)
                if (!m_minimizing)
                    m_toplevel->surface()->requestNextFrame(false);
            }

            compositor()->repaintAllOutputs();
        })
{
    m_dockOutput = cursor()->output();
    m_window = windowRect();
    m_lastDock = dockRect();

    // 128 strip nodes share the same baked snapshot image; only placed above windows once baked.
    m_strips.reserve(StripCount);

    for (int i = 0; i < StripCount; ++i)
    {
        auto strip { std::make_unique<AKImage>(nullptr) };
        strip->setVisible(false);
        strip->enableAutoDamage(true);
        strip->layout().setPositionType(YGPositionTypeAbsolute);
        strip->setParent(&GetScene()->animations); // Above windows, below the dock/shell
        m_strips.emplace_back(std::move(strip));
    }

    compositor()->repaintAllOutputs();
}

MinimizeAnimation::~MinimizeAnimation()
{
    m_anim.pause();

    for (auto &s : m_strips)
    {
        if (!s)
            continue;
        s->setVisible(false);
        s->setParent(nullptr);
    }

    m_strips.clear();
}

SkRect MinimizeAnimation::windowRect() const noexcept
{
    if (!m_toplevel)
        return m_window;

    // The content plus the title bar (server-side decorations).
    const LSurface *s { m_toplevel->surface() };
    const Int32 titlebar { static_cast<ToplevelRole*>(m_toplevel.get())->titlebarHeight() };
    return SkRect::Make(SkIRect::MakeXYWH(s->rolePos().x(), s->rolePos().y() - titlebar,
                                          s->size().width(), s->size().height() + titlebar));
}

// The dock (taskbar) reports the window's spot on one of its surfaces (e.g. Shelf, on the first
// screen's dock). The animation goes to the dock of the screen the cursor was on: the same client's
// surface with the same scope there, the spot mapped relative to each dock's bounds (their input
// region: docks may have different sizes on each screen).
static SkRect OnDockOf(LSurface &taskbar, const SkIRect &iconRect, const LOutput *output) noexcept
{
    const SkRect reported { SkRect::Make(iconRect.makeOffset(taskbar.rolePos())) };
    LLayerRole *layer { taskbar.layerRole() };

    if (!output || !layer || layer->exclusiveOutput() == output)
        return reported;

    LSurface *target { nullptr };

    for (LSurface *s : compositor()->surfaces())
        if (s != &taskbar && !s->parent() && s->mapped() && s->client() == taskbar.client() && s->layerRole() &&
            s->layerRole()->exclusiveOutput() == output && s->layerRole()->scope() == layer->scope())
        {
            target = s;
            break;
        }

    if (!target)
        return reported;

    const auto bounds = [](LSurface &s) {
        const SkIRect in { s.inputRegion().isEmpty() ? SkIRect::MakeSize(s.size()) : s.inputRegion().getBounds() };
        return SkRect::Make(in.makeOffset(s.rolePos()));
    };

    const SkRect from { bounds(taskbar) }, to { bounds(*target) };

    if (from.isEmpty() || to.isEmpty())
        return reported;

    // Same place along the dock, scaled like its height (its icons' size)
    const SkScalar fx { (reported.centerX() - from.x()) / from.width() };
    const SkScalar fy { (reported.centerY() - from.y()) / from.height() };
    const SkScalar scale { to.height() / from.height() };
    const SkScalar w { reported.width() * scale }, h { reported.height() * scale };
    return SkRect::MakeXYWH(to.x() + fx * to.width() - w * 0.5f, to.y() + fy * to.height() - h * 0.5f, w, h);
}

SkRect MinimizeAnimation::dockRect() const noexcept
{
    if (!m_source.isEmpty())
        return m_source;

    if (m_toplevel)
    {
        // Its group's item. Until the dock tells where it is: where it said a new one would be
        const auto &toplevel { *static_cast<const ToplevelRole*>(m_toplevel.get()) };
        const bool grouped { Tabs::Grouped(toplevel) };
        const SkIRect group { Tabs::DockRect(toplevel) };

        if (grouped && group.isEmpty() && !m_lastDock.isEmpty())
            return m_lastDock;

        for (const LForeignToplevelController *c : m_toplevel->foreignControllers())
        {
            if (!c->taskbar() || c->taskbarIconRect().isEmpty())
                continue;

            return OnDockOf(*c->taskbar(), grouped && !group.isEmpty() ? group : c->taskbarIconRect(), m_dockOutput);
        }
    }

    if (!m_lastDock.isEmpty())
        return m_lastDock;

    // No dock: the bottom center of the window's output.
    LOutput *output { nullptr };

    for (LOutput *o : compositor()->outputs())
        if (SkIRect::Intersects(o->rect(), m_window.roundOut())) { output = o; break; }

    if (!output && !compositor()->outputs().empty())
        output = compositor()->outputs().front();

    if (!output)
        return SkRect::MakeXYWH(m_window.centerX(), m_window.bottom(), 1, 1);

    const SkIRect &r { output->rect() };
    return SkRect::MakeXYWH(r.x() + r.width() / 2 - 24.f, r.bottom() - 48.f, 48.f, 48.f);
}

// geometry.js: dominant direction from the window center to the icon.
// Side: BOTTOM=0, TOP=1, RIGHT=2, LEFT=3.
int MinimizeAnimation::detectSide(const SkRect &win, const SkRect &icon) noexcept
{
    const double dx { (icon.x() + icon.width() * 0.5) - (win.x() + win.width() * 0.5) };
    const double dy { (icon.y() + icon.height() * 0.5) - (win.y() + win.height() * 0.5) };

    if (std::abs(dy) >= std::abs(dx))
        return dy >= 0.0 ? 0 : 1;

    return dx >= 0.0 ? 2 : 3;
}

// geometry.js: funnelGeometry() (knobs resolved to schema defaults).
MinimizeAnimation::FunnelGeom MinimizeAnimation::buildFunnel(int side, const SkRect &win, const SkRect &icon) noexcept
{
    auto toFunnel = [side](double x, double y, double w, double h, double out[4]) noexcept {
        switch (side)
        {
        case 0: out[0] = x; out[1] = x + w; out[2] = y; out[3] = y + h; break;              // BOTTOM
        case 1: out[0] = x; out[1] = x + w; out[2] = -(y + h); out[3] = -y; break;          // TOP
        case 2: out[0] = y; out[1] = y + h; out[2] = x; out[3] = x + w; break;              // RIGHT
        default: out[0] = y; out[1] = y + h; out[2] = -(x + w); out[3] = -x; break;         // LEFT
        }
    };

    double w[4], ic[4];
    toFunnel(0.0, 0.0, win.width(), win.height(), w);
    toFunnel(icon.x() - win.x(), icon.y() - win.y(), icon.width(), icon.height(), ic);

    FunnelGeom g;
    g.side = side;
    g.wa0 = w[0]; g.wa1 = w[1]; g.wb0 = w[2]; g.wb1 = w[3];
    g.ia0 = ic[0]; g.ia1 = ic[1];
    g.ib = ic[2];
    g.funnelDepth = std::max(1.0, ic[2] - w[2]);
    g.bEnd = ic[2] + AbsorbDepth * std::max(0.0, ic[3] - ic[2]);
    g.c1 = 0.04 + 0.10 * (1.0 - Curvature);
    g.c2 = Lerpd(0.55, 0.24, Curvature);
    return g;
}

// geometry.js: funnelRectToLocal(), returning x, y, w, h in window-local coordinates.
SkRect MinimizeAnimation::funnelRectToLocal(const FunnelGeom &g, double a0, double a1, double b0, double b1) noexcept
{
    double x0, y0, x1, y1;

    switch (g.side)
    {
    case 0: x0 = a0; x1 = a1; y0 = b0; y1 = b1; break;        // BOTTOM
    case 1: x0 = a0; x1 = a1; y0 = -b1; y1 = -b0; break;      // TOP
    case 2: x0 = b0; x1 = b1; y0 = a0; y1 = a1; break;        // RIGHT
    default: x0 = -b1; x1 = -b0; y0 = a0; y1 = a1; break;     // LEFT
    }

    return SkRect::MakeXYWH(SkScalar(x0), SkScalar(y0),
                            SkScalar(std::max(x1 - x0, 1e-4)),
                            SkScalar(std::max(y1 - y0, 1e-4)));
}

bool MinimizeAnimation::bake(Output &output) noexcept
{
    if (!m_toplevel)
        return false;

    auto *surface { static_cast<Surface*>(m_toplevel->surface()) };

    if (surface->size().isEmpty() || !surface->image())
        return false;

    // Unchanged snapshot pipeline from upstream: window + title bar + decorations shadow baked
    // into a single RImage (with its backdrop blur for appearing windows).
    auto &toplevel { *static_cast<ToplevelRole*>(m_toplevel.get()) };
    const Int32 scale { std::max(1, Int32(std::ceil(output.scale()))) };
    Snapshot::Blur backdrop;

    if (!m_minimizing)
    {
        LOutput *destination { &output };

        for (LOutput *o : compositor()->outputs())
            if (SkIRect::Intersects(o->rect(), m_window.roundOut())) { destination = o; break; }

        backdrop = Snapshot::Backdrop(toplevel, destination, scale);
    }

    auto image { Snapshot::Toplevel(toplevel, scale, m_margins, backdrop.image ? &backdrop : nullptr, nullptr, 1.f,
                                    Tabs::Grouped(toplevel) ? Tabs::BarHeight() : 0) };

    if (!image || image->size().width() <= 0)
        return false;

    // The logical rect on screen occupied by the whole snapshot image (window + margins).
    const SkScalar fullW { m_window.width() + m_margins.left() + m_margins.right() };
    const SkScalar fullH { m_window.height() + m_margins.top() + m_margins.bottom() };

    if (fullW <= 0.f || fullH <= 0.f)
        return false;

    m_fullRect = SkRect::MakeXYWH(m_window.x() - m_margins.left(), m_window.y() - m_margins.top(), fullW, fullH);
    m_side = detectSide(m_fullRect, dockRect());

    // Maps customSrcRect logical coordinates into the snapshot's pixels.
    const SkScalar srcScale { SkScalar(image->size().width()) / fullW };
    if (srcScale <= 0.f)
        return false;

    const FunnelGeom g0 { buildFunnel(m_side, m_fullRect, dockRect()) };
    const double totalB { g0.wb1 - g0.wb0 };

    for (int i = 0; i < StripCount && i < (int)m_strips.size(); ++i)
    {
        auto &strip { m_strips[i] };
        // Static slice of the source image along the funnel axis (exact 1/StripCount slices).
        const double sb0 { g0.wb0 + totalB * (double(i) / StripCount) };
        const double sb1 { g0.wb0 + totalB * (double(i + 1) / StripCount) };
        const SkRect srcLocal { funnelRectToLocal(g0, g0.wa0, g0.wa1, sb0, sb1) };

        strip->setImage(image);
        strip->setSrcRectMode(AKImage::SrcRectMode::Custom);
        strip->setCustomSrcRectScale(srcScale);
        strip->setCustomSrcRect(SkRect::MakeXYWH(srcLocal.x(), srcLocal.y(), srcLocal.width(), srcLocal.height()));
        strip->setOpacity(1.f);
        strip->setVisible(true);
    }

    return true;
}

// genie.js: layoutStrips(g, strips, p) and tail-fade opacity. In the original the 3x3 homography
// projects each slice into its trapezoid; here each AKImage node is an axis-aligned rectangle
// sampling its slice, sized with the trapezoid's average width so neighbours stay continuous
// without external overlaps, and slightly overlapped along b to avoid subpixel seams.
void MinimizeAnimation::update(Float64 t) noexcept
{
    if (!m_baked || m_strips.empty())
        return;

    const SkRect dock { dockRect() };
    m_lastDock = dock;

    // Timeline progress mode EASE_IN_OUT_SINE, then layout(p) gets u (minimize) or 1 - u (reverse).
    const double u { EaseInOutSine(Clampd(t, 0.0, 1.0)) };
    const double p { m_minimizing ? u : (1.0 - u) };

    const FunnelGeom g { buildFunnel(m_side, m_fullRect, dock) };

    const double sLead { Smooth(Clampd(p / LeadFrac, 0.0, 1.0)) };
    const double sTrail { Smooth(Clampd((p - TrailFrac) / (1.0 - TrailFrac), 0.0, 1.0)) };
    const double bLead { Lerpd(g.wb1, g.bEnd, sLead) };
    const double bTrail { Lerpd(g.wb0, g.bEnd, sTrail) };

    auto widthAt = [&g, sLead](double b, double &aL, double &aR) noexcept {
        const double tau { Clampd((b - g.wb0) / g.funnelDepth, 0.0, 1.0) };
        const double c { SideCurve(tau, g.c1, g.c2) * sLead };
        aL = Lerpd(g.wa0, g.ia0, c);
        aR = Lerpd(g.wa1, g.ia1, c);
    };

    // Absorb: fade the last sliver as it sinks into the icon (tail-fade = 0.08).
    double alpha { 1.0 };

    if (TailFade > 0.0)
    {
        const double fadeStart { 1.0 - TailFade };
        const double f { p <= fadeStart ? 1.0 : 1.0 - (p - fadeStart) / TailFade };
        alpha = Clampd(f, 0.0, 1.0);
    }

    const SkScalar opacity { SkScalar(alpha) };
    constexpr double overlapB { 0.6 }; // Logical overlap along b to hide subpixel seams

    for (int i = 0; i < StripCount && i < (int)m_strips.size(); ++i)
    {
        const double v0 { double(i) / StripCount };
        const double v1 { double(i + 1) / StripCount };
        const double b0 { Lerpd(bTrail, bLead, v0) };
        const double b1 { Lerpd(bTrail, bLead, v1) };

        double aL0, aR0, aL1, aR1;
        widthAt(b0, aL0, aR0);
        widthAt(b1, aL1, aR1);

        // Mean cross-section of the slice's trapezoid (a axis = left/right, b axis = along travel).
        const double a0 { 0.5 * (aL0 + aL1) };
        const double a1 { 0.5 * (aR0 + aR1) };
        const double bMin { std::min(b0, b1) };
        const double bMax { std::max(b0, b1) };

        // FunnelRectToLocal expects b0 <= b1 in funnel coordinates and handles axis flips itself.
        const SkRect local { funnelRectToLocal(g, a0, a1, bMin, bMax + overlapB) };
        auto &strip { m_strips[i] };

        strip->layout().setPosition(YGEdgeLeft, m_fullRect.x() + local.x());
        strip->layout().setPosition(YGEdgeTop, m_fullRect.y() + local.y());
        strip->layout().setWidth(std::max(1.f, local.width()));
        strip->layout().setHeight(std::max(1.f, local.height()));
        strip->setOpacity(opacity);
    }
}

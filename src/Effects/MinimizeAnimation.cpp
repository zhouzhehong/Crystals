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
#include <CZ/skia/core/SkCanvas.h>
#include <CZ/skia/core/SkMatrix.h>
#include <CZ/skia/core/SkPaint.h>
#include <CZ/skia/core/SkSamplingOptions.h>
#include <CZ/skia/core/SkBlendMode.h>
#include <CZ/skia/core/SkPath.h>
#include <CZ/skia/core/SkShader.h>
#include <CZ/skia/core/SkTileMode.h>
#include <functional>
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

// geometry.js: 3x3 matrix multiply, column-vector convention (M * [x, y, 1]), row-major storage.
static void Mul3(double R[9], const double A[9], const double B[9]) noexcept
{
    for (int r = 0; r < 3; ++r)
    {
        for (int c = 0; c < 3; ++c)
        {
            R[3 * r + c] = A[3 * r] * B[c] + A[3 * r + 1] * B[3 + c] + A[3 * r + 2] * B[6 + c];
        }
    }
}

// geometry.js: LOCAL_TO_FUNNEL (window-local (x, y) -> funnel (a, b)).
static void LocalToFunnel(int side, double out[9]) noexcept
{
    switch (side)
    {
    case 0: // BOTTOM
    {
        const double m[9] { 1, 0, 0,  0, 1, 0,  0, 0, 1 };
        std::copy(std::begin(m), std::end(m), out);
        break;
    }
    case 1: // TOP
    {
        const double m[9] { 1, 0, 0,  0, -1, 0,  0, 0, 1 };
        std::copy(std::begin(m), std::end(m), out);
        break;
    }
    case 2: // RIGHT
    {
        const double m[9] { 0, 1, 0,  1, 0, 0,  0, 0, 1 };
        std::copy(std::begin(m), std::end(m), out);
        break;
    }
    default: // LEFT
    {
        const double m[9] { 0, 1, 0,  -1, 0, 0,  0, 0, 1 };
        std::copy(std::begin(m), std::end(m), out);
        break;
    }
    }
}

// geometry.js: FUNNEL_TO_LOCAL (funnel (a, b) -> window-local (x, y)).
static void FunnelToLocal(int side, double out[9]) noexcept
{
    switch (side)
    {
    case 0: // BOTTOM
    {
        const double m[9] { 1, 0, 0,  0, 1, 0,  0, 0, 1 };
        std::copy(std::begin(m), std::end(m), out);
        break;
    }
    case 1: // TOP
    {
        const double m[9] { 1, 0, 0,  0, -1, 0,  0, 0, 1 };
        std::copy(std::begin(m), std::end(m), out);
        break;
    }
    case 2: // RIGHT
    {
        const double m[9] { 0, 1, 0,  1, 0, 0,  0, 0, 1 };
        std::copy(std::begin(m), std::end(m), out);
        break;
    }
    default: // LEFT
    {
        const double m[9] { 0, -1, 0,  1, 0, 0,  0, 0, 1 };
        std::copy(std::begin(m), std::end(m), out);
        break;
    }
    }
}

namespace
{
// Skia-backed canvas node living in the compositor's animation layer (above windows, below Dock).
// Each frame it repaints the whole funnel with true projective (homography) transforms in one pass.
class GenieCanvas final : public AKCanvas
{
public:
    std::function<void(SkCanvas&, const SkSize&)> onDraw;

    explicit GenieCanvas(AKNode *parent = nullptr) noexcept : AKCanvas(parent) {}

protected:
    void draw(SkCanvas &canvas, const SkSize &size) override
    {
        if (onDraw)
            onDraw(canvas, size);
    }
};
} // namespace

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
        if (a->m_toplevel && !a->m_minimizing && !a->m_finished && a->m_surface == surface)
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

            if (m_canvas)
                m_canvas->setVisible(false);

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

    // One Skia canvas node replacing the 128 axis-aligned image strips.
    auto canvasNode { std::make_unique<GenieCanvas>(nullptr) };
    canvasNode->setPassive();
    canvasNode->setVisible(false);
    canvasNode->layout().setPositionType(YGPositionTypeAbsolute);
    canvasNode->setParent(&GetScene()->animations); // Above windows, below the dock/shell

    MinimizeAnimation *self { this };
    canvasNode->onDraw = [self](SkCanvas &c, const SkSize &sz) { self->drawFrame(c, sz); };
    m_canvas = std::move(canvasNode);

    compositor()->repaintAllOutputs();
}

MinimizeAnimation::~MinimizeAnimation()
{
    m_anim.pause();

    if (m_canvas)
    {
        static_cast<GenieCanvas*>(m_canvas.get())->onDraw = nullptr;
        m_canvas->setVisible(false);
        m_canvas->setParent(nullptr);
        m_canvas.reset();
    }

    m_skImage.reset();
    m_image.reset();

    if (!m_minimizing && m_toplevel && m_surface)
    {
        auto *surf { static_cast<Surface*>(m_surface) };
        surf->view.syncVisibility();
        if (m_toplevel->surface())
            m_toplevel->surface()->requestNextFrame(false);
    }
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
// screen's dock). The animation goes to the dock of the screen the cursor was on.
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
    if (!m_toplevel || !m_canvas)
        return false;

    auto *surface { static_cast<Surface*>(m_toplevel->surface()) };

    if (surface->size().isEmpty() || !surface->image())
        return false;

    // Upstream snapshot pipeline: window + title bar + decorations shadow baked into a single RImage.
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

    sk_sp<SkImage> skImg { image->skImage() };
    if (!skImg)
        return false;

    m_image = image;
    m_skImage = std::move(skImg);

    // The logical rect on screen occupied by the whole snapshot image (window + shadow margins).
    const SkScalar fullW { m_window.width() + m_margins.left() + m_margins.right() };
    const SkScalar fullH { m_window.height() + m_margins.top() + m_margins.bottom() };

    if (fullW <= 0.f || fullH <= 0.f)
        return false;

    m_fullRect = SkRect::MakeXYWH(m_window.x() - m_margins.left(), m_window.y() - m_margins.top(), fullW, fullH);
    m_lastDock = dockRect();
    m_side = detectSide(m_fullRect, m_lastDock);

    // Fixed canvas rect enclosing the window and the target icon (plus generous margin for funnel curve).
    const SkScalar pad { std::max(64.f, fullW * 0.08f) };
    const SkScalar left { std::min(m_fullRect.left(), m_lastDock.left()) - pad };
    const SkScalar top { std::min(m_fullRect.top(), m_lastDock.top()) - pad };
    const SkScalar right { std::max(m_fullRect.right(), m_lastDock.right()) + pad };
    const SkScalar bottom { std::max(m_fullRect.bottom(), m_lastDock.bottom()) + pad };
    m_canvasRect = SkRect::MakeLTRB(left, top, right, bottom);

    m_canvas->layout().setPosition(YGEdgeLeft, m_canvasRect.left());
    m_canvas->layout().setPosition(YGEdgeTop, m_canvasRect.top());
    m_canvas->layout().setWidth(m_canvasRect.width());
    m_canvas->layout().setHeight(m_canvasRect.height());
    m_canvas->setOpacity(1.f);
    m_canvas->setVisible(true);
    m_p = m_minimizing ? 0.0 : 1.0;
    static_cast<GenieCanvas*>(m_canvas.get())->redraw();

    return true;
}

// genie.js: layoutStrips(g, strips, p) — exact homography per slice.
// Each slice of the source snapshot is projected onto its true trapezoid (skewed side edges,
// continuous shared corners), matching macos-genie's projective mesh visually and mathematically.
// genie.js: layoutStrips(g, strips, p) — exact homography per slice.
// macos-genie maps each full-window clone slice with M = fromF * H * pre (projective 3x3).
// Skia's drawImageRect() does NOT apply perspective transforms (it silently degrades to
// affine/rect drawing), so we draw each slice's true funnel trapezoid with drawPath() and
// attach an image shader whose localMatrix is the exact same 3x3 matrix M. That gives
// perspective-correct texture sampling and continuous slanted funnel walls.
void MinimizeAnimation::drawFrame(SkCanvas &canvas, const SkSize &) noexcept
{
    if (!m_skImage || !m_baked)
        return;

    const double p { m_p };
    // Funnel shape is locked to the dock rect at bake time for a stable funnel curve target
    // (genie.js geom is static for the whole run; m_fullRect is also the snapshot rect).
    const FunnelGeom g { buildFunnel(m_side, m_fullRect, m_lastDock) };

    const double Ws { g.wa1 - g.wa0 };
    const double Bs { (g.wb1 - g.wb0) / StripCount };
    if (Ws <= 0.0 || Bs <= 0.0 || m_fullRect.width() <= 0.f || m_fullRect.height() <= 0.f)
        return;

    // genie.js layoutStrips():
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

    double toF[9], fromF[9];
    LocalToFunnel(g.side, toF);
    FunnelToLocal(g.side, fromF);

    const SkScalar ox { m_fullRect.left() - m_canvasRect.left() };
    const SkScalar oy { m_fullRect.top() - m_canvasRect.top() };
    const SkScalar W { m_fullRect.width() };
    const SkScalar H { m_fullRect.height() };
    const SkScalar imgW { SkScalar(m_skImage->width()) };
    const SkScalar imgH { SkScalar(m_skImage->height()) };
    const SkSamplingOptions sampling { SkFilterMode::kLinear, SkMipmapMode::kNone };

    // T(ox, oy) in row-major 3x3 form (applied after M via Mul3).
    const double Toff[9] { 1.0, 0.0, ox,  0.0, 1.0, oy,  0.0, 0.0, 1.0 };

    for (int i = 0; i < StripCount; ++i)
    {
        const double v0 { double(i) / StripCount };
        const double v1 { double(i + 1) / StripCount };
        const double sb0 { g.wb0 + double(i) * Bs };
        const double b0 { Lerpd(bTrail, bLead, v0) };
        const double b1 { Lerpd(bTrail, bLead, v1) };

        double aL0, aR0, aL1, aR1;
        widthAt(b0, aL0, aR0);
        widthAt(b1, aL1, aR1);

        // genie.js exact homography: H in normalized slice coords, then pre = norm * toF, M = fromF * H * pre.
        const double w0 { std::max(aR0 - aL0, 0.01) };
        const double w1 { std::max(aR1 - aL1, 0.01) };
        const double h { w0 / w1 - 1.0 };
        const double Hm[9] {
            w0, aL1 * (1.0 + h) - aL0, aL0,
            0.0, b1 * (1.0 + h) - b0, b0,
            0.0, h, 1.0
        };
        const double preA[9] {
            1.0 / Ws, 0.0, -g.wa0 / Ws,
            0.0, 1.0 / Bs, -sb0 / Bs,
            0.0, 0.0, 1.0
        };

        double pre[9], MH[9], M[9];
        Mul3(pre, preA, toF);
        Mul3(MH, Hm, pre);
        Mul3(M, fromF, MH);

        // Canvas-local transform of window-local slice coords: TM = T(ox, oy) * M.
        double ToffM[9] ;
        Mul3(ToffM, Toff, M);

        // Source slice rect in window-local coordinates; 1px neighbour overlap as in genie.js
        // (clip uses sb1 + 1 while pre keeps Bs — identical to genie.js lines 73-86).
        const SkRect srcRect { funnelRectToLocal(g, g.wa0, g.wa1, sb0,
                                                 sb0 + Bs + (i < StripCount - 1 ? 1.0 : 0.0)) };
        const SkPoint srcPts[4] {
            { srcRect.left(),  srcRect.top()    },
            { srcRect.right(), srcRect.top()    },
            { srcRect.right(), srcRect.bottom() },
            { srcRect.left(),  srcRect.bottom() }
        };

        const SkScalar tmv[9] {
            SkScalar(ToffM[0]), SkScalar(ToffM[1]), SkScalar(ToffM[2]),
            SkScalar(ToffM[3]), SkScalar(ToffM[4]), SkScalar(ToffM[5]),
            SkScalar(ToffM[6]), SkScalar(ToffM[7]), SkScalar(ToffM[8])
        };
        SkMatrix tm;
        tm.set9(tmv);

        SkPoint dstPts[4];
        tm.mapPoints(dstPts, srcPts, 4);

        SkPath quad;
        quad.moveTo(dstPts[0].fX, dstPts[0].fY);
        for (int k = 1; k < 4; ++k)
            quad.lineTo(dstPts[k].fX, dstPts[k].fY);
        quad.close();

        // Texture matrix mapping image pixels -> canvas local coords:
        //   (px, py) -> window-logical (px*W/imgW, py*H/imgH) -> T(ox,oy) * M
        const double Sscale[9] {
            W / imgW, 0.0, 0.0,
            0.0, H / imgH, 0.0,
            0.0, 0.0, 1.0
        };
        double L[9];
        Mul3(L, ToffM, Sscale);
        const SkScalar lv[9] {
            SkScalar(L[0]), SkScalar(L[1]), SkScalar(L[2]),
            SkScalar(L[3]), SkScalar(L[4]), SkScalar(L[5]),
            SkScalar(L[6]), SkScalar(L[7]), SkScalar(L[8])
        };
        SkMatrix localM;
        localM.set9(lv);

        sk_sp<SkShader> shader { m_skImage->makeShader(SkTileMode::kClamp, SkTileMode::kClamp, sampling, &localM) };
        if (!shader)
            continue;

        SkPaint paint;
        paint.setAntiAlias(true);
        paint.setShader(shader);
        paint.setBlendMode(SkBlendMode::kSrcOver);
        // Thin overlapping stroke seals AA seams between adjacent trapezoids; the stroke pixels
        // sample the exact same continuous image texture through localM.
        paint.setStyle(SkPaint::kStrokeAndFill_Style);
        paint.setStrokeWidth(0.75f);
        paint.setStrokeJoin(SkPaint::kRound_Join);

        canvas.drawPath(quad, paint);
    }
}

void MinimizeAnimation::update(Float64 t) noexcept
{
    if (!m_baked || !m_canvas)
        return;

    // genie.js geometry is static for the run (computed once from the icon rect at start).
    // Timeline progress mode EASE_IN_OUT_SINE, then layout(p) gets u (minimize) or 1 - u (reverse).
    const double u { EaseInOutSine(Clampd(t, 0.0, 1.0)) };
    const double p { m_minimizing ? u : (1.0 - u) };
    m_p = p;

    // tail-fade on the container (like macos-genie's container.set_opacity).
    double alpha { 1.0 };
    if (TailFade > 0.0)
    {
        const double fadeStart { 1.0 - TailFade };
        const double f { p <= fadeStart ? 1.0 : 1.0 - (p - fadeStart) / TailFade };
        alpha = Clampd(f, 0.0, 1.0);
    }

    m_canvas->setOpacity(SkScalar(alpha));
    static_cast<GenieCanvas*>(m_canvas.get())->redraw();
    compositor()->repaintAllOutputs();
}

#include <Effects/OpenFromIcon.h>
#include <Scene/Scene.h>
#include <Core/Types.h>
#include <AK/Nodes/AKContainer.h>
#include <Capture/CanvasNode.h>
#include <CZ/skia/core/SkImage.h>
#include <CZ/skia/core/SkData.h>
#include <CZ/skia/core/SkRect.h>
#include <CZ/Core/CZTime.h>
#include <CZ/Core/CZTimer.h>
#include <Core/CZLinearAnimation.h>
#include <CZ/skia/core/SkSamplingOptions.h>
#include <CZ/skia/core/SkCanvas.h>
#include <Core/CZEase.h>
#include <Core/Crystals.h>
#include <Core/Client.h>
#include <Roles/Surface.h>
#include <Louvre/Roles/LToplevelRole.h>
#include <Louvre/Roles/LSurface.h>
#include <Louvre/LCompositor.h>
#include <algorithm>
#include <memory>
#include <list>
#include <vector>

namespace
{
    struct Expected
    {
        std::string title;
        SkRect icon;
        UInt32 sinceMs;
    };

    std::vector<Expected> &List() noexcept
    {
        static std::vector<Expected> list;
        return list;
    }

    void DropOld() noexcept
    {
        const UInt32 now { CZTime::Ms() };
        std::erase_if(List(), [now](const Expected &e){ return now - e.sinceMs > OpenFromIcon::ExpectMs; });
    }

    // System-native port of Desk's OpenZoom / animateOpening icon feedback:
    // 200 ms, scale 1.0 -> 4.5 around the icon center with OutCubic, opacity (1 - t)^3.
    // Runs entirely inside cz-crystals (CanvasNode over the scene, passive to input).
    // No client surface, no window hiding, freed shortly after finishing.
    class SystemFlash final
    {
    public:
        SystemFlash(const SkRect &icon, sk_sp<SkImage> image) noexcept :
            m_icon(icon),
            m_image(std::move(image)),
            m_anim(200,
                [this](CZAnimation *a){ step(a->value()); },
                [this](CZAnimation *){ m_done = true; m_node.setVisible(false); })
        {
            m_startMs = CZTime::Ms();
            m_node.setParent(&GetScene()->animations);
            m_node.setPassive();
            m_node.layout().setPositionType(YGPositionTypeAbsolute);
            m_node.onDraw = [this](SkCanvas &canvas, SkISize size){ draw(canvas, size); };
            step(0.0);
            m_anim.start();
        }

        void step(Float64 t) noexcept
        {
            if (m_done)
                return;
            if ((UInt32)(CZTime::Ms() - m_startMs) > 2000)
            {
                m_done = true;
                m_node.setVisible(false);
                return;
            }

            t = std::clamp(t, 0.0, 1.0);
            const SkScalar e { SkScalar(CZEase::OutCubic(t)) };
            const SkScalar s { 1.f + 3.5f * e };
            const SkScalar w { m_icon.width() * s }, h { m_icon.height() * s };

            m_node.layout().setPosition(YGEdgeLeft, m_icon.centerX() - w * 0.5f);
            m_node.layout().setPosition(YGEdgeTop, m_icon.centerY() - h * 0.5f);
            m_node.layout().setWidth(std::max(1.f, w));
            m_node.layout().setHeight(std::max(1.f, h));

            const SkScalar left { 1.f - SkScalar(t) };
            m_node.setOpacity(std::clamp(left * left * left, 0.f, 1.f));
            m_node.setVisible(true);
            m_node.redraw();
        }

        bool m_done { false };

    private:
        void draw(SkCanvas &canvas, SkISize size) noexcept
        {
            if (!m_image || size.isEmpty())
                return;

            const SkScalar iw { SkScalar(m_image->width()) }, ih { SkScalar(m_image->height()) };
            if (iw <= 0.f || ih <= 0.f)
                return;

            // Contain inside the node rect (matches AKImageFrame SizeMode::Contain).
            const SkScalar fit { std::min(SkScalar(size.width()) / iw, SkScalar(size.height()) / ih) };
            const SkScalar dw { iw * fit }, dh { ih * fit };
            const SkRect dst { SkRect::MakeXYWH((size.width() - dw) * 0.5f, (size.height() - dh) * 0.5f, dw, dh) };

            canvas.drawImageRect(m_image.get(), SkRect::MakeWH(iw, ih), dst,
                                 SkSamplingOptions(SkFilterMode::kLinear), nullptr,
                                 SkCanvas::SrcRectConstraint::kFast_SrcRectConstraint);
        }

        SkRect m_icon;
        sk_sp<SkImage> m_image;
        UInt32 m_startMs { 0 };
        CanvasNode m_node;
        CZLinearAnimation m_anim;
    };

    std::list<std::unique_ptr<SystemFlash>> &Flashes() noexcept
    {
        static std::list<std::unique_ptr<SystemFlash>> list;
        return list;
    }

    CZTimer *FlashCleanupTimer() noexcept
    {
        static std::unique_ptr<CZTimer> timer;
        if (!timer)
            timer = std::make_unique<CZTimer>([](CZTimer *) {
                auto &l { Flashes() };
                const bool any { !l.empty() };
                l.remove_if([](const auto &f){ return f->m_done; });
                if (any && compositor())
                    compositor()->repaintAllOutputs();
            });
        return timer.get();
    }
}

void OpenFromIcon::Expect(const std::string &title, const SkRect &icon) noexcept
{
    DropOld();

    if (!icon.isEmpty())
        List().push_back({ title, icon, CZTime::Ms() });
}

void OpenFromIcon::WindowMapped(LToplevelRole &toplevel) noexcept
{
    auto &list { List() };

    if (list.empty())
        return;

    DropOld();
    LSurface *surface { toplevel.surface() };
    Client *desk { GetCompositor()->deskClient() };

    if (!surface || !desk || surface->client() != desk)
        return;

    auto it { std::find_if(list.begin(), list.end(), [&toplevel](const Expected &e){ return e.title == toplevel.title(); }) };

    if (it == list.end())
        return;

    // Desktop icons never run the window-scale or genie funnel here: windows map and show right
    // away, and the icon flash is driven separately by IconOpenEffect -> StartSystemFlash().
    list.erase(it);
}

void OpenFromIcon::StartSystemFlash(const SkRect &icon, const void *pngData, size_t pngSize) noexcept
{
    if (icon.width() <= 1 || icon.height() <= 1 || icon.width() > 1024 || icon.height() > 1024)
        return;

    sk_sp<SkImage> img;
    if (pngData && pngSize > 0)
    {
        img = SkImages::DeferredFromEncodedData(SkData::MakeWithCopy(pngData, pngSize));
        if (img)
            img = img->makeRasterImage();
    }

    // If the image could not be decoded, draw a soft fallback glyph using a 1x1 white dot?
    // Better skip than draw a wrong rectangle; Desk only sends valid PNGs or falls back silently.
    if (!img)
        return;

    Flashes().push_back(std::make_unique<SystemFlash>(icon, std::move(img)));
    FlashCleanupTimer()->start(450);
    if (compositor())
        compositor()->repaintAllOutputs();
}

void OpenFromIcon::Clear() noexcept
{
    List().clear();
    Flashes().clear();
}

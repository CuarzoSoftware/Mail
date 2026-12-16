#include <App/BodyView.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKScene.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/CZMouseSettings.h>
#include <CZ/Core/CZTime.h>
#include <CZ/Core/Events/CZColorSchemeEvent.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/Core/Events/CZPointerMoveEvent.h>
#include <CZ/skia/core/SkPaint.h>
#include <CZ/skia/core/SkRRect.h>
#include <linux/input-event-codes.h>
#include <algorithm>
#include <cmath>

using namespace CZ;

namespace ML
{

BodyView::Tile::Tile(BodyView &body, int index) noexcept : AKCanvas(&body), m_body(body), m_index(index)
{
    setPassive();
    layout().setPositionType(YGPositionTypeAbsolute);
    layout().setPosition(YGEdgeLeft, 0.f);
    layout().setPosition(YGEdgeRight, 0.f);
    layout().setPosition(YGEdgeTop, float(index * TileHeight));
}

void BodyView::Tile::draw(SkCanvas &c, const SkSize &size)
{
    if (!m_body.m_document)
        return;

    const float top { float(m_index * TileHeight) }, pad { m_body.padding() };
    c.translate(0.f, -top);

    if (m_body.m_document->paper() && m_body.m_dark)
    {
        SkPaint paint;
        paint.setAntiAlias(true);
        paint.setColor(SK_ColorWHITE);
        c.drawRoundRect(SkRect::MakeWH(size.width(), m_body.m_height), 6.f, 6.f, paint);
    }

    c.translate(pad, pad);
    m_body.m_document->draw(c, SkRect::MakeXYWH(0.f, top - pad, size.width() - 2.f * pad, size.height()));
}

BodyView::BodyView(AKNode *parent) noexcept : AKContainer(YGFlexDirectionColumn, false, parent)
{
    layout().setFlexShrink(0.f);
    m_pictures.setCallback([this](CZTimer*){ relayout(); });
}

BodyView::~BodyView() noexcept
{
    m_tiles.clear();
}

void BodyView::setMail(std::shared_ptr<const Mail> mail, bool remote) noexcept
{
    m_mail = std::move(mail);
    m_remote = remote;
    make();
}

void BodyView::make() noexcept
{
    m_dark = colorScheme() == CZColorScheme::Dark;
    m_document.reset();

    if (m_mail)
    {
        const auto color { [this](const CZAdaptiveColor &c){ return c.resolve(colorScheme()); } };
        m_document = std::make_unique<HtmlDocument>(m_mail, HtmlDocument::Look { color(AKTheme::Label), color(AKTheme::Link), color(AKTheme::SecondaryLabel),
            color(AKTheme::SelectedTextBackground), m_dark }, m_remote);
        m_document->onPicture = [this]{ m_pictures.start(60); };
    }

    relayout();
}

void BodyView::setWidth(float width) noexcept
{
    if (std::abs(width - m_width) < 0.5f)
        return;

    m_width = width;
    layout().setWidth(width);
    relayout();
}

void BodyView::relayout() noexcept
{
    if (m_width <= 0.f)
        return;

    const float was { m_height };
    m_height = m_document ? m_document->layout(m_width - 2.f * padding()) + 2.f * padding() : 0.f;
    layout().setHeight(m_height);
    m_tiles.clear();
    showRange(m_top, m_bottom);

    if (was != m_height && onResized)
        onResized();
}

void BodyView::showRange(float top, float bottom) noexcept
{
    m_top = top;
    m_bottom = bottom;
    const float y { float(worldRect().y()) };
    const int last { int(std::ceil(m_height / float(TileHeight))) - 1 };
    const int from { std::max(0, int(std::floor((top - y) / float(TileHeight)))) }, to { std::min(last, int(std::floor((bottom - y) / float(TileHeight)))) };

    // One more around is kept, so a small scroll doesn't make them again
    std::erase_if(m_tiles, [&](const auto &t){ return t.first < from - 1 || t.first > to + 1; });

    for (int i = from; i <= to; i++)
        if (auto &tile { m_tiles[i] }; !tile)
        {
            tile = std::make_unique<Tile>(*this, i);
            tile->layout().setHeight(std::min(float(TileHeight), m_height - float(i * TileHeight)));
        }
}

void BodyView::redraw() noexcept
{
    for (auto &[i, tile] : m_tiles)
        tile->redraw();
}

void BodyView::selectAll() noexcept
{
    if (m_document)
        m_document->selectAll();

    redraw();
}

void BodyView::clearSelection() noexcept
{
    if (!hasSelection())
        return;

    m_document->clearSelection();
    redraw();
}

SkPoint BodyView::pos() const noexcept
{
    const SkPoint p { AKApp::Get()->pointer().pos() };
    return { p.x() - float(worldRect().x()) - padding(), p.y() - float(worldRect().y()) - padding() };
}

void BodyView::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    AKContainer::pointerButtonEvent(e);

    if (!m_document)
        return;

    const SkPoint p { pos() };

    if (e.button == BTN_RIGHT && e.pressed)
    {
        if (onPressed)
            onPressed();

        if (!hasSelection() && m_document->linkAt(p).empty() && m_document->overText(p))
        {
            m_document->selectWord(m_document->positionAt(p));
            redraw();
        }

        if (onContextMenu)
            onContextMenu(m_document->linkAt(p), e);
        return;
    }

    if (e.button != BTN_LEFT)
        return;

    if (e.pressed)
    {
        if (onPressed)
            onPressed();

        const UInt64 now { CZTime::Ms() };
        m_clicks = now - m_lastMs < CZMouseSettings::DoubleClickMs() && SkPoint::Distance(p, m_press) < 5.f ? m_clicks + 1 : 1;
        m_lastMs = now;
        m_press = p;
        m_moved = false;
        m_selecting = true;
        m_anchor = m_document->positionAt(p);

        if (m_clicks == 2)
            m_document->selectWord(m_anchor);
        else if (m_clicks >= 3)
            m_document->selectLine(m_anchor);
        else
            m_document->clearSelection();

        redraw();

        if (scene())
            scene()->setPointerGrab(this);
        return;
    }

    m_selecting = false;

    if (scene() && scene()->pointerGrab() == this)
        scene()->setPointerGrab(nullptr);

    if (!m_moved && m_clicks == 1)
        if (const std::string link { m_document->linkAt(p) }; !link.empty() && onLink)
            onLink(link);
}

void BodyView::pointerMoveEvent(const CZPointerMoveEvent &e)
{
    AKContainer::pointerMoveEvent(e);

    if (!m_document)
        return;

    const SkPoint p { pos() };

    if (!m_selecting)
    {
        setCursor(!m_document->linkAt(p).empty() ? CZCursorShape::Pointer : m_document->overText(p) ? CZCursorShape::Text : CZCursorShape::Default);
        return;
    }

    if (!m_moved && SkPoint::Distance(p, m_press) < 3.f)
        return;

    m_moved = true;

    if (m_clicks == 1)
    {
        m_document->select(m_anchor, m_document->positionAt(p));
        redraw();
    }
}

void BodyView::colorSchemeEvent(const CZColorSchemeEvent &e)
{
    AKContainer::colorSchemeEvent(e);

    if (m_document)
        make();
}

}

#include <App/MessageList.h>
#include <App/Paint.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKScene.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/CZCore.h>
#include <CZ/Core/CZKeymap.h>
#include <CZ/Core/CZMouseSettings.h>
#include <CZ/Core/CZTime.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/Core/Events/CZPointerMoveEvent.h>
#include <CZ/Core/Events/CZWindowStateEvent.h>
#include <CZ/skia/core/SkPaint.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-names.h>
#include <xkbcommon/xkbcommon.h>
#include <algorithm>

using namespace CZ;

namespace ML
{

/* --------------------------------------------- Row --------------------------------------------- */

MessageList::Row::Row(MessageList &list) noexcept : m_list(list)
{
    layout().setHeight(RowHeight);
}

/// @p text in two lines: the first one, and the rest.
static std::pair<std::string, std::string> TwoLines(const std::string &text, const SkFont &font, float width) noexcept
{
    if (Paint::TextWidth(text, font) <= width)
        return { text, "" };

    size_t end { 0 };

    for (size_t next = text.find(' '); ; next = text.find(' ', next + 1))
    {
        if (Paint::TextWidth(std::string_view(text).substr(0, next), font) > width)
            break;

        end = next;

        if (next == std::string::npos)
            break;
    }

    return end == 0 || end == std::string::npos ? std::pair { text, std::string() } : std::pair { text.substr(0, end), text.substr(end + 1) };
}

void MessageList::Row::draw(SkCanvas &c, const SkSize &size)
{
    if (m_index >= m_list.m_items.size())
        return;

    const Item &item { m_list.m_items[m_index] };
    const bool selected { m_list.m_selected.contains(item.id) }, active { m_list.activated() };
    const auto color { [this](const CZAdaptiveColor &c){ return c.resolve(colorScheme()); } };
    const SkColor label { selected && active ? SK_ColorWHITE : color(AKTheme::Label) };
    const SkColor secondary { selected && active ? SkColor(0xD9FFFFFF) : color(AKTheme::SecondaryLabel) };
    static constexpr float Left { 22.f };
    const float right { size.width() - 10.f };
    SkPaint paint;
    paint.setAntiAlias(true);

    if (selected)
    {
        paint.setColor(color(active ? AKTheme::ControlAccent : AKTheme::UnemphasizedSelectedContentBackground));
        c.drawRoundRect(SkRect::MakeWH(size.width(), size.height()), 7.f, 7.f, paint);
    }
    else if (m_index + 1 < m_list.m_items.size() && !m_list.m_selected.contains(m_list.m_items[m_index + 1].id))
    {
        paint.setColor(color(AKTheme::Separator));
        c.drawRect(SkRect::MakeLTRB(Left, size.height() - 1.f, right, size.height()), paint);
    }

    // What it is, before the text
    static const SkFont icons { Paint::FontOf("Material Icons Round", 13.f, 400, false) };
    const auto icon { [&c](const char *glyph, float x, float y, SkColor color){
        SkPaint paint;
        paint.setAntiAlias(true);
        paint.setColor(color);
        c.drawString(glyph, x, y, icons, paint);
    } };
    float y { 8.f };

    if (item.unread)
    {
        paint.setColor(selected && active ? SK_ColorWHITE : color(AKTheme::SystemBlue));
        c.drawCircle(Left / 2.f, 16.f, 4.5f, paint);
    }

    if (item.failed)
        icon("\uE000", 5.f, 39.f, selected && active ? SK_ColorWHITE : color(AKTheme::SystemRed));
    else if (item.answered || item.forwarded)
        icon(item.answered ? "\uE15E" : "\uE154", 5.f, 39.f, secondary);

    // Who and when
    static const SkFont bold { Paint::Font(13.f, 600) }, small { Paint::Font(11.f) }, text { Paint::Font(12.f) };
    const float dateWidth { Paint::TextWidth(item.date, small) };
    Paint::DrawText(c, item.date, right - dateWidth, 20.f, small, secondary);
    float end { right - dateWidth - 8.f };

    if (item.attachments)
    {
        end -= 13.f;
        icon("\uE226", end, 22.f, secondary);
        end -= 4.f;
    }

    if (item.flagged)
    {
        end -= 13.f;
        icon("\uE153", end, 22.f, selected && active ? SK_ColorWHITE : color(AKTheme::SystemOrange));
        end -= 4.f;
    }

    Paint::DrawText(c, Paint::Elide(item.who, bold, end - Left), Left, 20.f, bold, label);
    y = 37.f;

    // What, and how many
    end = right;

    if (item.count > 1)
    {
        const std::string count { std::to_string(item.count) };
        const float width { Paint::TextWidth(count, small) + 20.f };
        paint.setColor(selected && active ? SkColor(0x40FFFFFF) : color(AKTheme::ControlFill));
        c.drawRoundRect(SkRect::MakeXYWH(right - width, 27.f, width, 15.f), 7.5f, 7.5f, paint);
        Paint::DrawText(c, count, right - width + 6.f, 38.5f, small, secondary);
        icon("\uE5CC", right - 14.f, 41.f, secondary);
        end -= width + 6.f;
    }

    Paint::DrawText(c, Paint::Elide(item.subject, text, end - Left), Left, y, text, label);

    const auto [first, second] { TwoLines(item.preview, text, right - Left) };
    Paint::DrawText(c, Paint::Elide(first, text, right - Left), Left, 53.f, text, secondary);

    if (!second.empty())
        Paint::DrawText(c, Paint::Elide(second, text, right - Left), Left, 68.f, text, secondary);
}

/* ----------------------------------------- MessageList ----------------------------------------- */

MessageList::MessageList(AKNode *parent) noexcept : AKListView(parent)
{
    setKeyboardScrolling(false); // The arrow keys move the selection
    setRowHeight(RowHeight);
    setContentPadding(8.f);
    setRowBackground(AKTheme::WindowBackground);
    verticalBar().setRailVisible(false);

    makeCell = [this]{ return std::make_unique<Row>(*this); };
    bindCell = [](AKNode &cell, size_t index){ static_cast<Row&>(cell).show(index); };
}

const MessageList::Item *MessageList::item(const std::string &id) const noexcept
{
    const size_t i { indexOf(id) };
    return i == None ? nullptr : &m_items[i];
}

std::string MessageList::itemOf(const std::string &key) const noexcept
{
    for (const Item &item : m_items)
        if (std::find(item.keys.begin(), item.keys.end(), key) != item.keys.end())
            return item.id;

    return {};
}

void MessageList::setItems(std::vector<Item> items) noexcept
{
    if (items == m_items)
        return;

    const auto was { std::exchange(m_items, std::move(items)) };
    const auto before { m_selected };
    m_selected.clear();

    // A conversation with a new message is still the same one
    for (const std::string &id : before)
        if (const std::string now { itemOf(id) }; !now.empty())
        {
            m_selected.insert(now);

            if (m_anchor == id)
                m_anchor = now;

            if (m_cursor == id)
                m_cursor = now;
        }

    setItemCount(m_items.size());
    reloadItems();

    if (before != m_selected)
        onSelectionChanged.notify();
}

size_t MessageList::indexOf(const std::string &id) const noexcept
{
    for (size_t i = 0; i < m_items.size(); i++)
        if (m_items[i].id == id)
            return i;

    return None;
}

std::vector<std::string> MessageList::selection() const noexcept
{
    std::vector<std::string> out;

    for (const Item &item : m_items)
        if (m_selected.contains(item.id))
            out.push_back(item.id);

    return out;
}

std::vector<std::string> MessageList::selectedKeys() const noexcept
{
    std::vector<std::string> out;

    for (const Item &item : m_items)
        if (m_selected.contains(item.id))
            out.insert(out.end(), item.keys.begin(), item.keys.end());

    return out;
}

std::string MessageList::afterSelection() const noexcept
{
    std::string before, after;
    bool passed { false };

    for (const Item &item : m_items)
        if (m_selected.contains(item.id))
        {
            passed = true;
            after.clear(); // After the last one of them
        }
        else if (!passed)
            before = item.id;
        else if (after.empty())
            after = item.id;

    return after.empty() ? before : after;
}

void MessageList::changed(const std::set<std::string> &before) noexcept
{
    if (before == m_selected)
        return;

    // Also the one above each: the line between them
    for (size_t i = 0; i < m_items.size(); i++)
        if (before.contains(m_items[i].id) != m_selected.contains(m_items[i].id))
        {
            reloadItem(i);

            if (i > 0)
                reloadItem(i - 1);
        }

    onSelectionChanged.notify();
}

void MessageList::select(const std::vector<std::string> &ids, bool reveal) noexcept
{
    const auto before { m_selected };
    m_selected.clear();

    for (const std::string &id : ids)
        if (indexOf(id) != None)
            m_selected.insert(id);

    if (!ids.empty())
    {
        m_anchor = m_cursor = ids.front();

        if (const size_t index { indexOf(ids.front()) }; reveal && index != None)
            scrollToItem(index);
    }

    changed(before);
}

void MessageList::selectAll() noexcept
{
    const auto before { m_selected };

    for (const Item &item : m_items)
        m_selected.insert(item.id);

    changed(before);
}

void MessageList::move(int by, bool extend) noexcept
{
    if (m_items.empty())
        return;

    const size_t at { indexOf(m_cursor) };
    const int64_t from { at == None || m_selected.empty() ? (by > 0 ? -1 : int64_t(m_items.size())) : int64_t(at) };
    const size_t to { size_t(std::clamp<int64_t>(from + by, 0, int64_t(m_items.size()) - 1)) };
    const auto before { m_selected };
    m_cursor = m_items[to].id;

    if (!extend || indexOf(m_anchor) == None)
        m_anchor = m_cursor;

    m_selected.clear();
    const auto [first, last] { std::minmax({ indexOf(m_anchor), to }) };

    for (size_t i = first; i <= last; i++)
        m_selected.insert(m_items[i].id);

    scrollToItem(to);
    changed(before);
}

size_t MessageList::underPointer() const noexcept
{
    const auto index { indexAt(AKApp::Get()->pointer().pos()) };
    return index && *index < m_items.size() ? *index : None;
}

void MessageList::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    AKListView::pointerButtonEvent(e);

    if (e.button == BTN_RIGHT && e.pressed)
    {
        const size_t index { underPointer() };

        if (index != None && !m_selected.contains(m_items[index].id))
            select({ m_items[index].id }, false);

        if (onContextMenu)
            onContextMenu(index == None ? std::string() : m_items[index].id, e);
        return;
    }

    if (e.button != BTN_LEFT)
        return;

    if (!e.pressed)
    {
        const std::string pressed { std::exchange(m_pressed, {}) };
        m_canDrag = false;

        if (std::exchange(m_dragging, false))
        {
            if (scene() && scene()->pointerGrab() == this)
                scene()->setPointerGrab(nullptr);

            if (onDragEnd)
                onDragEnd(true);
        }
        else if (!pressed.empty())
            select({ pressed }, false);

        return;
    }

    const size_t index { underPointer() };

    if (index == None)
    {
        m_lastClick.clear();
        return;
    }

    auto keymap { CZCore::Get()->keymap() };
    const auto held { [&keymap](const char *mod){
        return keymap && xkb_state_mod_name_is_active(keymap->state(), mod, XKB_STATE_MODS_DEPRESSED) > 0; } };
    const std::string id { m_items[index].id };
    const auto before { m_selected };
    m_pressed.clear();

    if (held(XKB_MOD_NAME_CTRL))
    {
        if (!m_selected.erase(id))
            m_selected.insert(id);

        m_anchor = m_cursor = id;
        return changed(before);
    }

    if (held(XKB_MOD_NAME_SHIFT) && indexOf(m_anchor) != None)
    {
        const auto [first, last] { std::minmax({ indexOf(m_anchor), index }) };
        m_selected.clear();

        for (size_t i = first; i <= last; i++)
            m_selected.insert(m_items[i].id);

        m_cursor = id;
        return changed(before);
    }

    m_canDrag = true;
    m_pressPos = AKApp::Get()->pointer().pos();

    const UInt64 now { CZTime::Ms() };
    const bool twice { m_lastClick == id && now - m_lastClickMs < CZMouseSettings::DoubleClickMs() };
    m_lastClick = twice ? std::string() : id;
    m_lastClickMs = now;

    if (m_selected.contains(id) && m_selected.size() > 1)
        m_pressed = id;
    else
        select({ id }, false);

    if (twice && onOpen)
    {
        m_canDrag = false;
        onOpen(id);
    }
}

void MessageList::pointerMoveEvent(const CZPointerMoveEvent &e)
{
    AKListView::pointerMoveEvent(e);

    if (!m_canDrag)
        return;

    const SkPoint pos { AKApp::Get()->pointer().pos() };

    if (!m_dragging && SkPoint::Distance(pos, m_pressPos) < 6.f)
        return;

    // Moves keep coming outside of the list
    if (!std::exchange(m_dragging, true) && scene())
        scene()->setPointerGrab(this);

    if (onDrag)
        onDrag(pos);
}

void MessageList::windowStateEvent(const CZWindowStateEvent &e)
{
    AKListView::windowStateEvent(e);
    reloadItems();
}

}

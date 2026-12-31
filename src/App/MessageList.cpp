#include <App/MessageList.h>
#include <App/Paint.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKScene.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/CZCore.h>
#include <CZ/Core/CZMouseSettings.h>
#include <CZ/Core/CZTime.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/Core/Events/CZPointerMoveEvent.h>
#include <CZ/Core/Events/CZWindowStateEvent.h>
#include <CZ/skia/core/SkPaint.h>
#include <xkbcommon/xkbcommon-names.h>
#include <xkbcommon/xkbcommon.h>
#include <algorithm>
#include <string_view>
#include <unordered_map>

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
    const bool selected { m_list.selected(item.id) }, active { m_list.activated() };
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
    else if (m_index + 1 < m_list.m_items.size() && !m_list.selected(m_list.m_items[m_index + 1].id))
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

MessageList::MessageList(AKNode *parent) noexcept : AKSelectableList(parent)
{
    setBindsRowAbove(true); // It draws the line between them
    setRowHeight(RowHeight);
    setContentPadding(8.f);
    setRowBackground(AKTheme::WindowBackground);
    verticalBar().setRailVisible(false);

    makeCell = [this]{ return std::make_unique<Row>(*this); };
    bindCell = [](AKNode &cell, size_t index){ static_cast<Row&>(cell).show(index); };
}

const MessageList::Item *MessageList::item(const std::string &id) const noexcept
{
    const size_t i { m_selection.indexOf(id) };
    return i == AKSelection::None ? nullptr : &m_items[i];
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

    m_items = std::move(items);

    std::vector<std::string> ids;
    ids.reserve(m_items.size());

    for (const Item &item : m_items)
        ids.push_back(item.id);

    // A conversation with a new message is still the same one
    if (const auto selected { AKSelection::Ids(m_selection.selected()) }; !selected.empty())
    {
        std::unordered_map<std::string_view, const std::string*> itemOfKey; // Many may be selected

        for (const Item &item : m_items)
            for (const std::string &key : item.keys)
                itemOfKey.emplace(key, &item.id);

        for (const std::string &id : selected)
            if (const auto now { itemOfKey.find(id) }; now != itemOfKey.end() && *now->second != id)
                m_selection.rename(id, *now->second);
    }

    setRows(std::move(ids));
}

std::vector<std::string> MessageList::selectedKeys() const noexcept
{
    std::vector<std::string> out;

    for (const Item &item : m_items)
        if (selected(item.id))
            out.insert(out.end(), item.keys.begin(), item.keys.end());

    return out;
}

std::string MessageList::afterSelection() const noexcept
{
    std::string before, after;
    bool passed { false };

    for (const Item &item : m_items)
        if (selected(item.id))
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

}

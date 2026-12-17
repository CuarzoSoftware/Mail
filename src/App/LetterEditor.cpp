#include <App/LetterEditor.h>
#include <App/Paint.h>
#include <Model/Text.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKClipboard.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/CZKeymap.h>
#include <CZ/Core/CZWeak.h>
#include <CZ/Core/Events/CZKeyboardKeyEvent.h>
#include <linux/input-event-codes.h>
#include <algorithm>
#include <cmath>

using namespace CZ;

namespace ML
{

static constexpr const char *PlainTypes[] { "text/plain;charset=utf-8", "UTF8_STRING", "text/plain" };

LetterEditor::LetterEditor(AKNode *parent) noexcept : AKCoreTextEditor("", parent)
{
    setFontSize(13.f);
    setEditable(true);
    setMultiline(true);
    setRich(true);
    setTextColor(AKTheme::Label);
    setContextMenuEnabled(false); // The compose window's own (with the styles)
}

void LetterEditor::learn(const Attachment &a) noexcept
{
    if (a.id.empty() || m_pictures.contains(a.id))
        return;

    auto picture { std::make_shared<AKTextPicture>() };
    picture->image = Paint::Picture(a.data);
    picture->id = a.id;

    if (!picture->image)
        return;

    picture->size = SkSize::Make(picture->image->dimensions());
    m_pictures[a.id] = std::move(picture);
}

void LetterEditor::load(const Rich &rich, const std::vector<Attachment> &files) noexcept
{
    for (const Attachment &a : files)
        if (a.shown)
            learn(a);

    setRichText(toKay(rich));
}

std::shared_ptr<const AKTextPicture> LetterEditor::sized(const std::shared_ptr<const AKTextPicture> &picture, int width) noexcept
{
    if (width <= 0 || width == picture->image->width())
        return picture;

    auto copy { std::make_shared<AKTextPicture>(*picture) };
    copy->size = SkSize::Make(float(width), float(picture->image->height()) * float(width) / float(picture->image->width()));
    return copy;
}

bool LetterEditor::insert(const Attachment &picture, int width) noexcept
{
    learn(picture);
    const auto it { m_pictures.find(picture.id) };

    if (it == m_pictures.end())
        return false;

    insertPicture(sized(it->second, width));
    return true;
}

AKRichText LetterEditor::toKay(const Rich &rich) const noexcept
{
    AKRichText out;
    out.lines.clear();

    for (size_t i = 0; i < rich.lines.size(); i++)
    {
        const Rich::Line &line { rich.lines[i] };
        AKLineStyle style;
        style.align = AKLineStyle::Align(line.align);
        style.list = AKLineStyle::List(line.list);
        style.indent = line.indent;
        style.quote = line.quote;

        // The break is of the line it ends
        if (i > 0)
            out.add("\n", out.runs.empty() || out.runs.back().style.picture ? AKCharStyle() : AKCharStyle(out.runs.back().style));

        if (i > 0)
            out.lines.back() = style;
        else
            out.lines = { style };

        for (const Rich::Run &run : line.runs)
        {
            AKCharStyle s;
            s.bold = run.style.bold;
            s.italic = run.style.italic;
            s.underline = run.style.underline;
            s.strikethrough = run.style.strike;
            s.family = run.style.family;
            s.size = run.style.size;
            s.color = run.style.color;
            s.link = run.style.link;

            if (run.style.picture.empty())
                out.add(run.text, s);
            else if (const auto it { m_pictures.find(run.style.picture) }; it != m_pictures.end())
            {
                s.picture = sized(it->second, run.style.width);
                out.add(AKRichText::Object, s);
            }
        }
    }

    return out;
}

Rich LetterEditor::fromKay(const AKRichText &text) const noexcept
{
    Rich out;
    const auto line { [&out, &text]{
        const AKLineStyle style { out.lines.size() < text.lines.size() ? text.lines[out.lines.size()] : AKLineStyle() };
        Rich::Line &l { out.lines.emplace_back() };
        l.align = Rich::Align(style.align);
        l.list = Rich::List(style.list);
        l.indent = style.indent;
        l.quote = style.quote;
    } };
    size_t at { 0 };
    line();

    for (const AKRichText::Run &run : text.runs)
    {
        Rich::Style s;
        s.bold = run.style.bold;
        s.italic = run.style.italic;
        s.underline = run.style.underline;
        s.strike = run.style.strikethrough;
        s.family = run.style.family;
        s.size = run.style.size;
        s.color = run.style.color;
        s.link = run.style.link;
        const std::string_view part { std::string_view(text.text).substr(at, run.length) };
        at += run.length;

        if (run.style.picture)
        {
            s = {};
            s.picture = run.style.picture->id;

            if (const int width { int(std::lround(run.style.picture->size.width())) }; width != run.style.picture->image->width())
                s.width = width;

            for (size_t i = 0; i + 3 <= part.size(); i += 3)
                out.lines.back().add("", s);

            continue;
        }

        for (size_t i = 0; i <= part.size(); )
        {
            const size_t end { std::min(part.find('\n', i), part.size()) };
            out.lines.back().add(part.substr(i, end - i), s);

            if (end < part.size())
                line();

            i = end + 1;
        }
    }

    return out;
}

/* ------------------------------------------ Clipboard ------------------------------------------ */

bool LetterEditor::copy(const CZInputEvent &e) noexcept
{
    auto *clipboard { AKApp::Get()->clipboard() };

    if (!clipboard || !hasSelection())
        return false;

    const Rich rich { fromKay(richText(selectionStart(), selectionEnd())) };
    std::string text;

    for (const Rich::Line &line : rich.lines)
    {
        text += &line == &rich.lines.front() ? "" : "\n";

        for (const Rich::Run &run : line.runs)
            text += run.text;
    }

    std::vector<AKClipboard::Format> formats { { "text/html", rich.html() } };

    for (const char *type : PlainTypes)
        formats.emplace_back(type, text);

    clipboard->setData(formats, e);
    return true;
}

void LetterEditor::paste(bool plain) noexcept
{
    auto *clipboard { AKApp::Get()->clipboard() };

    if (!clipboard)
        return;

    std::vector<std::string> types;

    if (!plain)
        types = { "text/html" };

    types.insert(types.end(), std::begin(PlainTypes), std::end(PlainTypes));

    if (!plain)
    {
        // A picture copied in a browser is also HTML: its address, that isn't what's wanted
        const std::vector<std::string> has { clipboard->mimeTypes() };
        const auto any { [&has](const char *type){ return std::find(has.begin(), has.end(), type) != has.end(); } };
        const bool text { std::any_of(std::begin(PlainTypes), std::end(PlainTypes), any) };
        types.insert(text ? types.end() : types.begin(), { "image/png", "image/jpeg", "image/webp", "image/gif" });
    }

    clipboard->requestData(types, [self = CZWeak<LetterEditor>(this)](std::optional<AKClipboard::Format> data) {
        if (!self || !data || data->second.empty())
            return;

        if (data->first.starts_with("image/"))
        {
            if (self->onPicture)
                self->onPicture(data->first, data->second);
            return;
        }

        if (data->first != "text/html")
        {
            std::string text { data->second };
            std::erase(text, '\r');
            return self->AKCoreTextEditor::insert(text);
        }

        const Rich rich { Rich::FromHtml(data->second) };

        if (!rich.lines.empty())
            self->insertRichText(self->toKay(rich));
    });
}

void LetterEditor::keyboardKeyEvent(const CZKeyboardKeyEvent &e)
{
    if (e.isPressed && e.code == KEY_V && CZKeymap::CtrlHeld() && CZKeymap::ShiftHeld())
    {
        e.accept();
        return paste(true);
    }

    AKCoreTextEditor::keyboardKeyEvent(e);
}

}

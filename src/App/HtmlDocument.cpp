#include <App/HtmlDocument.h>
#include <App/Paint.h>
#include <CZ/skia/core/SkFontMetrics.h>
#include <CZ/skia/core/SkPaint.h>
#include <CZ/skia/core/SkPathBuilder.h>
#include <CZ/skia/core/SkPathEffect.h>
#include <CZ/skia/core/SkRRect.h>
#include <CZ/skia/core/SkSamplingOptions.h>
#include <CZ/skia/effects/SkDashPathEffect.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ML
{

static SkColor ColorOf(const litehtml::web_color &c) noexcept
{
    return SkColorSetARGB(c.alpha, c.red, c.green, c.blue);
}

static SkRect RectOf(const litehtml::position &p) noexcept
{
    return SkRect::MakeXYWH(float(p.x), float(p.y), float(p.width), float(p.height));
}

static std::string Css(SkColor c) noexcept
{
    char text[40];
    snprintf(text, sizeof(text), "rgba(%d,%d,%d,%.3f)", int(SkColorGetR(c)), int(SkColorGetG(c)), int(SkColorGetB(c)), double(SkColorGetA(c)) / 255.);
    return text;
}

/// The message chose its colors: shown as it was made, over white.
static bool HasColors(const std::string &html) noexcept
{
    const std::string lower { Lower(html) };

    for (const char *mark : { "bgcolor", "background", "<font color", " color=" })
        if (lower.find(mark) != std::string::npos)
            return true;

    // "color:" of anything but black, what some apps write everywhere
    for (size_t i = lower.find("color:"); i != std::string::npos; i = lower.find("color:", i + 6))
    {
        const std::string value { Trim(std::string_view(lower).substr(i + 6, 20)) };

        if (i > 0 && lower[i - 1] == '-')
            continue;

        if (!value.starts_with("#000") && !value.starts_with("black") && !value.starts_with("rgb(0,0,0)") && !value.starts_with("rgb(0, 0, 0)") &&
            !value.starts_with("inherit") && !value.starts_with("windowtext"))
            return true;
    }

    return false;
}

HtmlDocument::HtmlDocument(std::shared_ptr<const Mail> mail, const Look &look, bool remote) noexcept :
    m_mail(std::move(mail)), m_look(look), m_remote(remote)
{
    m_paper = m_mail->rich && HasColors(m_mail->html);

    // Over white, whatever the windows are like
    if (m_paper)
    {
        m_look.text = 0xFF000000;
        m_look.link = 0xFF0068DA;
        m_look.secondary = 0xFF6E6E73;
        m_look.selection = 0xFFB3D7FF;
    }

    const std::string quote { m_look.dark && !m_paper ? "#7d7aff" : "#5856d6" }, deeper { m_look.dark && !m_paper ? "#30d158" : "#248a3d" };
    const std::string style {
        "html,body{margin:0;padding:0;color:" + Css(m_look.text) + "}"
        "body{line-height:1.35}"
        "body>p:first-child,body>div:first-child>p:first-child{margin-top:0}"
        "a,a:link{color:" + Css(m_look.link) + ";text-decoration:underline}"
        "hr{border:0;border-top:1px solid " + Css(m_look.secondary) + "}"
        "pre,code,tt{font-family:monospace}"
        "img[src^=\"cid:\"]{max-width:100%}td img[src^=\"cid:\"]{max-width:none}" // Photos, not the ones of layouts
        "blockquote[type=cite],blockquote.gmail_quote{margin:0 0 0 2px;padding:0 0 0 10px;border-left:2px solid " + quote + ";color:" + quote + "}"
        "blockquote[type=cite] blockquote[type=cite]{border-left-color:" + deeper + ";color:" + deeper + "}" };

    std::string html { TameHtml(m_mail->html) };

    // It's made from what anyone sends
    try
    {
        m_document = litehtml::document::createFromString(html.c_str(), this, (litehtml::master_css + style).c_str(), "");
    }
    catch (const std::exception &)
    {
        m_document = litehtml::document::createFromString(TextToHtml(m_mail->text).c_str(), this, (litehtml::master_css + style).c_str(), "");
    }
}

HtmlDocument::~HtmlDocument() noexcept
{
    m_document.reset(); // While there's who deletes its fonts
}

float HtmlDocument::layout(float width) noexcept
{
    if (!m_document)
        return 0.f;

    m_width = std::max(60.f, width);

    try
    {
        m_document->render(int(m_width));
        m_scale = 1.f;

        // Made for a wider window: smaller, so all of it is seen
        if (const int needs { m_document->content_width() }; needs > int(m_width) + 1)
            m_scale = std::clamp(m_width / float(needs), 0.5f, 1.f);

        // Tables may shrink less than that: the rest is cut
        m_height = std::ceil(float(std::max(m_document->height(), m_document->content_height())) * m_scale);
        record();
    }
    catch (const std::exception &)
    {
        m_height = 0.f;
    }

    return m_height;
}

void HtmlDocument::record() noexcept
{
    m_runs.clear();
    m_recording = true;
    const litehtml::position all { 0, 0, 1 << 20, 1 << 26 };
    m_document->draw(0, 0, 0, &all);
    m_recording = false;

    const auto keep { [this](Position &p){
        p.run = m_runs.empty() ? 0 : std::min(p.run, m_runs.size() - 1);
        p.offset = m_runs.empty() ? 0 : std::min(p.offset, m_runs[p.run].text.size());
    } };
    keep(m_from);
    keep(m_to);
}

void HtmlDocument::draw(SkCanvas &canvas, const SkRect &clip) noexcept
{
    if (!m_document)
        return;

    canvas.save();
    canvas.scale(m_scale, m_scale);
    m_canvas = &canvas;

    if (hasSelection())
    {
        SkPaint paint;
        paint.setColor(m_look.selection);

        for (size_t i = m_from.run; i <= m_to.run && i < m_runs.size(); i++)
        {
            const Run &r { m_runs[i] };
            const float from { i == m_from.run ? offsetX(r, m_from.offset) : 0.f };
            float to { i == m_to.run ? offsetX(r, m_to.offset) : r.rect.width() };

            // Up to the next one, in the same line
            if (i < m_to.run && i + 1 < m_runs.size() && std::abs(m_runs[i + 1].rect.centerY() - r.rect.centerY()) < r.rect.height() / 2.f && m_runs[i + 1].rect.left() > r.rect.left())
                to = std::min(m_runs[i + 1].rect.left() - r.rect.left(), to + 30.f);

            if (to > from)
                canvas.drawRect(SkRect::MakeXYWH(r.rect.left() + from, r.rect.top(), to - from, r.rect.height()), paint);
        }
    }

    const litehtml::position where { int(std::floor(clip.left() / m_scale)), int(std::floor(clip.top() / m_scale)),
                                     int(std::ceil(clip.width() / m_scale)) + 2, int(std::ceil(clip.height() / m_scale)) + 2 };

    try
    {
        m_document->draw(1, 0, 0, &where);
    }
    catch (const std::exception &)
    {
    }

    m_canvas = nullptr;
    canvas.restore();
}

std::string HtmlDocument::linkAt(SkPoint pos) noexcept
{
    if (!m_document)
        return {};

    pos.scale(1.f / m_scale);
    litehtml::position::vector boxes;
    m_clicked.clear();
    m_document->on_mouse_over(int(pos.x()), int(pos.y()), int(pos.x()), int(pos.y()), boxes);

    for (litehtml::element::const_ptr e { m_document->get_over_element() }; e; e = e->parent())
        if (const char *href { e->get_attr("href") }; href && std::string_view(e->get_tagName()) == "a")
            return Trim(href);

    return {};
}

/* ------------------------------------------ Selection ------------------------------------------ */

float HtmlDocument::offsetX(const Run &r, size_t offset) const noexcept
{
    return offset >= r.text.size() ? r.rect.width() : Paint::TextWidth(std::string_view(r.text).substr(0, offset), r.font->font);
}

HtmlDocument::Position HtmlDocument::positionAt(SkPoint pos) const noexcept
{
    pos.scale(1.f / m_scale);

    if (m_runs.empty())
        return {};

    // The closest one, of the closest line
    size_t best { 0 };
    float bestY { 1e9f }, bestX { 1e9f };

    for (size_t i = 0; i < m_runs.size(); i++)
    {
        const SkRect &r { m_runs[i].rect };
        const float dy { pos.y() < r.top() ? r.top() - pos.y() : pos.y() > r.bottom() ? pos.y() - r.bottom() : 0.f };
        const float dx { pos.x() < r.left() ? r.left() - pos.x() : pos.x() > r.right() ? pos.x() - r.right() : 0.f };

        if (dy < bestY - 0.5f || (dy < bestY + 0.5f && dx < bestX))
        {
            best = i;
            bestY = dy;
            bestX = dx;
        }
    }

    const Run &r { m_runs[best] };
    const float x { pos.x() - r.rect.left() };

    if (x <= 0.f || pos.y() < r.rect.top() - r.rect.height())
        return { best, 0 };

    size_t at { 0 };

    for (size_t next = 0; at < r.text.size(); at = next)
    {
        next = at + 1;

        while (next < r.text.size() && (uint8_t(r.text[next]) & 0xC0) == 0x80)
            next++;

        if (x < (offsetX(r, at) + offsetX(r, next)) / 2.f)
            return { best, at };
    }

    return { best, r.text.size() };
}

bool HtmlDocument::overText(SkPoint pos) const noexcept
{
    pos.scale(1.f / m_scale);
    return std::any_of(m_runs.begin(), m_runs.end(), [&pos](const Run &r){ return r.rect.makeOutset(3.f, 1.f).contains(pos.x(), pos.y()); });
}

void HtmlDocument::select(Position a, Position b) noexcept
{
    m_from = std::min(a, b);
    m_to = std::max(a, b);
}

void HtmlDocument::selectWord(Position at) noexcept
{
    if (at.run >= m_runs.size())
        return;

    const std::string &text { m_runs[at.run].text };
    const auto part { [](char c){ return std::isalnum(uint8_t(c)) || uint8_t(c) >= 0x80 || c == '_' || c == '\''; } };
    size_t from { std::min(at.offset, text.size()) }, to { from };

    while (from > 0 && part(text[from - 1]))
        from--;

    while (to < text.size() && part(text[to]))
        to++;

    // Punctuation
    if (from == to)
    {
        from = 0;
        to = text.size();
    }

    m_from = { at.run, from };
    m_to = { at.run, to };
}

void HtmlDocument::selectLine(Position at) noexcept
{
    if (at.run >= m_runs.size())
        return;

    const float y { m_runs[at.run].rect.centerY() };
    const auto same { [&](size_t i){ return std::abs(m_runs[i].rect.centerY() - y) < m_runs[at.run].rect.height() / 2.f; } };
    size_t from { at.run }, to { at.run };

    while (from > 0 && same(from - 1))
        from--;

    while (to + 1 < m_runs.size() && same(to + 1))
        to++;

    m_from = { from, 0 };
    m_to = { to, m_runs[to].text.size() };
}

void HtmlDocument::selectAll() noexcept
{
    if (m_runs.empty())
        return;

    m_from = {};
    m_to = { m_runs.size() - 1, m_runs.back().text.size() };
}

std::string HtmlDocument::selectedText() const noexcept
{
    std::string out;

    if (!hasSelection())
        return out;

    for (size_t i = m_from.run; i <= m_to.run && i < m_runs.size(); i++)
    {
        const Run &r { m_runs[i] };

        if (i > m_from.run)
        {
            const SkRect &before { m_runs[i - 1].rect };
            const float down { r.rect.centerY() - before.centerY() };

            if (std::abs(down) > r.rect.height() / 2.f)
            {
                // Wrapped, or another one
                while (!out.empty() && out.back() == ' ')
                    out.pop_back();

                const bool wrapped { down > 0.f && down < r.rect.height() * 1.6f && before.right() + r.rect.width() > m_width / m_scale * 0.98f };
                out += wrapped ? " " : down > r.rect.height() * 1.9f ? "\n\n" : "\n";
            }
            else if (r.rect.left() - before.right() > 1.5f && !out.ends_with(' ') && r.text != " ")
                out += r.rect.left() - before.right() > 14.f ? "\t" : " ";
        }

        const size_t from { i == m_from.run ? m_from.offset : 0 }, to { i == m_to.run ? m_to.offset : r.text.size() };

        if (to > from)
            out += r.text.substr(from, to - from);
    }

    return out;
}

/* ------------------------------------------- Pictures ------------------------------------------- */

sk_sp<SkImage> HtmlDocument::picture(const std::string &url) noexcept
{
    const auto it { m_pictures.find(url) };
    return it == m_pictures.end() ? nullptr : it->second;
}

void HtmlDocument::load_image(const char *src, const char *, bool)
{
    const std::string url { src ? Trim(src) : "" };

    if (url.empty() || m_pictures.contains(url))
        return;

    m_pictures[url] = nullptr;

    if (StartsWithNoCase(url, "cid:"))
    {
        const std::string id { DecodeFile(std::string_view(url).substr(4)) };

        for (const Attachment &a : m_mail->attachments)
            if (a.id == id)
                m_pictures[url] = Paint::Picture(a.data);
        return;
    }

    if (StartsWithNoCase(url, "data:"))
    {
        if (const auto comma { url.find(',') }; comma != std::string::npos)
        {
            const std::string data { url.substr(comma + 1) };
            m_pictures[url] = Paint::Picture(url.substr(0, comma).find("base64") != std::string::npos ? DecodeBase64(data) : DecodeFile(data));
        }
        return;
    }

    if (!StartsWithNoCase(url, "http://") && !StartsWithNoCase(url, "https://") && !url.starts_with("//"))
        return;

    if (!m_remote)
    {
        m_blocked = true;
        return;
    }

    Loader::Get(url.starts_with("//") ? "https:" + url : url, [this, url, alive { std::weak_ptr<int>(m_alive) }](const std::string &data){
        if (alive.expired() || data.empty())
            return;

        m_pictures[url] = Paint::Picture(data);

        if (m_pictures[url] && onPicture)
            onPicture();
    });
}

void HtmlDocument::get_image_size(const char *src, const char *, litehtml::size &sz)
{
    const auto image { picture(src ? Trim(src) : "") };
    sz.width = image ? image->width() : 0;
    sz.height = image ? image->height() : 0;
}

/* ------------------------------------------- litehtml ------------------------------------------- */

litehtml::uint_ptr HtmlDocument::create_font(const char *faceName, int size, int weight, litehtml::font_style italic, unsigned int decoration, litehtml::font_metrics *fm)
{
    auto *item { new FontItem { Paint::FontOf(faceName ? faceName : "", float(std::clamp(size, 1, 300)), std::clamp(weight, 100, 900), italic == litehtml::font_style_italic),
                                0, 0, 0, (decoration & litehtml::font_decoration_underline) != 0, (decoration & litehtml::font_decoration_linethrough) != 0,
                                (decoration & litehtml::font_decoration_overline) != 0, {} } };
    SkFontMetrics m;
    item->font.getMetrics(&m);
    item->ascent = int(std::round(-m.fAscent));
    item->descent = int(std::round(m.fDescent));
    item->height = item->ascent + item->descent;

    if (fm)
    {
        fm->ascent = item->ascent;
        fm->descent = item->descent;
        fm->height = item->height;
        fm->x_height = int(m.fXHeight);
        fm->draw_spaces = item->underline || item->strike || item->overline;
    }

    return litehtml::uint_ptr(item);
}

void HtmlDocument::delete_font(litehtml::uint_ptr font)
{
    delete reinterpret_cast<FontItem*>(font);
}

int HtmlDocument::text_width(const char *text, litehtml::uint_ptr font)
{
    auto &item { *reinterpret_cast<FontItem*>(font) };
    const auto [it, added] { item.widths.try_emplace(text, 0) };

    if (added)
        it->second = int(std::ceil(Paint::TextWidth(text, item.font) - 0.3f));

    return it->second;
}

void HtmlDocument::draw_text(litehtml::uint_ptr, const char *text, litehtml::uint_ptr font, litehtml::web_color color, const litehtml::position &pos)
{
    auto &item { *reinterpret_cast<FontItem*>(font) };

    if (m_recording)
    {
        m_runs.push_back({ text, RectOf(pos), &item });
        return;
    }

    if (!m_canvas)
        return;

    const SkColor c { ColorOf(color) };
    const float baseline { float(pos.y + pos.height - item.descent) };
    Paint::DrawText(*m_canvas, text, float(pos.x), baseline, item.font, c);
    SkPaint line;
    line.setColor(c);
    line.setAntiAlias(true);
    const float thick { std::max(1.f, std::round(item.font.getSize() / 16.f)) };

    if (item.underline)
        m_canvas->drawRect(SkRect::MakeXYWH(float(pos.x), baseline + std::max(1.f, std::round(item.font.getSize() / 10.f)), float(pos.width), thick), line);
    if (item.strike)
        m_canvas->drawRect(SkRect::MakeXYWH(float(pos.x), baseline - std::round(item.font.getSize() * 0.3f), float(pos.width), thick), line);
    if (item.overline)
        m_canvas->drawRect(SkRect::MakeXYWH(float(pos.x), float(pos.y), float(pos.width), thick), line);
}

int HtmlDocument::pt_to_px(int pt) const
{
    return int(std::round(float(pt) * 96.f / 72.f));
}

void HtmlDocument::split_text(const char *text, const std::function<void(const char*)> &word, const std::function<void(const char*)> &space)
{
    // Long words (links) may be cut anywhere that isn't too bad
    static constexpr size_t Long { 36 };

    litehtml::document_container::split_text(text, [&word](const char *w){
        std::string_view rest { w };

        while (rest.size() > Long)
        {
            size_t cut { rest.find_last_of("/?&=-_.,;", Long - 1) };
            cut = cut == std::string_view::npos || cut < Long / 2 ? Long - 1 : cut;
            cut++;

            while (cut < rest.size() && (uint8_t(rest[cut]) & 0xC0) == 0x80)
                cut++;

            word(std::string(rest.substr(0, cut)).c_str());
            rest.remove_prefix(cut);
        }

        if (!rest.empty())
            word(std::string(rest).c_str());
    }, space);
}

static std::string Roman(int n) noexcept
{
    std::string out;

    for (const auto &[value, text] : { std::pair { 1000, "m" }, { 900, "cm" }, { 500, "d" }, { 400, "cd" }, { 100, "c" }, { 90, "xc" }, { 50, "l" },
                                       { 40, "xl" }, { 10, "x" }, { 9, "ix" }, { 5, "v" }, { 4, "iv" }, { 1, "i" } })
        for (; n >= value && out.size() < 30; n -= value)
            out += text;

    return out;
}

void HtmlDocument::draw_list_marker(litehtml::uint_ptr, const litehtml::list_marker &m)
{
    const SkRect box { RectOf(m.pos) };
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(ColorOf(m.color));

    if (m.index >= 0)
    {
        std::string text;

        switch (m.marker_type)
        {
        case litehtml::list_style_type_lower_alpha:
        case litehtml::list_style_type_lower_latin: text = std::string(1, char('a' + std::max(0, m.index - 1) % 26)); break;
        case litehtml::list_style_type_upper_alpha:
        case litehtml::list_style_type_upper_latin: text = std::string(1, char('A' + std::max(0, m.index - 1) % 26)); break;
        case litehtml::list_style_type_lower_roman: text = Roman(m.index); break;
        case litehtml::list_style_type_upper_roman:
            text = Roman(m.index);
            for (char &c : text)
                c = char(std::toupper(c));
            break;
        default: text = std::to_string(m.index); break;
        }

        text += ".";
        auto &item { *reinterpret_cast<FontItem*>(m.font) };
        const float width { Paint::TextWidth(text, item.font) };

        // Beside the text, not under it
        const float x { box.right() - width };

        if (m_recording)
            m_runs.push_back({ text + " ", SkRect::MakeXYWH(x, box.top(), width, float(item.height)), &item });
        else if (m_canvas)
            Paint::DrawText(*m_canvas, text, x, box.top() + float(item.ascent) + std::max(0.f, (std::min(box.height(), float(item.height) * 1.35f) - float(item.height)) / 2.f), item.font, ColorOf(m.color));
        return;
    }

    if (m_recording || !m_canvas)
        return;

    const SkRect dot { SkRect::MakeXYWH(box.centerX() - 2.5f, box.centerY() - 2.5f, 5.f, 5.f) };

    switch (m.marker_type)
    {
    case litehtml::list_style_type_square:
        m_canvas->drawRect(dot, paint);
        break;
    case litehtml::list_style_type_circle:
        paint.setStyle(SkPaint::kStroke_Style);
        m_canvas->drawOval(dot, paint);
        break;
    case litehtml::list_style_type_none:
        break;
    default:
        m_canvas->drawOval(dot, paint);
    }
}

static SkRRect Rounded(const litehtml::position &p, const litehtml::border_radiuses &r) noexcept
{
    SkRRect out;
    const SkVector radii[4] { { float(r.top_left_x), float(r.top_left_y) }, { float(r.top_right_x), float(r.top_right_y) },
                              { float(r.bottom_right_x), float(r.bottom_right_y) }, { float(r.bottom_left_x), float(r.bottom_left_y) } };
    out.setRectRadii(RectOf(p), radii);
    return out;
}

void HtmlDocument::draw_background(litehtml::uint_ptr, const std::vector<litehtml::background_paint> &layers)
{
    if (m_recording || !m_canvas || layers.empty())
        return;

    SkPaint paint;
    paint.setAntiAlias(true);

    if (const auto &last { layers.back() }; last.color.alpha)
    {
        paint.setColor(ColorOf(last.color));
        m_canvas->drawRRect(Rounded(last.border_box, last.border_radius), paint);
    }

    for (auto it = layers.rbegin(); it != layers.rend(); it++)
    {
        const litehtml::background_paint &b { *it };

        if (b.image.empty() || b.image_size.width <= 0 || b.image_size.height <= 0)
            continue;

        const SkRect one { SkRect::MakeXYWH(float(b.position_x), float(b.position_y), float(b.image_size.width), float(b.image_size.height)) };
        const auto image { picture(Trim(b.image)) };

        if (!image)
        {
            // Where a picture goes
            if (b.repeat == litehtml::background_repeat_no_repeat && one.width() > 8.f && one.height() > 8.f)
            {
                SkPaint frame;
                frame.setAntiAlias(true);
                frame.setStyle(SkPaint::kStroke_Style);
                frame.setColor(SkColorSetA(m_look.secondary, 70));
                m_canvas->drawRoundRect(one.makeInset(0.5f, 0.5f), 3.f, 3.f, frame);
            }
            continue;
        }

        const SkSamplingOptions sampling { SkFilterMode::kLinear, SkMipmapMode::kLinear };
        m_canvas->save();
        m_canvas->clipRRect(Rounded(b.border_box, b.border_radius), true);
        m_canvas->clipRect(RectOf(b.clip_box));

        if (b.repeat == litehtml::background_repeat_no_repeat)
            m_canvas->drawImageRect(image, one, sampling);
        else
        {
            // Around it, over all the box
            SkRect clip { m_canvas->getLocalClipBounds() };
            const bool x { b.repeat != litehtml::background_repeat_repeat_y }, y { b.repeat != litehtml::background_repeat_repeat_x };
            const float left { x ? one.left() - std::ceil((one.left() - clip.left()) / one.width()) * one.width() : one.left() };
            const float top { y ? one.top() - std::ceil((one.top() - clip.top()) / one.height()) * one.height() : one.top() };
            int drawn { 0 };

            for (float yy = top; yy < (y ? clip.bottom() : top + 1.f); yy += one.height())
                for (float xx = left; xx < (x ? clip.right() : left + 1.f) && drawn < 4000; xx += one.width(), drawn++)
                    m_canvas->drawImageRect(image, SkRect::MakeXYWH(xx, yy, one.width(), one.height()), sampling);
        }

        m_canvas->restore();
    }
}

void HtmlDocument::draw_borders(litehtml::uint_ptr, const litehtml::borders &b, const litehtml::position &pos, bool)
{
    if (m_recording || !m_canvas)
        return;

    const auto shown { [](const litehtml::border &s){ return s.width > 0 && s.style > litehtml::border_style_hidden && s.color.alpha; } };
    const SkRect box { RectOf(pos) };
    SkPaint paint;
    paint.setAntiAlias(true);

    // The same all around
    if (shown(b.left) && b.left.width == b.right.width && b.left.width == b.top.width && b.left.width == b.bottom.width && b.left.style == litehtml::border_style_solid &&
        b.left.color == b.right.color && b.left.color == b.top.color && b.left.color == b.bottom.color && b.left.style == b.right.style && b.left.style == b.top.style && b.left.style == b.bottom.style)
    {
        SkRRect outer { Rounded(pos, b.radius) }, inner;
        outer.inset(float(b.left.width), float(b.left.width), &inner);
        paint.setColor(ColorOf(b.left.color));
        m_canvas->drawDRRect(outer, inner, paint);
        return;
    }

    const float l { shown(b.left) ? float(b.left.width) : 0.f }, t { shown(b.top) ? float(b.top.width) : 0.f },
                r { shown(b.right) ? float(b.right.width) : 0.f }, bt { shown(b.bottom) ? float(b.bottom.width) : 0.f };
    const auto side { [&](const litehtml::border &s, std::initializer_list<SkPoint> points, SkPoint from, SkPoint to){
        if (!shown(s))
            return;

        SkPaint p { paint };
        p.setColor(ColorOf(s.color));

        if (s.style == litehtml::border_style_dotted || s.style == litehtml::border_style_dashed)
        {
            const float w { float(s.width) }, on { s.style == litehtml::border_style_dotted ? w : w * 3.f };
            const SkScalar dashes[] { on, on };
            p.setStyle(SkPaint::kStroke_Style);
            p.setStrokeWidth(w);
            p.setPathEffect(SkDashPathEffect::Make(dashes, 2, 0.f));
            m_canvas->drawLine(from, to, p);
            return;
        }

        SkPathBuilder path;
        bool first { true };

        for (const SkPoint &point : points)
        {
            first ? path.moveTo(point) : path.lineTo(point);
            first = false;
        }

        path.close();
        p.setAntiAlias(l > 0.f && t > 0.f);
        m_canvas->drawPath(path.detach(), p);
    } };

    side(b.top, { { box.left(), box.top() }, { box.right(), box.top() }, { box.right() - r, box.top() + t }, { box.left() + l, box.top() + t } },
         { box.left(), box.top() + t / 2.f }, { box.right(), box.top() + t / 2.f });
    side(b.bottom, { { box.left(), box.bottom() }, { box.right(), box.bottom() }, { box.right() - r, box.bottom() - bt }, { box.left() + l, box.bottom() - bt } },
         { box.left(), box.bottom() - bt / 2.f }, { box.right(), box.bottom() - bt / 2.f });
    side(b.left, { { box.left(), box.top() }, { box.left() + l, box.top() + t }, { box.left() + l, box.bottom() - bt }, { box.left(), box.bottom() } },
         { box.left() + l / 2.f, box.top() }, { box.left() + l / 2.f, box.bottom() });
    side(b.right, { { box.right(), box.top() }, { box.right() - r, box.top() + t }, { box.right() - r, box.bottom() - bt }, { box.right(), box.bottom() } },
         { box.right() - r / 2.f, box.top() }, { box.right() - r / 2.f, box.bottom() });
}

void HtmlDocument::transform_text(litehtml::string &text, litehtml::text_transform tt)
{
    // Also the letters with accents of Latin-1 (C3 A0 to C3 BE, 32 less when uppercase)
    const auto upper { [&text](size_t i){
        if (text[i] >= 'a' && text[i] <= 'z')
            text[i] -= 32;
        else if (uint8_t(text[i]) == 0xC3 && i + 1 < text.size() && uint8_t(text[i + 1]) >= 0xA0 && uint8_t(text[i + 1]) != 0xB7 && uint8_t(text[i + 1]) != 0xBF)
            text[i + 1] = char(uint8_t(text[i + 1]) - 32);
    } };

    if (tt == litehtml::text_transform_uppercase)
        for (size_t i = 0; i < text.size(); i++)
            upper(i);
    else if (tt == litehtml::text_transform_lowercase)
        text = Lower(text);
    else if (tt == litehtml::text_transform_capitalize && !text.empty())
        upper(0);
}

void HtmlDocument::set_clip(const litehtml::position &pos, const litehtml::border_radiuses &radius)
{
    if (m_recording || !m_canvas)
        return;

    m_canvas->save();
    m_canvas->clipRRect(Rounded(pos, radius), true);
}

void HtmlDocument::del_clip()
{
    if (!m_recording && m_canvas)
        m_canvas->restore();
}

void HtmlDocument::get_client_rect(litehtml::position &client) const
{
    client = { 0, 0, int(m_width), 800 };
}

void HtmlDocument::get_media_features(litehtml::media_features &media) const
{
    media.type = litehtml::media_type_screen;
    media.width = media.device_width = int(m_width);
    media.height = media.device_height = 800;
    media.color = 8;
    media.resolution = 96;
}

void HtmlDocument::get_language(litehtml::string &language, litehtml::string &culture) const
{
    language = "en";
    culture = "";
}

}

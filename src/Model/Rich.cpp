#include <Model/Rich.h>
#include <Model/Text.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
using namespace CZ;

namespace ML
{

static constexpr int IndentPx { 40 }; // The browsers'
static constexpr uint8_t MaxLevel { 8 };

void Rich::Line::add(std::string_view text, const Style &style) noexcept
{
    if (text.empty() && style.picture.empty())
        return;

    if (!runs.empty() && style.picture.empty() && runs.back().style == style)
        runs.back().text += text;
    else
        runs.push_back({ style.picture.empty() ? std::string(text) : std::string(), style });
}

void Rich::Line::add(std::string_view text) noexcept
{
    add(text, Style());
}

void Rich::add(Rich other) noexcept
{
    lines.insert(lines.end(), std::make_move_iterator(other.lines.begin()), std::make_move_iterator(other.lines.end()));
}

std::vector<std::string> Rich::pictures() const noexcept
{
    std::vector<std::string> out;

    for (const Line &line : lines)
        for (const Run &run : line.runs)
            if (!run.style.picture.empty())
                out.push_back(run.style.picture);

    return out;
}

bool Rich::plain() const noexcept
{
    for (const Line &line : lines)
    {
        if (line.align != Align::Left || line.list != List::None || line.indent > 0)
            return false;

        for (const Run &run : line.runs)
            if (run.style != Style())
                return false;
    }

    return true;
}

/* ------------------------------------------ Plain text ------------------------------------------ */

Rich Rich::FromText(std::string_view text) noexcept
{
    Rich out;

    for (size_t i = 0; i <= text.size(); )
    {
        const size_t end { std::min(text.find('\n', i), text.size()) };
        std::string_view line { text.substr(i, end - i) };
        i = end + 1;

        if (line.ends_with('\r'))
            line.remove_suffix(1);

        // "> > text", ">> text"
        size_t quotes { 0 }, at { 0 };

        while (at < line.size() && (line[at] == '>' || (line[at] == ' ' && quotes > 0 && at + 1 < line.size() && line[at + 1] == '>')))
            quotes += line[at++] == '>';

        if (quotes > 0 && at < line.size() && line[at] == ' ')
            at++;

        Line &l { out.lines.emplace_back() };
        l.quote = uint8_t(std::min<size_t>(quotes, MaxLevel));
        l.add(line.substr(at));
    }

    return out;
}

std::string Rich::text() const noexcept
{
    std::string out;
    size_t numbers[MaxLevel + 1] {};

    for (size_t i = 0; i < lines.size(); i++)
    {
        const Line &line { lines[i] };
        const size_t level { std::min(line.indent, MaxLevel) };
        std::fill(std::begin(numbers) + level + (line.list == List::Numbers), std::end(numbers), 0);
        std::string body { line.list == List::None ? std::string(line.runs.empty() ? 0 : level * 4, ' ') : std::string(level * 4, ' ') };

        if (line.list == List::Bullets)
            body += "• ";
        else if (line.list == List::Numbers)
            body += std::to_string(++numbers[level]) + ". ";

        for (size_t r = 0; r < line.runs.size(); r++)
        {
            const Run &run { line.runs[r] };
            body += run.text;

            // Where a link goes, after the last part of it
            if (!run.style.link.empty() && (r + 1 == line.runs.size() || line.runs[r + 1].style.link != run.style.link))
                body += " <" + run.style.link + ">";
        }

        out += (i > 0 ? "\n" : "") + std::string(line.quote, '>') + (line.quote > 0 && !body.empty() ? " " : "") + body;
    }

    return out;
}

/* --------------------------------------------- HTML --------------------------------------------- */

static std::string RunHtml(const Rich::Run &run) noexcept
{
    const Rich::Style &s { run.style };

    if (!s.picture.empty())
        return "<img src=\"cid:" + EscapeHtml(s.picture) + (s.width > 0 ? "\" width=\"" + std::to_string(s.width) : "") + "\" style=\"max-width:100%\">";

    std::string css;

    if (!s.family.empty())
        css += "font-family:" + s.family + ";";

    char text[48];

    if (s.size > 0.f)
    {
        snprintf(text, sizeof(text), "font-size:%dpx;", int(std::lround(s.size)));
        css += text;
    }

    if (s.color)
    {
        snprintf(text, sizeof(text), "color:#%06x;", s.color & 0xFFFFFF);
        css += text;
    }

    std::string out { Linked(run.text, s.link.empty()) };
    const auto wrap { [&out](bool on, const std::string &tag){
        if (on)
            out = "<" + tag + ">" + out + "</" + tag.substr(0, tag.find(' ')) + ">";
    } };
    wrap(s.strike, "s");
    wrap(s.underline, "u");
    wrap(s.italic, "i");
    wrap(s.bold, "b");
    wrap(!css.empty(), "span style=\"" + EscapeHtml(css) + "\"");
    wrap(!s.link.empty(), "a href=\"" + EscapeHtml(s.link) + "\"");
    return out;
}

std::string Rich::html() const noexcept
{
    std::string out { "<html><head><meta http-equiv=\"content-type\" content=\"text/html; charset=utf-8\"></head><body>\n" };
    std::vector<List> lists;
    uint8_t quote { 0 };
    const auto tag { [](List l){ return l == List::Numbers ? "ol>" : "ul>"; } };
    const auto closeLists { [&](size_t depth){
        for (; lists.size() > depth; lists.pop_back())
            out += std::string("</") + tag(lists.back()) + "\n";
    } };

    for (const Line &line : lines)
    {
        if (line.quote != quote)
        {
            closeLists(0);

            for (; quote < line.quote; quote++)
                out += "<blockquote type=\"cite\">\n";

            for (; quote > line.quote; quote--)
                out += "</blockquote>\n";
        }

        const bool item { line.list != List::None };
        const size_t depth { item ? size_t(line.indent) + 1 : 0 };
        closeLists(depth);

        if (item && lists.size() == depth && lists.back() != line.list)
            closeLists(depth - 1);

        for (; lists.size() < depth; lists.push_back(line.list))
            out += std::string("<") + tag(line.list) + "\n";

        static constexpr const char *aligns[] { "", "text-align:center;", "text-align:right;", "text-align:justify;" };
        std::string css { aligns[size_t(line.align)] };

        if (!item && line.indent > 0)
            css += "margin-left:" + std::to_string(line.indent * IndentPx) + "px;";

        const std::string name { item ? "li" : "div" };
        out += "<" + name + (css.empty() ? "" : " style=\"" + css + "\"") + ">";

        for (const Run &run : line.runs)
            out += RunHtml(run);

        out += (line.runs.empty() ? "<br></" : "</") + name + ">\n";
    }

    closeLists(0);

    for (; quote > 0; quote--)
        out += "</blockquote>\n";

    return out + "</body></html>\n";
}

/// The value of an attribute of a tag, as it's in it.
static std::string Attribute(std::string_view tag, std::string_view name) noexcept
{
    const std::string lower { CZStringUtils::Lower(tag) };

    for (size_t i = lower.find(name); i != std::string::npos; i = lower.find(name, i + 1))
    {
        size_t at { i + name.size() };

        if (i == 0 || !std::isspace(uint8_t(lower[i - 1])))
            continue;

        while (at < lower.size() && std::isspace(uint8_t(lower[at])))
            at++;

        if (at >= lower.size() || lower[at] != '=')
            continue;

        for (at++; at < lower.size() && std::isspace(uint8_t(lower[at])); )
            at++;

        if (at >= lower.size())
            return {};

        const char quote { tag[at] };
        std::string value;

        if (quote == '"' || quote == '\'')
            value = tag.substr(at + 1, std::min(tag.find(quote, at + 1), tag.size()) - at - 1);
        else
            value = tag.substr(at, std::min(tag.find_first_of(" \t\r\n>", at), tag.size()) - at);

        std::string out;

        for (size_t c = 0; c < value.size(); )
        {
            size_t next { c };

            if (const std::string entity { value[c] == '&' ? EntityAt(value, next) : "" }; next != c)
            {
                out += entity;
                c = next;
            }
            else
                out += value[c++];
        }

        return out;
    }

    return {};
}

/// A color ("#rrggbb", "#rgb", "rgb(…)", some names). 0: not known, or one that's like no color (blacks, whites).
static uint32_t ColorOf(const std::string &value) noexcept
{
    const std::string v { CZStringUtils::Lower(CZStringUtils::Trim(value)) };
    static const std::map<std::string, uint32_t> names {
        { "red", 0xFF0000 }, { "blue", 0x0000FF }, { "green", 0x008000 }, { "orange", 0xFFA500 }, { "purple", 0x800080 }, { "gray", 0x808080 }, { "grey", 0x808080 },
        { "navy", 0x000080 }, { "teal", 0x008080 }, { "maroon", 0x800000 }, { "yellow", 0xFFFF00 }, { "pink", 0xFFC0CB }, { "brown", 0xA52A2A } };
    uint32_t rgb { 0 };

    if (v.starts_with('#') && v.size() >= 7)
        rgb = uint32_t(strtoul(v.substr(1, 6).c_str(), nullptr, 16));
    else if (v.starts_with('#') && v.size() >= 4)
    {
        const uint32_t s { uint32_t(strtoul(v.substr(1, 3).c_str(), nullptr, 16)) };
        rgb = ((s >> 8) * 0x11) << 16 | ((s >> 4 & 15) * 0x11) << 8 | (s & 15) * 0x11;
    }
    else if (v.starts_with("rgb"))
    {
        int r { 0 }, g { 0 }, b { 0 };

        if (sscanf(v.c_str() + std::min(v.size(), v.find('(') + 1), "%d%*[ ,]%d%*[ ,]%d", &r, &g, &b) != 3)
            return 0;

        rgb = uint32_t(std::clamp(r, 0, 255)) << 16 | uint32_t(std::clamp(g, 0, 255)) << 8 | uint32_t(std::clamp(b, 0, 255));
    }
    else if (const auto it { names.find(v) }; it != names.end())
        rgb = it->second;
    else
        return 0;

    // Most apps write the black they have everywhere: it has to be seen over dark windows too
    const int r { int(rgb >> 16 & 255) }, g { int(rgb >> 8 & 255) }, b { int(rgb & 255) };
    const int low { std::min({ r, g, b }) }, high { std::max({ r, g, b }) };
    return (high < 0x60 && high - low < 0x18) || low > 0xE0 ? 0 : 0xFF000000 | rgb;
}

static float SizeOf(const std::string &value) noexcept
{
    char *end { nullptr };
    const float n { strtof(value.c_str(), &end) };

    if (!(n > 0.f))
        return 0.f;

    const std::string unit { CZStringUtils::Lower(CZStringUtils::Trim(end)) };
    const float px { unit.starts_with("pt") ? n * 4.f / 3.f : unit.starts_with("em") || unit.starts_with("rem") ? n * 13.f : unit.starts_with("%") ? n * 0.13f : unit.empty() || unit.starts_with("px") ? n : 0.f };
    return px > 0.f ? std::clamp(std::round(px), 6.f, 200.f) : 0.f;
}

static std::optional<Rich::Align> AlignOf(const std::string &value) noexcept
{
    const std::string v { CZStringUtils::Lower(CZStringUtils::Trim(value)) };
    return v == "center" ? std::optional(Rich::Align::Center) : v == "right" || v == "end" ? std::optional(Rich::Align::Right) :
           v == "justify" ? std::optional(Rich::Align::Justify) : v == "left" || v == "start" ? std::optional(Rich::Align::Left) : std::nullopt;
}

static std::string FamilyOf(const std::string &value) noexcept
{
    std::string out;

    for (std::string name : CZStringUtils::Split(value, ','))
    {
        std::erase_if(name, [](char c){ return c == '"' || c == '\'' || c == ';' || c == '<' || c == '>'; });
        name = CZStringUtils::Trim(name);
        const std::string lower { CZStringUtils::Lower(name) };

        // The reader's
        if (out.empty() && (lower.empty() || lower == "inherit" || lower == "initial" || lower.starts_with("-apple-system") || lower == "system-ui" || lower == "sans-serif"))
            return {};

        if (!name.empty())
            out += (out.empty() ? "" : ",") + name;
    }

    return out;
}

Rich Rich::FromHtml(std::string_view html) noexcept
{
    struct Open
    {
        std::string tag;
        Style style;
        Align align { Align::Left };
        List list { List::None };
        uint8_t lists { 0 }, indent { 0 }, quote { 0 };
        bool pre { false }, hidden { false };
    };

    Rich out;
    std::vector<Open> stack(1);
    Line line;
    bool item { false }, space { false }, blank { false };

    const auto place { [&]{
        const Open &o { stack.back() };
        line.align = o.align;
        line.quote = std::min(o.quote, MaxLevel);

        if (!item)
            line.indent = std::min<uint8_t>(uint8_t(o.indent + o.lists), MaxLevel);
    } };
    const auto push { [&]{
        if (line.runs.empty())
            place();

        // The space where it was broken
        if (!line.runs.empty() && line.runs.back().text.ends_with(' ') && !stack.back().pre)
        {
            line.runs.back().text.pop_back();

            if (line.runs.back().text.empty() && line.runs.back().style.picture.empty())
                line.runs.pop_back();
        }

        out.lines.push_back(std::move(line));
        line = {};
        item = space = false;
    } };
    const auto end { [&](bool apart = false){
        if (!line.runs.empty())
            push();

        space = false;
        blank |= apart && !out.lines.empty() && stack.back().lists == 0;
    } };
    const auto put { [&](std::string_view text, const Style &style){
        if (line.runs.empty())
        {
            // Between paragraphs, not inside items
            if (blank && !out.lines.empty() && (!item || out.lines.back().list == List::None) && !out.lines.back().runs.empty())
            {
                Line &between { out.lines.emplace_back() };
                between.quote = std::min(std::min(stack.back().quote, MaxLevel), out.lines[out.lines.size() - 2].quote);
            }

            blank = false;
            place();
        }

        line.add(text, style);
    } };

    ForEachTag(html, [&](std::string_view text){
        const Open &o { stack.back() };

        if (o.hidden)
            return;

        std::string some;

        for (size_t i = 0; i < text.size(); )
        {
            const char c { text[i] };

            if (c == '\r')
            {
                i++;
                continue;
            }

            if (o.pre && c == '\n')
            {
                put(some, o.style);
                some.clear();
                push();
                i++;
                continue;
            }

            if (!o.pre && (c == ' ' || c == '\t' || c == '\n'))
            {
                space = true;
                i++;
                continue;
            }

            std::string character { c };

            if (size_t next { i }; c == '&')
            {
                if (const std::string entity { EntityAt(text, next) }; next != i)
                {
                    character = entity;
                    i = next;
                }
                else
                    i++;
            }
            else if (c == '\xC2' && i + 1 < text.size() && text[i + 1] == '\xA0')
            {
                character = " ";
                i += 2;
            }
            else
                i++;

            if (character.empty())
                continue;

            if (space && (!some.empty() || !line.runs.empty()))
                some += ' ';

            space = false;
            some += character;
        }

        // Blanks alone aren't a line (layouts are full of them)
        if (!some.empty() && !(line.runs.empty() && !item && CZStringUtils::Trim(some).empty() && !o.pre))
            put(some, o.style);

        // Between two of them: of the first one
        if (space && !line.runs.empty())
        {
            if (!line.runs.back().style.picture.empty())
                line.add(" ", o.style);
            else if (!line.runs.back().text.ends_with(' '))
                line.runs.back().text += ' ';

            space = false;
        }
    }, [&](const std::string &name, std::string_view whole){
        const bool closing { name[0] == '/' };
        const std::string tag { name.substr(closing) };
        const auto is { [&tag](std::initializer_list<const char*> names){ return std::any_of(names.begin(), names.end(), [&](const char *n){ return tag == n; }); } };
        const bool paragraph { is({ "p", "h1", "h2", "h3", "h4", "h5", "h6", "table", "pre" }) };
        const bool block { paragraph || is({ "div", "tr", "section", "article", "header", "footer", "center", "dt", "dd", "dl", "ul", "ol", "li", "blockquote", "body", "main", "nav" }) };

        if (tag.empty() || tag[0] == '!' || tag[0] == '?' || is({ "meta", "link", "input", "col", "wbr", "area", "base", "source", "param", "html" }))
            return;

        if (is({ "br", "hr", "img" }))
        {
            const Open &o { stack.back() };

            if (o.hidden || closing)
                return;

            if (tag == "br")
            {
                blank = false;
                push();
            }
            else if (tag == "hr")
            {
                end();
                put("————————", {});
                end();
            }
            else if (const std::string src { CZStringUtils::Trim(Attribute(whole, "src")) }; StartsWithNoCase(src, "cid:"))
            {
                Style style;
                style.picture = DecodeFile(std::string_view(src).substr(4));

                // Not "50%"
                if (const std::string width { CZStringUtils::Trim(Attribute(whole, "width")) }; !width.empty() && width.size() <= 4 && std::all_of(width.begin(), width.end(), [](char c){ return c >= '0' && c <= '9'; }))
                    style.width = atoi(width.c_str());

                if (space && !line.runs.empty())
                    put(" ", o.style);

                space = false;
                put("", style);
            }

            return;
        }

        if (closing)
        {
            size_t at { stack.size() - 1 };

            while (at > 0 && stack[at].tag != tag)
                at--;

            if (at == 0)
                return;

            if (block && !stack[at].hidden)
            {
                // Empty items are there too
                if (tag == "li" && item)
                    push();
                else
                    end(paragraph || ((tag == "ul" || tag == "ol") && stack[at - 1].lists == 0));
            }
            else if ((tag == "td" || tag == "th") && !stack[at].hidden)
                space = true;

            stack.resize(at);

            if (block && paragraph)
                blank |= !out.lines.empty() && stack.back().lists == 0;

            return;
        }

        if (block && !stack.back().hidden)
        {
            if (tag == "li" && item)
                push();
            else if (tag != "li" || !line.runs.empty())
                end(paragraph && !(item && line.runs.empty()));
        }

        // Never closed
        static constexpr size_t MaxDepth { 400 };

        if (is({ "li", "p", "td", "tr" }) && stack.back().tag == tag)
            stack.pop_back();

        if (whole.ends_with("/>") || stack.size() > MaxDepth)
            return;

        Open o { stack.back() };
        o.tag = tag;

        if (is({ "style", "script", "head", "title", "svg", "noscript", "template" }))
            o.hidden = true;
        else if (is({ "b", "strong", "th" }))
            o.style.bold = true;
        else if (is({ "i", "em", "cite", "var" }))
            o.style.italic = true;
        else if (is({ "u", "ins" }))
            o.style.underline = true;
        else if (is({ "s", "strike", "del" }))
            o.style.strike = true;
        else if (is({ "code", "tt", "kbd", "samp" }))
            o.style.family = "monospace";
        else if (tag == "pre")
        {
            o.style.family = "monospace";
            o.pre = true;
        }
        else if (tag == "a")
        {
            const std::string link { CZStringUtils::Trim(Attribute(whole, "href")) };

            if (StartsWithNoCase(link, "http://") || StartsWithNoCase(link, "https://") || StartsWithNoCase(link, "mailto:"))
                o.style.link = link;
        }
        else if (tag == "font")
        {
            static constexpr float sizes[] { 0.f, 10.f, 12.f, 13.f, 18.f, 24.f, 32.f, 48.f };

            if (const std::string family { FamilyOf(Attribute(whole, "face")) }; !family.empty())
                o.style.family = family;

            if (const int size { atoi(Attribute(whole, "size").c_str()) }; size >= 1 && size <= 7)
                o.style.size = size == 3 ? 0.f : sizes[size];

            if (const uint32_t color { ColorOf(Attribute(whole, "color")) })
                o.style.color = color;
        }
        else if (tag.size() == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6')
        {
            static constexpr float sizes[] { 26.f, 20.f, 16.f, 13.f, 12.f, 11.f };
            o.style.bold = true;
            o.style.size = sizes[tag[1] - '1'];
        }
        else if (tag == "center")
            o.align = Align::Center;
        else if (tag == "ul" || tag == "ol")
        {
            o.list = tag == "ul" ? List::Bullets : List::Numbers;
            o.lists = uint8_t(std::min(o.lists + 1, int(MaxLevel)));
        }
        else if (tag == "li")
        {
            item = true;
            line.list = o.list == List::None ? List::Bullets : o.list;
            line.indent = uint8_t(std::min(int(o.indent) + std::max(int(o.lists), 1) - 1, int(MaxLevel)));
        }
        else if (tag == "blockquote")
        {
            if (CZStringUtils::Lower(Attribute(whole, "type")) == "cite" || CZStringUtils::Lower(Attribute(whole, "class")).find("quote") != std::string::npos)
                o.quote = uint8_t(std::min(o.quote + 1, int(MaxLevel)));
            else
                o.indent = uint8_t(std::min(o.indent + 1, int(MaxLevel)));
        }

        if (const auto align { AlignOf(Attribute(whole, "align")) }; align && block && tag != "table")
            o.align = *align;

        for (const std::string &rule : CZStringUtils::Split(Attribute(whole, "style"), ';'))
        {
            const size_t colon { rule.find(':') };

            if (colon == std::string::npos)
                continue;

            const std::string key { CZStringUtils::Lower(CZStringUtils::Trim(std::string_view(rule).substr(0, colon))) }, value { CZStringUtils::Trim(std::string_view(rule).substr(colon + 1)) }, lower { CZStringUtils::Lower(value) };

            if (key == "font-weight")
                o.style.bold = lower.starts_with("bold") || atoi(lower.c_str()) >= 600;
            else if (key == "font-style")
                o.style.italic = lower.starts_with("italic") || lower.starts_with("oblique");
            else if (key == "text-decoration" || key == "text-decoration-line")
            {
                // None in a link: only how it looks there
                o.style.underline |= lower.find("underline") != std::string::npos && o.style.link.empty();
                o.style.strike |= lower.find("line-through") != std::string::npos;
            }
            else if (key == "font-family")
                o.style.family = FamilyOf(value);
            else if (key == "font-size")
                o.style.size = SizeOf(value);
            else if (key == "color")
                o.style.color = ColorOf(value);
            else if (key == "text-align" && block)
                o.align = AlignOf(value).value_or(o.align);
            else if (key == "margin-left" && tag == "div" && atoi(value.c_str()) >= IndentPx)
                o.indent = uint8_t(std::min(o.indent + atoi(value.c_str()) / IndentPx, int(MaxLevel)));
            else if (key == "display" && lower.starts_with("none"))
                o.hidden = true;
        }

        stack.push_back(std::move(o));
    });

    if (!line.runs.empty() || item)
        push();

    // Links that say where they go are made again from their text
    for (Line &l : out.lines)
    {
        for (Run &run : l.runs)
            if (!run.style.link.empty() && (run.style.link == run.text || run.style.link == "mailto:" + run.text || run.style.link == "https://" + run.text))
                run.style.link.clear();

        std::vector<Run> runs { std::move(l.runs) };
        l.runs.clear();

        for (const Run &run : runs)
            l.add(run.text, run.style);
    }

    // Nothing at its ends
    while (!out.lines.empty() && out.lines.back().runs.empty() && out.lines.back().list == List::None)
        out.lines.pop_back();

    return out;
}

}

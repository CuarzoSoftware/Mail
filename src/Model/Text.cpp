#include <Model/Text.h>
#include <CZ/Core/CZDate.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <sstream>
#include <fcntl.h>
#include <iconv.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace ML
{

std::string Trim(std::string_view s) noexcept
{
    const auto from { s.find_first_not_of(" \t\r\n") };
    return from == std::string_view::npos ? std::string() : std::string(s.substr(from, s.find_last_not_of(" \t\r\n") - from + 1));
}

std::string Lower(std::string_view s) noexcept
{
    std::string out { s };

    for (char &c : out)
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';

    return out;
}

bool StartsWithNoCase(std::string_view s, std::string_view prefix) noexcept
{
    return s.size() >= prefix.size() && strncasecmp(s.data(), prefix.data(), prefix.size()) == 0;
}

std::string Fold(std::string_view s) noexcept
{
    // U+00C0 to U+017F, without their accents
    static constexpr std::string_view plain {
        "aaaaaaaceeeeiiiidnooooo*ouuuuytsaaaaaaaceeeeiiiidnooooo/ouuuuyty"
        "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkklllllll"
        "lllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs" };
    static_assert(plain.size() == 0x180 - 0xC0);

    std::string out;
    out.reserve(s.size());

    for (size_t i = 0; i < s.size(); i++)
    {
        const uint8_t c { uint8_t(s[i]) };

        if (c < 0x80)
            out += char(c >= 'A' && c <= 'Z' ? c + 32 : c);
        else if (c >= 0xC3 && c <= 0xC5 && i + 1 < s.size())
            out += plain[(uint32_t(c & 0x1F) << 6 | (uint8_t(s[++i]) & 0x3F)) - 0xC0];
        else if ((c == 0xCC || (c == 0xCD && i + 1 < s.size() && uint8_t(s[i + 1]) < 0xB0)) && i + 1 < s.size())
            i++; // An accent on its own, after its letter
        else
            out += char(c);
    }

    return out;
}

std::string Count(size_t n, const char *one, const char *many) noexcept
{
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

std::string SizeText(uint64_t bytes) noexcept
{
    char text[32];

    if (bytes < 1000)
        return Count(bytes, "byte", "bytes");

    if (bytes < 1000000)
        snprintf(text, sizeof(text), "%.0f KB", double(bytes) / 1e3);
    else if (bytes < 1000000000)
        snprintf(text, sizeof(text), "%.1f MB", double(bytes) / 1e6);
    else
        snprintf(text, sizeof(text), "%.1f GB", double(bytes) / 1e9);

    return text;
}

/* ------------------------------------------- Dates ------------------------------------------- */

Time Now() noexcept
{
    return Time(time(nullptr));
}

static tm Local(Time t) noexcept
{
    tm out {};
    const time_t seconds { time_t(t) };
    localtime_r(&seconds, &out);
    return out;
}

static std::string ClockText(const tm &t) noexcept
{
    return CZ::CZDate::FormatTime(t.tm_hour * 60 + t.tm_min);
}

std::string ShortDate(Time t, Time now) noexcept
{
    const tm a { Local(t) }, b { Local(now) };

    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday)
        return ClockText(a);

    tm yesterday { b };
    yesterday.tm_mday--;
    yesterday.tm_hour = 12;
    yesterday.tm_isdst = -1;
    mktime(&yesterday);

    if (a.tm_year == yesterday.tm_year && a.tm_yday == yesterday.tm_yday)
        return "Yesterday";

    char text[40];
    snprintf(text, sizeof(text), "%d/%d/%02d", a.tm_mon + 1, a.tm_mday, a.tm_year % 100);
    return text;
}

std::string LongDate(Time t) noexcept
{
    const tm a { Local(t) };
    return std::string(CZ::CZDate::MonthName(a.tm_mon + 1)) + " " + std::to_string(a.tm_mday) + ", " + std::to_string(a.tm_year + 1900) + " at " + ClockText(a);
}

Time ParseDate(const std::string &text) noexcept
{
    std::string s { text };

    if (const auto comma { s.find(',') }; comma != std::string::npos)
        s.erase(0, comma + 1);

    std::replace(s.begin(), s.end(), '-', ' ');

    // "15 Dec 2026 10:45:00 -0300": the sign was taken away too
    int day { 0 }, year { 0 }, hour { 0 }, minute { 0 }, second { 0 }, used { 0 };
    char month[12] {}, zone[12] {};

    if (sscanf(s.c_str(), " %d %11s %d %d:%d%n", &day, month, &year, &hour, &minute, &used) < 5)
        return 0;

    const char *rest { s.c_str() + used };

    if (*rest == ':')
    {
        second = atoi(rest + 1);
        rest += std::strcspn(rest, " ");
    }

    sscanf(rest, " %11s", zone);
    tm t {};
    t.tm_mday = day;
    t.tm_mon = -1;

    for (int i = 0; i < 12; i++)
        if (strncasecmp(month, CZ::CZDate::MonthName(i + 1), 3) == 0)
            t.tm_mon = i;

    if (t.tm_mon < 0 || day < 1 || day > 31)
        return 0;

    t.tm_year = year < 50 ? year + 100 : year < 1000 ? year : year - 1900;
    t.tm_hour = hour;
    t.tm_min = minute;
    t.tm_sec = second;
    Time out { Time(timegm(&t)) };
    const char *digits { zone[0] == '+' ? zone + 1 : zone };

    if (std::strlen(digits) >= 4 && std::all_of(digits, digits + 4, [](char c){ return c >= '0' && c <= '9'; }))
    {
        const int value { (digits[0] - '0') * 1000 + (digits[1] - '0') * 100 + (digits[2] - '0') * 10 + digits[3] - '0' };
        const int offset { (value / 100) * 3600 + (value % 100) * 60 };
        const auto sign { text.rfind(zone[0] == '+' ? '+' : '-') };
        out -= sign != std::string::npos && text[sign] == '-' ? -offset : offset;
    }
    else
        for (const auto &[name, hours] : { std::pair { "EST", -5 }, { "EDT", -4 }, { "CST", -6 }, { "CDT", -5 }, { "MST", -7 }, { "MDT", -6 }, { "PST", -8 }, { "PDT", -7 } })
            if (strcasecmp(zone, name) == 0)
                out -= hours * 3600;

    return out;
}

std::string MessageDate(Time t) noexcept
{
    const tm a { Local(t) };
    char text[64];
    const long offset { a.tm_gmtoff / 60 };
    snprintf(text, sizeof(text), "%s, %d %.3s %d %02d:%02d:%02d %c%02ld%02ld", CZ::CZDate::WeekDayShort(a.tm_wday), a.tm_mday, CZ::CZDate::MonthShort(a.tm_mon + 1), a.tm_year + 1900,
             a.tm_hour, a.tm_min, a.tm_sec, offset < 0 ? '-' : '+', std::abs(offset) / 60, std::abs(offset) % 60);
    return text;
}

/* --------------------------------------- Character sets --------------------------------------- */

std::string Utf8(uint32_t p) noexcept
{
    std::string out;

    if (p > 0x10FFFF || (p >= 0xD800 && p < 0xE000))
        p = 0xFFFD;

    if (p < 0x80)
        out += char(p);
    else if (p < 0x800)
        (out += char(0xC0 | (p >> 6))) += char(0x80 | (p & 63));
    else if (p < 0x10000)
        ((out += char(0xE0 | (p >> 12))) += char(0x80 | ((p >> 6) & 63))) += char(0x80 | (p & 63));
    else
        (((out += char(0xF0 | (p >> 18))) += char(0x80 | ((p >> 12) & 63))) += char(0x80 | ((p >> 6) & 63))) += char(0x80 | (p & 63));

    return out;
}

/// The length of the character at @p i of @p s, 0 if it isn't valid UTF-8.
static size_t CharacterAt(std::string_view s, size_t i) noexcept
{
    const uint8_t c { uint8_t(s[i]) };

    if (c < 0x80)
        return 1;

    const size_t n { c >= 0xF0 && c < 0xF5 ? 4u : c >= 0xE0 && c < 0xF0 ? 3u : c >= 0xC2 && c < 0xE0 ? 2u : 0u };

    if (n == 0 || i + n > s.size())
        return 0;

    for (size_t k = 1; k < n; k++)
        if ((uint8_t(s[i + k]) & 0xC0) != 0x80)
            return 0;

    // Too long, surrogates, too big
    const uint8_t second { uint8_t(s[i + 1]) };
    return (c == 0xE0 && second < 0xA0) || (c == 0xED && second >= 0xA0) || (c == 0xF0 && second < 0x90) || (c == 0xF4 && second >= 0x90) ? 0 : n;
}

static bool ValidUtf8(std::string_view s) noexcept
{
    for (size_t i = 0; i < s.size(); )
        if (const size_t n { CharacterAt(s, i) })
            i += n;
        else
            return false;

    return true;
}

std::string ToUtf8(std::string_view text, const std::string &charset) noexcept
{
    std::string from { Lower(Trim(charset)) };

    if (from.empty() || from == "utf-8" || from == "utf8" || from == "us-ascii" || from == "ascii" || from == "unknown-8bit")
    {
        if (ValidUtf8(text))
            return std::string(text);

        // Not said, or not true: what most old programs write, unless it's nearly all UTF-8
        size_t wrong { 0 }, right { 0 };

        for (size_t i = 0; i < text.size(); )
            if (const size_t n { CharacterAt(text, i) })
            {
                right += n > 1;
                i += n;
            }
            else
            {
                wrong++;
                i++;
            }

        if (right > wrong * 4)
        {
            std::string out;

            for (size_t i = 0; i < text.size(); )
                if (const size_t n { CharacterAt(text, i) })
                {
                    out.append(text.substr(i, n));
                    i += n;
                }
                else
                {
                    out += "�";
                    i++;
                }

            return out;
        }

        from = "windows-1252";
    }

    // What's called this is nearly always the other one
    if (from == "iso-8859-1" || from == "latin1")
        from = "windows-1252";

    iconv_t cd { iconv_open("UTF-8", from.c_str()) };

    if (cd == iconv_t(-1))
        return from == "windows-1252" ? std::string(text) : ToUtf8(text, "");

    std::string out;
    char buffer[4096];
    char *in { const_cast<char*>(text.data()) };
    size_t left { text.size() };

    while (left > 0)
    {
        char *to { buffer };
        size_t room { sizeof(buffer) };
        const size_t r { iconv(cd, &in, &left, &to, &room) };
        out.append(buffer, size_t(to - buffer));

        if (r == size_t(-1) && errno != E2BIG)
        {
            if (left == 0)
                break;

            out += "�";
            in++;
            left--;
        }
    }

    iconv_close(cd);
    return out;
}

std::string Cut(const std::string &s, size_t bytes) noexcept
{
    if (s.size() <= bytes)
        return s;

    while (bytes > 0 && (uint8_t(s[bytes]) & 0xC0) == 0x80)
        bytes--;

    return s.substr(0, bytes);
}

/* ------------------------------------ Plain text and HTML ------------------------------------ */

std::string EscapeHtml(std::string_view s) noexcept
{
    std::string out;
    out.reserve(s.size() + s.size() / 8);

    for (const char c : s)
        switch (c)
        {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out += c;
        }

    return out;
}

std::string EntityAt(std::string_view s, size_t &i) noexcept
{
    const auto end { s.find(';', i) };

    if (end == std::string_view::npos || end - i > 12 || end - i < 2)
        return {};

    const std::string name { s.substr(i + 1, end - i - 1) };
    static const std::map<std::string, uint32_t> named {
        { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", ' ' }, { "zwnj", 0 }, { "zwj", 0 }, { "shy", 0 },
        { "copy", 0xA9 }, { "reg", 0xAE }, { "trade", 0x2122 }, { "hellip", 0x2026 }, { "mdash", 0x2014 }, { "ndash", 0x2013 }, { "bull", 0x2022 },
        { "middot", 0xB7 }, { "lsquo", 0x2018 }, { "rsquo", 0x2019 }, { "ldquo", 0x201C }, { "rdquo", 0x201D }, { "laquo", 0xAB }, { "raquo", 0xBB },
        { "euro", 0x20AC }, { "pound", 0xA3 }, { "deg", 0xB0 }, { "ordm", 0xBA }, { "ordf", 0xAA }, { "iexcl", 0xA1 }, { "iquest", 0xBF },
        { "aacute", 0xE1 }, { "eacute", 0xE9 }, { "iacute", 0xED }, { "oacute", 0xF3 }, { "uacute", 0xFA }, { "ntilde", 0xF1 }, { "uuml", 0xFC }, { "ouml", 0xF6 }, { "auml", 0xE4 }, { "szlig", 0xDF },
        { "Aacute", 0xC1 }, { "Eacute", 0xC9 }, { "Iacute", 0xCD }, { "Oacute", 0xD3 }, { "Uacute", 0xDA }, { "Ntilde", 0xD1 }, { "Uuml", 0xDC }, { "Ouml", 0xD6 }, { "Auml", 0xC4 },
        { "agrave", 0xE0 }, { "egrave", 0xE8 }, { "ograve", 0xF2 }, { "ccedil", 0xE7 }, { "acirc", 0xE2 }, { "ecirc", 0xEA }, { "ocirc", 0xF4 }, { "atilde", 0xE3 }, { "otilde", 0xF5 } };

    uint32_t point { 0 };

    if (name[0] == '#')
        point = uint32_t(name[1] == 'x' || name[1] == 'X' ? strtoul(name.c_str() + 2, nullptr, 16) : strtoul(name.c_str() + 1, nullptr, 10));
    else if (const auto it { named.find(name) }; it != named.end())
        point = it->second;
    else
        return {};

    i = end + 1;

    // Spaces that fill the previews of other apps
    if (point == 0 || point == 0x200C || point == 0x200B || point == 0x34F || point == 0xAD || point == 0xFEFF || point == 0x2007)
        return std::string();

    return point == 0xA0 ? " " : Utf8(point);
}

void ForEachTag(std::string_view html, const std::function<void(std::string_view)> &text, const std::function<void(const std::string &, std::string_view)> &tag) noexcept
{
    size_t i { 0 };

    while (i < html.size())
    {
        const auto open { html.find('<', i) };

        if (open == std::string_view::npos)
        {
            text(html.substr(i));
            return;
        }

        if (open > i)
            text(html.substr(i, open - i));

        if (html.substr(open, 4) == "<!--")
        {
            // Outlook's "<!--[if !mso]><!-->" hide nothing
            const auto end { html.find("-->", open + 2) };
            i = end == std::string_view::npos ? html.size() : end + 3;
            continue;
        }

        const char next { open + 1 < html.size() ? html[open + 1] : ' ' };

        if (!((next | 32) >= 'a' && (next | 32) <= 'z') && next != '/' && next != '!' && next != '?')
        {
            text(html.substr(open, 1));
            i = open + 1;
            continue;
        }

        // Its end, not in an attribute
        size_t end { open + 1 };
        char quote { 0 };

        for (; end < html.size(); end++)
        {
            const char c { html[end] };

            if (quote)
                quote = c == quote ? 0 : quote;
            else if ((c == '"' || c == '\'') && html[end - 1] == '=')
                quote = c;
            else if (c == '>')
                break;
        }

        // A quote never closed
        if (end >= html.size())
            end = std::min(html.find('>', open), html.size() - 1);

        size_t nameEnd { open + 1 + (next == '/') };

        while (nameEnd < end && !std::strchr(" \t\r\n/>", html[nameEnd]))
            nameEnd++;

        i = end + 1;
        tag(Lower(html.substr(open + 1, nameEnd - open - 1)), html.substr(open, i - open));
    }
}

std::string HtmlToText(std::string_view html) noexcept
{
    std::string out;
    int hidden { 0 }, quotes { 0 }, pre { 0 };
    bool space { false };
    const auto line { [&](int blank){
        // Trailing spaces, then up to a blank line
        while (!out.empty() && out.back() == ' ')
            out.pop_back();

        space = false;
        int have { 0 };

        for (size_t i = out.size(); i > 0 && out[i - 1] == '\n'; i--)
            have++;

        if (out.empty())
            return;

        for (; have < blank + 1; have++)
            out += '\n';
    } };
    const auto put { [&](std::string_view s){
        if (quotes > 0 && (out.empty() || out.back() == '\n'))
            out += std::string(size_t(quotes), '>') + " ";

        out += s;
    } };

    ForEachTag(html, [&](std::string_view text){
        if (hidden > 0)
            return;

        for (size_t i = 0; i < text.size(); )
        {
            const char c { text[i] };

            if (pre > 0 && c == '\n')
            {
                out += '\n';
                i++;
                continue;
            }

            if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            {
                space = true;
                i++;
                continue;
            }

            std::string character { c };

            if (c == '&')
            {
                size_t next { i };

                if (const std::string entity { EntityAt(text, next) }; next != i)
                {
                    i = next;

                    if (entity == " ")
                    {
                        space = true;
                        continue;
                    }

                    character = entity;
                }
                else
                    i++;
            }
            else
                i++;

            if (character.empty())
                continue;

            if (space && !out.empty() && out.back() != '\n' && out.back() != ' ')
                out += ' ';

            space = false;
            put(character);
        }
    }, [&](const std::string &tag, std::string_view whole){
        const bool closing { tag[0] == '/' };
        const std::string_view name { std::string_view(tag).substr(closing) };
        const auto is { [&name](std::initializer_list<const char*> names){ return std::any_of(names.begin(), names.end(), [&](const char *n){ return name == n; }); } };

        if (is({ "style", "script", "head", "title" }))
        {
            if (!closing && !whole.ends_with("/>"))
                hidden++;
            else if (closing && hidden > 0)
                hidden--;
        }
        else if (is({ "body" }))
            hidden = 0;
        else if (hidden > 0)
            return;
        else if (is({ "br" }))
        {
            while (!out.empty() && out.back() == ' ')
                out.pop_back();

            out += '\n';
            space = false;
        }
        else if (is({ "p", "h1", "h2", "h3", "h4", "h5", "h6", "ul", "ol", "table" }))
            line(1);
        else if (is({ "pre" }))
        {
            line(1);
            pre = std::max(0, pre + (closing ? -1 : 1));
        }
        else if (is({ "blockquote" }))
        {
            line(closing ? 1 : 0);
            quotes = std::clamp(quotes + (closing ? -1 : 1), 0, 20);
        }
        else if (is({ "li" }))
        {
            line(0);

            if (!closing)
                put("• ");
        }
        else if (is({ "div", "tr", "section", "article", "header", "footer", "center", "dt", "dd" }))
            line(0);
        else if (is({ "td", "th" }))
            space = true;
        else if (is({ "hr" }))
        {
            line(0);
            out += "————————";
            line(0);
        }
    });

    return Trim(out);
}

/// Where the link that starts at @p i ends.
static size_t LinkEnd(std::string_view s, size_t i) noexcept
{
    size_t end { i };

    while (end < s.size() && uint8_t(s[end]) > ' ' && !std::strchr("<>\"", s[end]))
        end++;

    // Not the punctuation after it
    while (end > i && std::strchr(".,;:!?'*", s[end - 1]))
        end--;

    for (const auto &[open, close] : { std::pair { '(', ')' }, { '[', ']' } })
        if (end > i && s[end - 1] == close && std::count(s.begin() + long(i), s.begin() + long(end), open) < std::count(s.begin() + long(i), s.begin() + long(end), close))
            end--;

    return end;
}

std::string Linked(std::string_view s, bool links) noexcept
{
    std::string out;
    size_t done { 0 };
    const auto flush { [&](size_t to){
        // Its spaces are kept, but lines still break
        for (const char c : EscapeHtml(s.substr(done, to - done)))
            if (c == '\t')
                out += "&nbsp;&nbsp; ";
            else if (c == ' ' && (out.empty() || out.back() == ' '))
                out += "&nbsp;";
            else
                out += c;

        done = to;
    } };

    for (size_t i = 0; links && i < s.size(); i++)
    {
        const bool start { i == 0 || !(std::isalnum(uint8_t(s[i - 1])) || s[i - 1] == '/' || s[i - 1] == '@' || s[i - 1] == '.') };
        const std::string_view rest { s.substr(i) };

        if (start && (StartsWithNoCase(rest, "https://") || StartsWithNoCase(rest, "http://") || StartsWithNoCase(rest, "www.") || StartsWithNoCase(rest, "mailto:")))
        {
            const size_t end { LinkEnd(s, i) };

            if (end - i < 8)
                continue;

            flush(i);
            const std::string link { s.substr(i, end - i) };
            out += "<a href=\"" + std::string(StartsWithNoCase(link, "www.") ? "https://" : "") + EscapeHtml(link) + "\">" + EscapeHtml(link) + "</a>";
            done = end;
            i = end - 1;
        }
        else if (s[i] == '@' && i > done)
        {
            // An address
            size_t from { i }, to { i + 1 };
            const auto part { [](char c){ return std::isalnum(uint8_t(c)) || std::strchr("._%+-", c); } };

            while (from > done && s[from - 1] && part(s[from - 1]))
                from--;

            while (to < s.size() && (std::isalnum(uint8_t(s[to])) || s[to] == '.' || s[to] == '-'))
                to++;

            while (to > i && (s[to - 1] == '.' || s[to - 1] == '-'))
                to--;

            if (from == i || s.substr(i, to - i).find('.') == std::string_view::npos)
                continue;

            flush(from);
            const std::string address { EscapeHtml(s.substr(from, to - from)) };
            out += "<a href=\"mailto:" + address + "\">" + address + "</a>";
            done = to;
            i = to - 1;
        }
    }

    flush(s.size());
    return out;
}

std::string TextToHtml(std::string_view text) noexcept
{
    while (!text.empty() && (text.back() == '\n' || text.back() == ' '))
        text.remove_suffix(1);

    std::string out;
    size_t level { 0 };

    for (size_t i = 0; i <= text.size(); )
    {
        const size_t end { std::min(text.find('\n', i), text.size()) };
        std::string_view line { text.substr(i, end - i) };

        if (line.ends_with('\r'))
            line.remove_suffix(1);

        if (i == text.size() && line.empty())
            break;

        // "> > text", ">> text"
        size_t quotes { 0 }, at { 0 };

        while (at < line.size() && (line[at] == '>' || (line[at] == ' ' && at + 1 < line.size() && line[at + 1] == '>')))
            quotes += line[at++] == '>';

        if (quotes > 0 && at < line.size() && line[at] == ' ')
            at++;

        quotes = std::min<size_t>(quotes, 12);

        for (; level < quotes; level++)
            out += "<blockquote type=\"cite\">";

        for (; level > quotes; level--)
            out += "</blockquote>";

        line.remove_prefix(at);
        out += "<div>" + (line.empty() ? std::string("<br>") : Linked(line)) + "</div>";
        i = end + 1;
    }

    for (; level > 0; level--)
        out += "</blockquote>";

    return out;
}

std::string Preview(const std::string &text, size_t bytes) noexcept
{
    std::string out;
    std::istringstream lines { text };

    for (std::string line; out.size() < bytes && std::getline(lines, line); )
    {
        line = Trim(line);

        // Quoted, or who is
        if (line.empty() || line[0] == '>' || (StartsWithNoCase(line, "on ") && line.ends_with("wrote:")) || line.starts_with("————"))
            continue;

        std::istringstream words { line };

        for (std::string word; out.size() < bytes && words >> word; )
        {
            if ((word.starts_with("http://") || word.starts_with("https://") || word.starts_with("<http")) && word.size() > 40)
                continue;

            if (!out.empty())
                out += ' ';
            out += word;
        }
    }

    return Cut(out, bytes);
}

std::string Quote(const std::string &text) noexcept
{
    std::string out;
    std::istringstream lines { text };

    for (std::string line; std::getline(lines, line); )
    {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();

        out += line.starts_with('>') || line.empty() ? ">" + line + "\n" : "> " + line + "\n";
    }

    return out;
}

std::string TameHtml(std::string_view html) noexcept
{
    static constexpr int MaxDepth { 180 };
    static constexpr size_t MaxSize { 4 << 20 };
    std::string out;
    out.reserve(std::min(html.size(), MaxSize));
    int depth { 0 }, hidden { 0 };
    std::vector<std::string> dropped; // Not opened: their ends neither

    ForEachTag(html.substr(0, MaxSize), [&](std::string_view text){
        if (hidden == 0)
            out += text;
    }, [&](const std::string &tag, std::string_view whole){
        const bool closing { tag[0] == '/' };
        const std::string name { tag.substr(closing) };

        if (name == "script" || name == "noscript" || name == "iframe" || name == "object" || name == "svg" || name == "math" || name == "video" || name == "audio")
        {
            if (closing)
                hidden = std::max(0, hidden - 1);
            else if (!whole.ends_with("/>"))
                hidden++;
            return;
        }

        if (hidden > 0)
        {
            // Never closed
            if (name == "body")
                hidden = 0;
            return;
        }

        // Their base would change where the links go; the rest do nothing here
        if (name == "base" || name == "link" || name == "meta" || name == "form" || name == "embed" || name == "!doctype")
            return;

        static const char *const alone[] { "br", "img", "hr", "input", "col", "area", "wbr", "source", "param", "p", "li", "td", "tr", "th", "option" };
        const bool counts { std::none_of(std::begin(alone), std::end(alone), [&name](const char *n){ return name == n; }) && !whole.ends_with("/>") && name[0] != '!' && name[0] != '?' };

        if (counts && !closing)
        {
            if (depth >= MaxDepth)
            {
                dropped.push_back(name);
                return;
            }

            depth++;
        }
        else if (counts)
        {
            if (!dropped.empty())
            {
                if (dropped.back() == name)
                    dropped.pop_back();
                return;
            }

            depth = std::max(0, depth - 1);
        }

        out += whole;
    });

    return out;
}

bool HasColors(const std::string &html) noexcept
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

bool KnowsDark(const std::string &html) noexcept
{
    bool found { false };
    ForEachTag(html, [](std::string_view){}, [&found](const std::string &tag, std::string_view whole){
        if (found || tag != "meta")
            return;

        const std::string lower { Lower(whole) };
        found = lower.find("color-scheme") != std::string::npos && lower.find("dark") != std::string::npos;
    });
    return found;
}

/// See TameStyles().
static std::string TameStyle(std::string_view css, bool dark) noexcept
{
    static constexpr float Unit { 6.f }; // As if the window was 600 px tall
    const std::string lower { Lower(css) };
    std::string out;
    out.reserve(css.size());

    for (size_t i = 0; i < css.size(); )
    {
        if (!dark && lower.compare(i, 20, "prefers-color-scheme") == 0)
        {
            out += "prefers-nothing";
            i += 20;
            continue;
        }

        const bool digit { std::isdigit(uint8_t(css[i])) || (css[i] == '.' && i + 1 < css.size() && std::isdigit(uint8_t(css[i + 1]))) };
        const char before { i > 0 ? css[i - 1] : ' ' };

        if (!digit || std::isalnum(uint8_t(before)) || uint8_t(before) >= 0x80 || std::strchr("_.#", before))
        {
            out += css[i++];
            continue;
        }

        size_t end { i };

        while (end < css.size() && (std::isdigit(uint8_t(css[end])) || css[end] == '.'))
            end++;

        size_t unit { end };

        while (unit < css.size() && std::isalpha(uint8_t(css[unit])))
            unit++;

        const std::string name { lower.substr(end, unit - end) };
        const std::string number { css.substr(i, end - i) };

        if (name == "vh" || name == "dvh" || name == "svh" || name == "lvh" || name == "vb" || name == "vmin" || name == "vmax")
        {
            float value { 0.f };
            std::from_chars(number.data(), number.data() + number.size(), value);
            out += std::to_string(int(std::clamp(value, 0.f, 1000.f) * Unit)) + "px";
        }
        else
            out += css.substr(i, unit - i);

        i = unit;
    }

    return out;
}

std::string TameStyles(std::string_view html, bool dark) noexcept
{
    std::string out;
    out.reserve(html.size());
    bool style { false };

    ForEachTag(html, [&](std::string_view text){
        out += style ? TameStyle(text, dark) : std::string(text);
    }, [&](const std::string &tag, std::string_view whole){
        if (tag == "style" || tag == "/style")
            style = tag[0] != '/';

        // Only in its style: an address may have anything
        const std::string lower { Lower(whole) };
        size_t at { lower.find("style=") };

        while (at != std::string::npos && at > 0 && !std::strchr(" \t\r\n\"'/", lower[at - 1]))
            at = lower.find("style=", at + 6);

        const size_t from { at == std::string::npos ? at : at + 7 };

        if (from == std::string::npos || from >= whole.size() || (whole[from - 1] != '"' && whole[from - 1] != '\''))
        {
            out += whole;
            return;
        }

        const size_t to { std::min(whole.find(whole[from - 1], from), whole.size()) };
        out += whole.substr(0, from);
        out += TameStyle(whole.substr(from, to - from), dark);
        out += whole.substr(to);
    });

    return out;
}

/* ------------------------------------------- Files ------------------------------------------- */

std::string WithoutQuote(const std::string &html) noexcept
{
    const std::string lower { Lower(html) };
    size_t at { std::string::npos };

    for (const char *mark : { "<div class=\"gmail_quote", "<blockquote type=\"cite\"", "<blockquote type=cite", "<blockquote class=\"gmail_quote\"", "<div id=\"divrplyfwdmsg\"", "<div id=\"appendonsend\"" })
        at = std::min(at, lower.find(mark));

    if (at == std::string::npos)
        return html;

    // Where it ends, with others inside
    const std::string tag { lower.substr(at + 1, lower.find_first_of(" >", at + 1) - at - 1) };
    const std::string open { "<" + tag }, close { "</" + tag };
    size_t end { at + 1 };

    if (lower.compare(at, 9, "<div id=\"") == 0)
        end = lower.size(); // Outlook's: only a mark, all that follows is it
    else
        for (int depth = 1; depth > 0; )
        {
            const size_t in { lower.find(open, end) }, out { lower.find(close, end) };

            if (out == std::string::npos)
            {
                end = lower.size();
                break;
            }

            depth += in < out ? 1 : -1;
            end = std::min(in, out) + 1;
        }

    const size_t after { end >= html.size() ? html.size() : std::min(html.size(), html.find('>', end) == std::string::npos ? html.size() : html.find('>', end) + 1) };

    // Answered between its lines, or only a quote
    if (!Trim(HtmlToText(std::string_view(html).substr(after))).empty() || Trim(HtmlToText(std::string_view(html).substr(0, at))).empty())
        return html;

    // Nor the empty lines before it
    std::string before { Trim(std::string_view(html).substr(0, at)) };

    for (bool any { true }; any; )
    {
        any = false;

        for (const std::string_view end : { "<div><br></div>", "<div></div>", "<br>", "<br/>", "<br />", "&nbsp;" })
            if (before.size() > end.size() && Lower(std::string_view(before).substr(before.size() - end.size())) == end)
            {
                before = Trim(std::string_view(before).substr(0, before.size() - end.size()));
                any = true;
            }
    }

    return before + html.substr(after);
}

bool WriteFile(const fs::path &path, const std::string &data) noexcept
{
    static std::atomic<unsigned> serial { 0 };
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    const fs::path temp { path.parent_path() / (".tmp." + std::to_string(getpid()) + "." + std::to_string(serial++)) };
    const int fd { open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600) };

    if (fd < 0)
        return false;

    bool ok { true };

    for (size_t done = 0; ok && done < data.size(); )
    {
        const ssize_t n { ::write(fd, data.data() + done, data.size() - done) };

        if (n > 0)
            done += size_t(n);
        else if (n == 0 || errno != EINTR)
            ok = false;
    }

    ok = close(fd) == 0 && ok;

    if (ok)
        fs::rename(temp, path, ec);

    if (!ok || ec)
    {
        unlink(temp.c_str());
        return false;
    }

    return true;
}

std::string ReadFile(const fs::path &path) noexcept
{
    std::ifstream in { path, std::ios::binary };
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string SafeName(const std::string &name) noexcept
{
    std::string out;

    for (const char c : name)
        out += c == '/' || c == '\\' || uint8_t(c) < 32 || c == 127 ? '_' : c;

    out = Trim(out);

    while (out.starts_with('.'))
        out.erase(0, 1);

    // Keeping its extension
    if (out.size() > 180)
    {
        const size_t dot { out.rfind('.') };
        const std::string end { dot != std::string::npos && out.size() - dot < 12 ? out.substr(dot) : "" };
        out = Cut(out, 170) + end;
    }

    return out.empty() ? "Attachment" : out;
}

std::string Escape(std::string_view s) noexcept
{
    std::string out;
    out.reserve(s.size());

    for (const char c : s)
        if (c == '\\')      out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if (c != '\r') out += c;

    return out;
}

std::string Unescape(std::string_view s) noexcept
{
    std::string out;
    out.reserve(s.size());

    for (size_t i = 0; i < s.size(); i++)
        if (s[i] == '\\' && i + 1 < s.size())
        {
            const char c { s[++i] };
            out += c == 'n' ? '\n' : c == 't' ? '\t' : c;
        }
        else
            out += s[i];

    return out;
}

std::vector<std::string> Split(std::string_view s, char separator) noexcept
{
    std::vector<std::string> out;

    for (size_t i = 0; ; )
    {
        const auto end { s.find(separator, i) };
        out.emplace_back(s.substr(i, end == std::string_view::npos ? end : end - i));

        if (end == std::string_view::npos)
            return out;

        i = end + 1;
    }
}

std::string EncodeFile(std::string_view s) noexcept
{
    static constexpr char hex[] { "0123456789ABCDEF" };
    std::string out;

    for (const char c : s)
        if (std::isalnum(uint8_t(c)) || c == '-' || c == '_' || c == '@' || (c == '.' && !out.empty()))
            out += c;
        else
            ((out += '%') += hex[uint8_t(c) >> 4]) += hex[uint8_t(c) & 15];

    return out;
}

std::string DecodeFile(std::string_view s) noexcept
{
    std::string out;

    for (size_t i = 0; i < s.size(); i++)
        if (s[i] == '%' && i + 2 < s.size())
        {
            out += char(strtoul(std::string(s.substr(i + 1, 2)).c_str(), nullptr, 16));
            i += 2;
        }
        else
            out += s[i];

    return out;
}

}

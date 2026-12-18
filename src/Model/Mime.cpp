#include <Model/Mime.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <sys/random.h>

namespace ML
{

/* ------------------------------------------ Encodings ------------------------------------------ */

static constexpr char Base64[] { "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/" };

std::string DecodeBase64(std::string_view s) noexcept
{
    static const auto table { []{
        std::array<int8_t, 256> t;
        t.fill(-1);

        for (int i = 0; i < 64; i++)
            t[uint8_t(Base64[i])] = int8_t(i);
        return t;
    }() };

    std::string out;
    out.reserve(s.size() * 3 / 4);
    uint32_t bits { 0 };
    int count { 0 };

    for (const char c : s)
    {
        const int8_t value { table[uint8_t(c)] };

        if (value < 0)
        {
            // The end (of a piece: some join several)
            if (c == '=')
                bits = 0, count = 0;
            continue;
        }

        bits = (bits << 6) | uint32_t(value);
        count += 6;

        if (count >= 8)
        {
            count -= 8;
            out += char((bits >> count) & 0xFF);
        }
    }

    return out;
}

std::string EncodeBase64(std::string_view s, size_t lineLength) noexcept
{
    std::string out;
    out.reserve(s.size() * 4 / 3 + s.size() / 50 + 8);
    size_t line { 0 };

    for (size_t i = 0; i < s.size(); i += 3)
    {
        const uint32_t a { uint8_t(s[i]) }, b { i + 1 < s.size() ? uint8_t(s[i + 1]) : 0u }, c { i + 2 < s.size() ? uint8_t(s[i + 2]) : 0u };
        const uint32_t bits { a << 16 | b << 8 | c };

        if (lineLength && line + 4 > lineLength)
        {
            out += "\r\n";
            line = 0;
        }

        out += Base64[bits >> 18];
        out += Base64[(bits >> 12) & 63];
        out += i + 1 < s.size() ? Base64[(bits >> 6) & 63] : '=';
        out += i + 2 < s.size() ? Base64[bits & 63] : '=';
        line += 4;
    }

    return out;
}

static int Hex(char c) noexcept
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

std::string DecodeQuotedPrintable(std::string_view s) noexcept
{
    std::string out;
    out.reserve(s.size());

    for (size_t i = 0; i < s.size(); i++)
    {
        if (s[i] != '=')
        {
            out += s[i];
            continue;
        }

        if (i + 2 < s.size() && Hex(s[i + 1]) >= 0 && Hex(s[i + 2]) >= 0)
        {
            out += char(Hex(s[i + 1]) * 16 + Hex(s[i + 2]));
            i += 2;
            continue;
        }

        // A line that goes on (with spaces before its end, in some)
        size_t end { i + 1 };

        while (end < s.size() && (s[end] == ' ' || s[end] == '\t' || s[end] == '\r'))
            end++;

        if (end >= s.size() || s[end] == '\n')
            i = end;
        else
            out += '=';
    }

    return out;
}

static std::string EncodeQuotedPrintable(std::string_view s) noexcept
{
    static constexpr char hex[] { "0123456789ABCDEF" };
    std::string out;
    size_t line { 0 };

    for (size_t i = 0; i < s.size(); i++)
    {
        const char c { s[i] };

        if (c == '\r')
            continue;

        if (c == '\n')
        {
            out += "\r\n";
            line = 0;
            continue;
        }

        const bool last { i + 1 == s.size() || s[i + 1] == '\n' || s[i + 1] == '\r' };
        const bool plain { (c > 32 && c < 127 && c != '=') || ((c == ' ' || c == '\t') && !last) };

        if (line + (plain ? 1 : 3) > 75)
        {
            out += "=\r\n";
            line = 0;
        }

        // "From " and "." starting a line are changed by some servers
        if (plain && !(line == 0 && (c == '.' || (c == 'F' && s.substr(i, 5) == "From "))))
        {
            out += c;
            line++;
        }
        else
        {
            ((out += '=') += hex[uint8_t(c) >> 4]) += hex[uint8_t(c) & 15];
            line += 3;
        }
    }

    return out;
}

std::string DecodeWords(const std::string &text) noexcept
{
    std::string out, pending, charset;
    bool afterWord { false };
    const auto flush { [&]{
        if (!pending.empty())
            out += ToUtf8(pending, charset);
        pending.clear();
    } };

    for (size_t i = 0; i < text.size(); )
    {
        // =?charset?encoding?text?=
        if (text.compare(i, 2, "=?") == 0)
        {
            const auto c { text.find('?', i + 2) };
            const auto e { c == std::string::npos ? c : text.find('?', c + 1) };
            const auto end { e == std::string::npos ? e : text.find("?=", e + 1) };

            if (end != std::string::npos && e == c + 2)
            {
                std::string name { text.substr(i + 2, c - i - 2) };
                name = name.substr(0, name.find('*')); // Its language
                std::string data { text.substr(e + 1, end - e - 1) };

                if ((text[c + 1] | 32) == 'b')
                    data = DecodeBase64(data);
                else
                {
                    std::replace(data.begin(), data.end(), '_', ' ');
                    data = DecodeQuotedPrintable(data);
                }

                // A character may be in two words
                if (Lower(name) != Lower(charset))
                    flush();

                charset = name;
                pending += data;
                i = end + 2;
                afterWord = true;
                continue;
            }
        }

        // Spaces between two words aren't of the text
        if (afterWord && (text[i] == ' ' || text[i] == '\t'))
        {
            const auto next { text.find_first_not_of(" \t", i) };

            if (next != std::string::npos && text.compare(next, 2, "=?") == 0)
            {
                i = next;
                continue;
            }
        }

        flush();
        afterWord = false;
        out += text[i++];
    }

    flush();
    return ToUtf8(out, ""); // What wasn't encoded
}

/// As encoded words if it has to be.
static std::string EncodeWords(const std::string &text) noexcept
{
    if (std::all_of(text.begin(), text.end(), [](char c){ return c >= 32 && c < 127; }) && text.find("=?") == std::string::npos)
        return text;

    std::string out;

    for (size_t i = 0; i < text.size(); )
    {
        const std::string part { Cut(text.substr(i), 42) };
        out += (out.empty() ? "" : "\r\n ") + std::string("=?utf-8?B?") + EncodeBase64(part, 0) + "?=";
        i += std::max<size_t>(1, part.size());
    }

    return out;
}

/* ------------------------------------------ Addresses ------------------------------------------ */

std::string Address::text() const noexcept
{
    return name.empty() ? email : name + " <" + email + ">";
}

static std::string EncodeAddress(const Address &a) noexcept
{
    if (a.name.empty())
        return a.email;

    std::string name { EncodeWords(a.name) };

    if (name == a.name && name.find_first_of("()<>[]:;@\\,.\"") != std::string::npos)
    {
        std::string quoted { "\"" };

        for (const char c : a.name)
        {
            if (c == '"' || c == '\\')
                quoted += '\\';
            quoted += c;
        }

        name = quoted + "\"";
    }

    return name + " <" + a.email + ">";
}

static std::string EncodeAddresses(const std::vector<Address> &list) noexcept
{
    std::string out;

    for (const Address &a : list)
        out += (out.empty() ? "" : ",\r\n ") + EncodeAddress(a);

    return out;
}

std::vector<Address> ParseAddresses(const std::string &text) noexcept
{
    std::vector<Address> out;
    std::string name, email, comment;
    bool quoted { false }, inAddress { false }, hadAddress { false };
    int comments { 0 };
    const auto finish { [&]{
        Address a;
        a.name = Trim(DecodeWords(Trim(name)));
        a.email = Trim(email);

        // Only an address
        if (!hadAddress)
        {
            a.email = a.name;
            a.name = Trim(DecodeWords(Trim(comment)));
        }

        // 'ana@example.com' <ana@example.com>
        if (a.name.size() > 1 && a.name.front() == '\'' && a.name.back() == '\'')
            a.name = a.name.substr(1, a.name.size() - 2);

        if (a.name == a.email)
            a.name.clear();

        if (!a.email.empty())
            out.push_back(std::move(a));

        name.clear();
        email.clear();
        comment.clear();
        hadAddress = false;
    } };

    for (size_t i = 0; i < text.size(); i++)
    {
        const char c { text[i] };

        if (quoted)
        {
            if (c == '\\' && i + 1 < text.size())
                name += text[++i];
            else if (c == '"')
                quoted = false;
            else
                name += c;
        }
        else if (comments > 0)
        {
            comments += c == '(' ? 1 : c == ')' ? -1 : 0;

            if (comments > 0)
                comment += c;
        }
        else if (inAddress)
        {
            if (c == '>')
                inAddress = false;
            else
                email += c;
        }
        else if (c == '"')
            quoted = true;
        else if (c == '(')
            comments++;
        else if (c == '<')
        {
            inAddress = true;
            hadAddress = true;
        }
        else if (c == ',' || c == ';')
            finish();
        else if (c == ':' && !hadAddress && name.find('@') == std::string::npos)
            name.clear(); // "undisclosed-recipients:;"
        else if (c != '\r' && c != '\n')
            name += c;
    }

    finish();
    return out;
}

/* ------------------------------------------- Parsing ------------------------------------------- */

/// Headers, in order: name (lowercase) and value (one line).
using Headers = std::vector<std::pair<std::string, std::string>>;

/// Reads the headers at the start of @p source, and where what's after them is.
static Headers ParseHeaders(std::string_view source, size_t &body) noexcept
{
    Headers out;
    size_t i { 0 };

    while (i < source.size())
    {
        size_t end { source.find('\n', i) };
        end = end == std::string_view::npos ? source.size() : end;
        std::string_view line { source.substr(i, end - i) };

        if (line.ends_with('\r'))
            line.remove_suffix(1);

        i = std::min(source.size(), end + 1);

        if (line.empty())
            break;

        if ((line[0] == ' ' || line[0] == '\t') && !out.empty())
        {
            out.back().second += ' ' + Trim(line);
            continue;
        }

        if (const auto colon { line.find(':') }; colon != std::string_view::npos && colon > 0)
            out.emplace_back(Lower(Trim(line.substr(0, colon))), Trim(line.substr(colon + 1)));
    }

    body = i;
    return out;
}

static std::string Get(const Headers &headers, std::string_view name) noexcept
{
    for (const auto &[n, value] : headers)
        if (n == name)
            return value;

    return {};
}

/// "text/plain; charset=utf-8; name*=utf-8''caf%C3%A9.txt"
struct Parameters
{
    std::string value; // Lowercase
    std::map<std::string, std::string> list;

    explicit Parameters(const std::string &text) noexcept
    {
        size_t i { text.find(';') };
        value = Lower(Trim(std::string_view(text).substr(0, i)));
        std::map<std::string, std::string> pieces; // "name*0*": in order, for long ones

        while (i != std::string::npos && i < text.size())
        {
            const size_t eq { text.find('=', ++i) };

            if (eq == std::string::npos)
                break;

            const std::string name { Lower(Trim(std::string_view(text).substr(i, eq - i))) };
            std::string v;
            i = eq + 1;

            while (i < text.size() && (text[i] == ' ' || text[i] == '\t'))
                i++;

            if (i < text.size() && text[i] == '"')
            {
                for (i++; i < text.size() && text[i] != '"'; i++)
                {
                    if (text[i] == '\\' && i + 1 < text.size())
                        i++;
                    v += text[i];
                }
                i = text.find(';', i);
            }
            else
            {
                const size_t end { text.find(';', i) };
                v = Trim(std::string_view(text).substr(i, end == std::string::npos ? end : end - i));
                i = end;
            }

            if (const auto star { name.find('*') }; star == std::string::npos)
                list.emplace(name, v);
            else
                pieces[name] = v;
        }

        // RFC 2231: charset'language'text with %XX
        std::map<std::string, std::pair<std::string, std::string>> joined; // Charset and text

        for (const auto &[name, v] : pieces)
        {
            const std::string base { name.substr(0, name.find('*')) };
            auto &[charset, all] { joined[base] };

            if (!name.ends_with('*'))
            {
                all += v;
                continue;
            }

            std::string rest { v };

            if (const auto a { v.find('\'') }; all.empty() && a != std::string::npos)
                if (const auto b { v.find('\'', a + 1) }; b != std::string::npos)
                {
                    charset = v.substr(0, a);
                    rest = v.substr(b + 1);
                }

            all += DecodeFile(rest);
        }

        for (const auto &[name, v] : joined)
            list[name] = ToUtf8(v.second, v.first);
    }

    std::string get(const std::string &name) const noexcept
    {
        const auto it { list.find(name) };
        return it == list.end() ? std::string() : it->second;
    }
};

/// The bodies and files of a message, as they're found.
struct Contents
{
    struct Block { std::string text, html; };
    std::vector<Block> blocks;
    std::vector<Attachment> files;
};

static void ParsePart(std::string_view source, Contents &out, int depth) noexcept
{
    size_t bodyAt { 0 };
    const Headers headers { ParseHeaders(source, bodyAt) };
    const std::string_view body { source.substr(bodyAt) };
    const std::string typeText { Get(headers, "content-type") };
    const Parameters type { typeText.empty() ? "text/plain" : typeText }, disposition { Get(headers, "content-disposition") };

    if (type.value.starts_with("multipart/") && depth < 20)
    {
        const std::string mark { "--" + type.get("boundary") };
        std::vector<std::string_view> parts;
        size_t from { std::string_view::npos };

        if (mark.size() > 2)
            for (size_t i = 0; i < body.size(); )
            {
                size_t end { body.find('\n', i) };
                end = end == std::string_view::npos ? body.size() : end + 1;

                if (body.substr(i, mark.size()) == mark)
                {
                    if (from != std::string_view::npos)
                        parts.push_back(body.substr(from, i - from));

                    from = body.substr(i + mark.size(), 2) == "--" ? std::string_view::npos : end;

                    if (from == std::string_view::npos)
                        break;
                }

                i = end;
            }

        // Cut
        if (from != std::string_view::npos && from < body.size())
            parts.push_back(body.substr(from));

        if (type.value != "multipart/alternative")
        {
            for (const auto part : parts)
                ParsePart(part, out, depth + 1);
            return;
        }

        // The same, in several ways: the best one is shown, the text is for the rest
        Contents::Block chosen;

        for (const auto part : parts)
        {
            Contents one;
            ParsePart(part, one, depth + 1);

            for (const auto &b : one.blocks)
            {
                if (!b.html.empty())
                    chosen.html += b.html;
                if (!b.text.empty() && b.html.empty())
                    chosen.text = b.text;
            }

            for (auto &file : one.files)
                out.files.push_back(std::move(file));
        }

        out.blocks.push_back(std::move(chosen));
        return;
    }

    const std::string encoding { Lower(Trim(Get(headers, "content-transfer-encoding"))) };
    std::string data { encoding == "base64" ? DecodeBase64(body) : encoding == "quoted-printable" ? DecodeQuotedPrintable(body) : std::string(body) };
    std::string name { disposition.get("filename") };

    if (name.empty())
        name = type.get("name");

    name = DecodeWords(name);
    std::replace(name.begin(), name.end(), '/', '-');
    const bool plain { type.value == "text/plain" || type.value == "text" || type.value.empty() }, html { type.value == "text/html" };

    if ((plain || html) && disposition.value != "attachment" && name.empty())
    {
        data = ToUtf8(data, type.get("charset"));
        std::erase(data, '\r');

        if (plain && Lower(type.get("format")) == "flowed")
        {
            // Lines ended with a space go on in the next one
            std::string joined;
            const bool remove { Lower(type.get("delsp")) == "yes" };
            size_t i { 0 };

            while (i < data.size())
            {
                size_t end { data.find('\n', i) };
                end = end == std::string::npos ? data.size() : end;
                std::string line { data.substr(i, end - i) };

                const auto quotes { [](const std::string &l){ size_t n { 0 }; while (n < l.size() && l[n] == '>') n++; return n; } };
                const size_t level { quotes(line) };
                i = end + 1;

                while (line.ends_with(' ') && line != "-- " && i < data.size())
                {
                    size_t nextEnd { data.find('\n', i) };
                    nextEnd = nextEnd == std::string::npos ? data.size() : nextEnd;
                    std::string next { data.substr(i, nextEnd - i) };

                    if (quotes(next) != level)
                        break;

                    next.erase(0, level);

                    if (next.starts_with(' '))
                        next.erase(0, 1);

                    if (remove)
                        line.pop_back();

                    line += next;
                    i = nextEnd + 1;
                }

                if (level == 0 && line.starts_with(' '))
                    line.erase(0, 1);

                joined += line + "\n";
            }

            data = std::move(joined);
        }

        Contents::Block block;
        (html ? block.html : block.text) = std::move(data);
        out.blocks.push_back(std::move(block));
        return;
    }

    if (type.value == "application/pgp-signature" || type.value == "application/pkcs7-signature" || type.value == "application/x-pkcs7-signature")
        return;

    Attachment file;
    file.type = type.value.empty() ? "application/octet-stream" : type.value;

    if (file.type == "application/octet-stream" && !name.empty())
        file.type = TypeOf(name);

    if (name.empty() && type.value == "message/rfc822")
    {
        size_t ignored { 0 };
        name = DecodeWords(Get(ParseHeaders(data, ignored), "subject"));
        std::replace(name.begin(), name.end(), '/', '-');
        name = (name.empty() ? "Message" : name) + ".eml";
    }

    if (name.empty())
        name = (file.type.starts_with("image/") ? "Image." : file.type == "text/calendar" ? "Invitation." : "Attachment.") +
               (file.type == "image/jpeg" ? "jpg" : file.type == "text/calendar" ? "ics" : file.type == "text/plain" ? "txt" : file.type.substr(file.type.find('/') + 1));

    const std::string id { Trim(Get(headers, "content-id")) };
    file.id = id.size() > 1 && id[0] == '<' ? id.substr(1, id.find('>') - 1) : id;
    file.name = std::move(name);
    file.data = std::move(data);
    file.shown = disposition.value == "inline" && file.type.starts_with("image/"); // Where it goes is decided later
    out.files.push_back(std::move(file));
}

std::string Mail::Header(std::string_view source, std::string_view name) noexcept
{
    size_t body { 0 };
    return Get(ParseHeaders(source, body), Lower(name));
}

/// The ids in @p text ("<a@b> <c@d>"), without "<>".
static std::vector<std::string> Ids(const std::string &text) noexcept
{
    std::vector<std::string> out;

    for (size_t i = text.find('<'); i != std::string::npos; i = text.find('<', i))
    {
        const size_t end { text.find('>', i) };

        if (end == std::string::npos)
            break;

        std::string id { Trim(std::string_view(text).substr(i + 1, end - i - 1)) };
        std::erase(id, ' ');

        if (!id.empty())
            out.push_back(std::move(id));

        i = end;
    }

    return out;
}

Mail Mail::Parse(std::string_view source, bool headersOnly) noexcept
{
    Mail out;
    size_t bodyAt { 0 };
    const Headers headers { ParseHeaders(source, bodyAt) };
    const auto first { [](std::vector<Address> list){ return list.empty() ? Address {} : list.front(); } };
    out.from = first(ParseAddresses(Get(headers, "from")));
    out.sender = first(ParseAddresses(Get(headers, "sender")));
    out.to = ParseAddresses(Get(headers, "to"));
    out.cc = ParseAddresses(Get(headers, "cc"));
    out.bcc = ParseAddresses(Get(headers, "bcc"));
    out.replyTo = ParseAddresses(Get(headers, "reply-to"));
    out.subject = Trim(DecodeWords(Get(headers, "subject")));
    out.date = ParseDate(Get(headers, "date"));

    if (const auto ids { Ids(Get(headers, "message-id")) }; !ids.empty())
        out.id = ids.front();

    out.references = Ids(Get(headers, "references"));

    for (const std::string &id : Ids(Get(headers, "in-reply-to")))
    {
        std::erase(out.references, id);
        out.references.push_back(id);
        break; // Others put more things there
    }

    if (headersOnly)
        return out;

    Contents contents;
    ParsePart(source, contents, 0);

    for (const auto &b : contents.blocks)
        out.rich |= !b.html.empty();

    for (const auto &b : contents.blocks)
    {
        const std::string text { b.text.empty() ? HtmlToText(b.html) : b.text };

        if (!text.empty())
            out.text += (out.text.empty() || out.text.ends_with('\n') ? "" : "\n") + text;

        out.html += b.html.empty() ? TextToHtml(b.text) : b.html;
    }

    out.attachments = std::move(contents.files);

    // In the text (cid:), or after it
    for (Attachment &a : out.attachments)
    {
        const bool referred { !a.id.empty() && out.html.find("cid:" + a.id) != std::string::npos };
        a.shown = referred && a.type.starts_with("image/");
    }

    return out;
}

/* ------------------------------------------- Writing ------------------------------------------- */

static std::string Random() noexcept
{
    static constexpr char digits[] { "0123456789ABCDEFGHJKMNPQRSTVWXYZ" };
    unsigned char bytes[20] {};

    if (getrandom(bytes, sizeof(bytes), 0) != sizeof(bytes))
        for (size_t i = 0; i < sizeof(bytes); i++)
            bytes[i] = uint8_t(rand());

    std::string out;

    for (const unsigned char b : bytes)
        out += digits[b & 31];

    return out;
}

std::string Mail::NewId(const std::string &email) noexcept
{
    const auto at { email.rfind('@') };
    return Random() + "@" + (at == std::string::npos ? "localhost" : email.substr(at + 1));
}

std::string Mail::build(bool draft) const noexcept
{
    std::string out;
    const auto header { [&out](const char *name, const std::string &value){
        if (!value.empty())
            out += std::string(name) + ": " + value + "\r\n";
    } };

    header("From", EncodeAddress(from));
    header("To", EncodeAddresses(to));
    header("Cc", EncodeAddresses(cc));

    if (draft)
        header("Bcc", EncodeAddresses(bcc));

    header("Reply-To", EncodeAddresses(replyTo));
    header("Subject", EncodeWords(subject));
    header("Date", MessageDate(date ? date : Now()));
    header("Message-ID", "<" + (id.empty() ? NewId(from.email) : id) + ">");

    if (!references.empty())
    {
        header("In-Reply-To", "<" + references.back() + ">");
        std::string all;

        // The first and the last ones, if they're many
        for (size_t i = 0; i < references.size(); i++)
            if (i == 0 || references.size() - i <= 20)
                all += (all.empty() ? "<" : "\r\n <") + references[i] + ">";

        header("References", all);
    }

    header("MIME-Version", "1.0");

const auto part { [](const char *type, const std::string &text){
        std::string out { std::string("Content-Type: ") + type + "; charset=utf-8\r\nContent-Transfer-Encoding: quoted-printable\r\n\r\n" + EncodeQuotedPrintable(text) };
        return out.ends_with("\r\n") ? out : out + "\r\n";
    } };

    const auto file { [](const Attachment &a, bool shown){
        const bool ascii { std::all_of(a.name.begin(), a.name.end(), [](char c){ return c >= 32 && c < 127 && c != '"' && c != '\\'; }) };
        std::string name { "filename=\"" + a.name + "\"" };

        if (!ascii)
        {
            static constexpr char hex[] { "0123456789ABCDEF" };
            name = "filename*=utf-8''";

            for (const char c : a.name)
                if (std::isalnum(uint8_t(c)) || c == '.' || c == '-' || c == '_')
                    name += c;
                else
                    ((name += '%') += hex[uint8_t(c) >> 4]) += hex[uint8_t(c) & 15];
        }

        const std::string type { a.type.empty() ? "application/octet-stream" : a.type };
        std::string out { "Content-Type: " + type + "\r\nContent-Disposition: " + (shown ? "inline; " : "attachment; ") + name + "\r\n" };

        if (shown)
            out += "Content-ID: <" + a.id + ">\r\n";

        if (type == "message/rfc822")
            return out + "\r\n" + a.data + (a.data.ends_with('\n') ? "" : "\r\n");

        return out + "Content-Transfer-Encoding: base64\r\n\r\n" + EncodeBase64(a.data) + "\r\n";
    } };

    const auto together { [](const char *type, const std::vector<std::string> &parts){
        const std::string mark { "=_" + Random() };
        std::string out { std::string("Content-Type: multipart/") + type + "; boundary=\"" + mark + "\"\r\n\r\n" };

        for (const std::string &p : parts)
            out += "--" + mark + "\r\n" + p;

        return out + "--" + mark + "--\r\n";
    } };

    // The text, also in HTML if it has styles (with the pictures in it), and the files
    std::vector<std::string> pictures, files;

    for (const Attachment &a : attachments)
    {
        const bool shown { rich && a.shown && !a.id.empty() };
        (shown ? pictures : files).push_back(file(a, shown));
    }

    std::string body { part("text/plain", text) };

    if (rich)
    {
        std::string styled { part("text/html", html) };

        if (!pictures.empty())
        {
            pictures.insert(pictures.begin(), std::move(styled));
            styled = together("related", pictures);
        }

        body = together("alternative", { body, styled });
    }

    if (!files.empty())
    {
        files.insert(files.begin(), std::move(body));
        body = together("mixed", files);
    }

    return out + body;
}

std::string TypeOf(const std::string &name) noexcept
{
    static const std::map<std::string, const char*> types {
        { "png", "image/png" }, { "jpg", "image/jpeg" }, { "jpeg", "image/jpeg" }, { "gif", "image/gif" }, { "webp", "image/webp" }, { "svg", "image/svg+xml" }, { "heic", "image/heic" }, { "bmp", "image/bmp" }, { "tiff", "image/tiff" },
        { "pdf", "application/pdf" }, { "zip", "application/zip" }, { "gz", "application/gzip" }, { "tar", "application/x-tar" }, { "7z", "application/x-7z-compressed" }, { "rar", "application/vnd.rar" },
        { "txt", "text/plain" }, { "md", "text/markdown" }, { "csv", "text/csv" }, { "html", "text/html" }, { "ics", "text/calendar" }, { "vcf", "text/vcard" }, { "json", "application/json" }, { "xml", "application/xml" },
        { "doc", "application/msword" }, { "docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document" },
        { "xls", "application/vnd.ms-excel" }, { "xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet" },
        { "ppt", "application/vnd.ms-powerpoint" }, { "pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation" },
        { "odt", "application/vnd.oasis.opendocument.text" }, { "ods", "application/vnd.oasis.opendocument.spreadsheet" }, { "odp", "application/vnd.oasis.opendocument.presentation" },
        { "mp3", "audio/mpeg" }, { "m4a", "audio/mp4" }, { "wav", "audio/wav" }, { "ogg", "audio/ogg" }, { "flac", "audio/flac" }, { "mp4", "video/mp4" }, { "mov", "video/quicktime" }, { "mkv", "video/x-matroska" }, { "webm", "video/webm" },
        { "eml", "message/rfc822" } };

    const auto dot { name.rfind('.') };
    const auto it { dot == std::string::npos ? types.end() : types.find(Lower(name.substr(dot + 1))) };
    return it == types.end() ? "application/octet-stream" : it->second;
}

std::string BareSubject(const std::string &subject) noexcept
{
    std::string s { Trim(subject) };

    for (bool any { true }; any; )
    {
        any = false;

        for (const char *prefix : { "re:", "fwd:", "fw:", "rv:", "aw:", "wg:", "tr:", "res:", "enc:" })
            if (StartsWithNoCase(s, prefix))
            {
                s = Trim(std::string_view(s).substr(std::strlen(prefix)));
                any = true;
            }
    }

    return s;
}

std::string Prefixed(const std::string &prefix, const std::string &subject) noexcept
{
    return StartsWithNoCase(subject, Trim(prefix)) ? subject : prefix + subject;
}

// Where a forwarded message's body starts (see WithForwarded())
static constexpr std::string_view ForwardedMark { "<div data-cz-forwarded" };

std::string WithForwarded(const std::string &written, const std::string &forwarded) noexcept
{
    const std::string lower { Lower(forwarded) };
    const size_t body { lower.find("<body") };
    std::string styles, attributes, inner;

    // The styles before the body (those in it stay where they are)
    for (size_t at { lower.find("<style") }; at != std::string::npos && (body == std::string::npos || at < body); )
    {
        const size_t end { lower.find("</style>", at) };

        if (end == std::string::npos)
            break;

        styles += forwarded.substr(at, end + 8 - at) + "\n";
        at = lower.find("<style", end);
    }

    if (const size_t open { body == std::string::npos ? std::string::npos : lower.find('>', body) }; open != std::string::npos)
    {
        attributes = forwarded.substr(body + 5, open - body - 5);

        if (attributes.ends_with('/'))
            attributes.pop_back();

        const size_t close { lower.rfind("</body") };
        inner = forwarded.substr(open + 1, (close == std::string::npos || close < open ? forwarded.size() : close) - open - 1);
    }
    else
    {
        // No body: without what's around it
        const size_t head { lower.find("</head>") };
        inner = head == std::string::npos ? forwarded : forwarded.substr(head + 7);

        for (const std::string_view tag : { "</html>", "<html>" })
            if (const size_t at { Lower(inner).find(tag) }; at != std::string::npos)
                inner.erase(at, tag.size());
    }

    std::string out { written };
    const std::string writtenLower { Lower(out) };

    if (const size_t end { writtenLower.rfind("</body") }; end != std::string::npos)
        out.erase(end);

    out += std::string(ForwardedMark) + attributes + ">\n" + inner + "\n</div>\n</body></html>\n";

    if (const size_t head { Lower(out).find("</head>") }; head != std::string::npos)
        out.insert(head, styles);
    else
        out.insert(0, "<html><head>" + styles + "</head>");

    return out;
}

bool SplitForwarded(const std::string &html, std::string &written, std::string &forwarded) noexcept
{
    const size_t at { html.find(ForwardedMark) };

    if (at == std::string::npos)
        return false;

    const std::string lower { Lower(html) };
    const size_t headOpen { lower.find("<head") }, headClose { lower.find("</head>") };
    const std::string head { headOpen != std::string::npos && headClose != std::string::npos && headClose < at ? html.substr(headOpen, headClose + 7 - headOpen) : "" };
    const size_t end { lower.rfind("</body") };
    written = html.substr(0, at) + "</body></html>\n";
    forwarded = "<html>" + head + "<body>" + html.substr(at, end == std::string::npos || end < at ? std::string::npos : end - at) + "</body></html>\n";
    return true;
}

}

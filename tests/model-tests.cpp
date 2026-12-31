#include <Model/Rich.h>
#include <Model/Store.h>
#include <CZ/Core/Utils/CZBase64.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

using namespace CZ;
using namespace ML;

static int s_failed { 0 };

template <typename A, typename B>
static void Same(const A &a, const B &b, int line) noexcept
{
    if (a == b)
        return;

    s_failed++;
    fprintf(stderr, "line %d\n", line);

    if constexpr (std::is_convertible_v<A, std::string_view> && std::is_convertible_v<B, std::string_view>)
        fprintf(stderr, "  is:        %s\n  should be: %s\n", std::string(std::string_view(a)).c_str(), std::string(std::string_view(b)).c_str());
    else if constexpr (std::is_arithmetic_v<A> && std::is_arithmetic_v<B>)
        fprintf(stderr, "  is %lld, should be %lld\n", static_cast<long long>(a), static_cast<long long>(b));
}

#define SAME(a, b) Same(a, b, __LINE__)
#define OK(a) Same(bool(a), true, __LINE__)

static void Headers() noexcept
{
    SAME(DecodeWords("=?utf-8?q?Jos=C3=A9_Mu=C3=B1oz?="), "José Muñoz");
    SAME(DecodeWords("=?UTF-8?B?w6E=?= =?UTF-8?B?w6k=?= x"), "áé x");
    SAME(DecodeWords("=?utf-8?B?w?= =?utf-8?B?6E=?="), DecodeWords("=?utf-8?B?w?= =?utf-8?B?6E=?=")); // Not valid: doesn't crash
    SAME(DecodeWords("=?iso-8859-1?Q?Caf=E9?= bar"), "Café bar");
    SAME(DecodeWords("Caf\xe9"), "Café");
    SAME(DecodeWords("a =? b"), "a =? b");

    const auto list { ParseAddresses("\"Rojas, Ana\" <ana@example.com>, luis@example.com, =?utf-8?q?Jos=C3=A9?= <j@x.org>, bob@x.org (Bob B)") };
    SAME(list.size(), 4u);
    SAME(list[0].name, "Rojas, Ana");
    SAME(list[0].email, "ana@example.com");
    SAME(list[1].email, "luis@example.com");
    SAME(list[2].name, "José");
    SAME(list[3].name, "Bob B");
    SAME(ParseAddresses("undisclosed-recipients:;").size(), 0u);
    SAME(ParseAddresses("").size(), 0u);

    SAME(ParseDate("Tue, 15 Dec 2026 10:45:00 -0300"), 1797342300);
    SAME(ParseDate("Tue, 15 Dec 2026 13:45:00 +0000 (UTC)"), 1797342300);
    SAME(ParseDate("15-Dec-2026 13:45:00 +0000"), 1797342300);
    SAME(ParseDate("15 Dec 26 13:45 GMT"), 1797342300);
    SAME(ParseDate("Tue, 15 Dec 2026 08:45:00 EST"), 1797342300);
    SAME(ParseDate("nonsense"), 0);
    SAME(ParseDate(MessageDate(1797342300)), 1797342300);
    SAME(Prefixed("Re: ", "RE: hi"), "RE: hi");
    SAME(Prefixed("Re: ", "hi"), "Re: hi");
    SAME(BareSubject("Re: Fwd: RV: hi"), "hi");
}

static void Encodings() noexcept
{
    for (const std::string s : { "", "a", "ab", "abc", "\0\xff\x10z" })
        SAME(CZBase64::Decode(CZBase64::Encode(s, CZBase64::Standard, 76)), s);

    SAME(DecodeQuotedPrintable("a=3Db=\r\nc=20"), "a=bc ");
    SAME(DecodeQuotedPrintable("100% =zz ="), "100% =zz ");
    SAME(ToUtf8("\xc1rbol", "iso-8859-1"), "Árbol");
    SAME(ToUtf8("\x93hi\x94", "iso-8859-1"), "“hi”");
    SAME(ToUtf8("ok \xff", "utf-8"), "ok ÿ");
    SAME(Cut("añb", 2), "a");
    SAME(DecodeFile(EncodeFile("INBOX/Año & <x>")), "INBOX/Año & <x>");
    SAME(EncodeFile(".."), "%2E.");
    SAME(Unescape(Escape("a\tb\\n\nc")), "a\tb\\n\nc");
}

static void Build() noexcept
{
    Mail m;
    m.from = { "Ana \"A\" Rojas", "ana@example.com" };
    m.to = { { "José", "jose@example.net" }, { "", "x@example.org" } };
    m.bcc = { { "", "secret@example.org" } };
    m.subject = "Año nuevo: un asunto bastante largo, con acentos, que no cabe en una línea 🎉";
    m.text = "Hola,\n\n.punto\nFrom aquí\nuna línea " + std::string(200, 'x') + " ñandú = \n\nChao\n";
    m.references = { "a@b", "c@d" };
    m.date = 1797342300;
    m.attachments = { { "año.pdf", "application/pdf", "", std::string("\0\1\2%PDF", 7), false }, { "a.txt", "text/plain", "", "hi", false } };
    const std::string source { m.build() };
    OK(source.find("secret@") == std::string::npos);
    OK(m.build(true).find("secret@") != std::string::npos);

    for (size_t i = 0; i < source.size(); )
    {
        const size_t end { source.find("\r\n", i) };
        OK(end != std::string::npos && end - i <= 998);
        i = end + 2;
    }

    const Mail r { Mail::Parse(source) };
    SAME(r.from.name, m.from.name);
    OK(r.to == m.to);
    SAME(r.subject, m.subject);
    SAME(r.text, m.text);
    OK(r.references == m.references);
    SAME(r.date, m.date);
    SAME(r.attachments.size(), 2u);
    SAME(r.attachments[0].name, "año.pdf");
    SAME(r.attachments[0].data, m.attachments[0].data);
    SAME(r.attachments[1].data, "hi");
    OK(!r.id.empty());
}

static void Styles() noexcept
{
    Rich r;
    const auto line { [&r](Rich::Line l, std::string_view text = "", Rich::Style style = {}) -> Rich::Line& {
        l.add(text, style);
        return r.lines.emplace_back(std::move(l));
    } };
    Rich::Style bold, big, red, link, picture, all;
    bold.bold = true;
    big.size = 24.f;
    big.family = "Georgia,serif";
    red.color = 0xFFFF3B30;
    link.link = "https://example.com/?a=1&b=2";
    picture.picture = "p1@x";
    all.bold = all.italic = all.underline = all.strike = true;
    Rich::Line &first { line({}, "Hello  ") };
    first.add("there", bold);
    first.add(" & <you> ", red);
    first.add("here", link);
    line({});
    line({ .align = Rich::Align::Center }, "Title", big);
    line({ .list = Rich::List::Bullets }, "one");
    line({ .list = Rich::List::Bullets, .indent = 1 }, "inside", all);
    line({ .list = Rich::List::Bullets }, "two");
    line({ .list = Rich::List::Numbers }, "first");
    line({ .list = Rich::List::Numbers });
    line({ .indent = 2 }, "further");
    line({}).add("", picture);
    picture.width = 240;
    r.lines.back().add("", picture);
    line({});
    line({}, "On Monday, Ana wrote:");
    line({ .quote = 1 }, "quoted");
    line({ .quote = 1 });
    line({ .quote = 2 }, "older https://x.org");
    line({}, "end");
    OK(!r.plain());
    OK(Rich::FromHtml(r.html()) == r);
    SAME(Rich::FromHtml(r.html()).html(), r.html());
    SAME(r.pictures().size(), 2u);
    SAME(Rich::FromHtml("<img src='cid:a' width='50%'>").lines[0].runs[0].style.width, 0);
    SAME(r.text(), "Hello  there & <you> here <https://example.com/?a=1&b=2>\n\nTitle\n• one\n    • inside\n• two\n1. first\n2. \n        further\n\n\nOn Monday, Ana wrote:\n> quoted\n>\n>> older https://x.org\nend");

    const std::string text { "Hi,\n\n> a\n>\n>> b\n\nbye" };
    const Rich plain { Rich::FromText(text) };
    OK(plain.plain());
    SAME(plain.text(), text);
    OK(Rich::FromHtml(plain.html()) == plain);

    // Others'
    SAME(Rich::FromHtml("<p>One</p><p>Two<br>three</p><ul><li><p>a</p></li><li>b</li></ul><table><tr><td>x</td><td>y</td></tr></table>").text(), "One\n\nTwo\nthree\n\n• a\n• b\n\nx y");
    SAME(Rich::FromHtml("<style>p{}</style><div style='display:none'>pre</div><span style=\"color:#000000;font-family:-apple-system\">x</span>").html(), Rich::FromText("x").html());
    OK(Rich::FromHtml("<font color=red size=5>x</font>").lines[0].runs[0].style.color == 0xFFFF0000);
    OK(Rich::FromHtml("").lines.empty());

    for (size_t i = 0; i < r.html().size(); i++)
        Rich::FromHtml(std::string_view(r.html()).substr(0, i));

    // In a message
    Mail m;
    m.from = { "Ana", "ana@example.com" };
    m.text = r.text();
    m.html = r.html();
    m.rich = true;
    m.attachments = { { "p.png", "image/png", "p1@x", "picture", true }, { "a.pdf", "application/pdf", "", "file", false } };
    const Mail back { Mail::Parse(m.build()) };
    OK(back.rich);
    SAME(back.html, m.html);
    SAME(back.text, m.text + "\n");
    SAME(back.attachments.size(), 2u);
    SAME(back.attachments[0].id, "p1@x");
    SAME(back.attachments[0].data, "picture");
    OK(back.attachments[0].shown);
    OK(!back.attachments[1].shown);
    OK(Rich::FromHtml(back.html) == r);
}

static void Parse() noexcept
{
    const std::string source {
        "From: a@b.c\r\nSubject: x\r\nContent-Type: multipart/mixed; boundary=\"1\"\r\n\r\npreamble\r\n--1\r\n"
        "Content-Type: multipart/alternative; boundary=2\r\n\r\n--2\r\nContent-Type: text/plain\r\n\r\nplain\r\n--2\r\n"
        "Content-Type: multipart/related; boundary=3\r\n\r\n--3\r\nContent-Type: text/html; charset=iso-8859-1\r\n\r\n<p>caf\xe9 <img src=\"cid:p@x\"></p>\r\n--3\r\n"
        "Content-Type: image/png\r\nContent-ID: <p@x>\r\nContent-Transfer-Encoding: base64\r\n\r\nAAEC\r\n--3--\r\n--2--\r\n--1\r\n"
        "Content-Type: application/pdf; name*0*=utf-8''caf%C3%A9; name*1=.pdf\r\nContent-Transfer-Encoding: base64\r\n\r\nAAEC\r\n--1--\r\n" };
    const Mail m { Mail::Parse(source) };
    OK(m.rich);
    OK(m.html.find("café") != std::string::npos);
    SAME(CZStringUtils::Trim(m.text), "plain");
    SAME(m.attachments.size(), 2u);
    OK(m.attachments[0].shown);
    SAME(m.attachments[1].name, "café.pdf");
    OK(!m.attachments[1].shown);

    // Cut anywhere
    for (size_t i = 0; i < source.size(); i++)
        Mail::Parse(source.substr(0, i));

    SAME(Mail::Parse("Content-Type: text/plain; format=flowed\r\n\r\none \r\ntwo\r\n> a \r\n> b\r\n").text, "one two\n> a b\n");
    SAME(Mail::Parse("").text, "");
    SAME(Mail::Parse("Content-Type: multipart/mixed\r\n\r\nx").text, "");
}

static void Html() noexcept
{
    SAME(HtmlToText("<style>x{}</style><p>Hi&nbsp;<b>Ana</b>,</p><p>one<br>two</p><ul><li>a</li><li>b</li></ul>&copy; 1 &lt; 2"), "Hi Ana,\n\none\ntwo\n\n• a\n• b\n\n© 1 < 2");
    SAME(HtmlToText("<blockquote>q<br>r</blockquote>end"), "> q\n> r\n\nend");
    SAME(HtmlToText("a <!-- b --> c < d"), "a c < d");
    SAME(HtmlToText("<a title=\"x > y\">z</a>"), "z");
    OK(TextToHtml("see https://x.org/a?b=1&c=2.").find("<a href=\"https://x.org/a?b=1&amp;c=2\">") != std::string::npos);
    OK(TextToHtml("(me@x.org)").find("(<a href=\"mailto:me@x.org\">me@x.org</a>)") != std::string::npos);
    OK(TextToHtml("<script>").find("<script>") == std::string::npos);
    SAME(TextToHtml("> a\nb"), "<blockquote type=\"cite\"><div>a</div></blockquote><div>b</div>");
    SAME(HtmlToText(TextToHtml("a\n\nb\n> c\n")), "a\n\nb\n> c");
    SAME(Preview("Hi\n\n> old\nOn Monday Ana wrote:\nthere"), "Hi there");
    SAME(Quote("a\n\n> b"), "> a\n>\n>> b\n");

    std::string deep;

    for (int i = 0; i < 100000; i++)
        deep += "<div>";

    OK(TameHtml(deep + "x").size() < 2000);
    OK(TameHtml(deep + "x").ends_with("x"));
    OK(TameHtml("a<script>b</script>c<form>d</form>") == "acd");

    // Sizes of the window become fixed ones, but only in styles
    OK(TameStyles("<div style=\"height:100vh;width:50%\">100vh</div>", false) == "<div style=\"height:600px;width:50%\">100vh</div>");
    OK(TameStyles("<style>a{min-height:1.5VH;margin:3px;color:#5vh}</style>", false) == "<style>a{min-height:9px;margin:3px;color:#5vh}</style>");
    OK(TameStyles("<a href=\"x?style=10vh\" title='10vh'>y</a>", false) == "<a href=\"x?style=10vh\" title='10vh'>y</a>");
    OK(TameStyles("<style>@media (prefers-color-scheme:dark){}</style>", false).find("prefers-color-scheme") == std::string::npos);
    OK(TameStyles("<style>@media (prefers-color-scheme:dark){}</style>", true).find("prefers-color-scheme") != std::string::npos);
    OK(KnowsDark("<head><meta name=\"color-scheme\" content=\"light dark\"></head>") && !KnowsDark("<meta name=\"color-scheme\" content=\"light\">color-scheme dark"));
    OK(HasColors("<p style=\"color:#f00\">") && !HasColors("<p style=\"color:#000000\">"));
}

static void Storing() noexcept
{
    char dir[] { "/tmp/cz-mail-tests-XXXXXX" };
    OK(mkdtemp(dir));
    setenv("XDG_DATA_HOME", dir, 1);
    const Files files { "acc" };
    std::vector<Mailbox> boxes(3);
    boxes[0].name = "INBOX";
    boxes[0].role = Role::Inbox;
    boxes[0].unseen = 1;
    boxes[1].name = "Trash";
    boxes[1].role = Role::Trash;
    boxes[2].name = "A/b c";
    boxes[2].modSeq = 1ull << 40;
    OK(files.saveMailboxes(boxes));
    SAME(files.mailboxes().size(), 3u);
    SAME(files.mailboxes()[2].modSeq, 1ull << 40);

    Message a, b;
    a.account = b.account = "acc";
    a.box = b.box = "INBOX";
    a.ref = { "INBOX", 1 };
    b.ref = { "INBOX", 2 };
    a.id = "a@x";
    b.id = "b@x";
    b.references = { "a@x" };
    a.subject = "tab\there\nline";
    a.from = { "Ána", "ana@x.org" };
    a.to = { { "", "b@x" }, { "C", "c@x" } };
    a.date = 1;
    b.date = 2;
    b.flags = Flag::Seen;
    OK(files.saveIndex("INBOX", { a, b }));

    Store store;
    store.load({ "acc" });
    SAME(store.account("acc")->messages["INBOX"].size(), 2u);
    const Message *m { store.message("acc/INBOX/1") };
    OK(m);
    SAME(m->subject, a.subject);
    OK(m->to == a.to);
    SAME(store.conversation(m->key()).size(), 2u);
    OK(Matches(*m, SearchWords("ANA tab")));
    OK(!Matches(*m, SearchWords("ana zzz")));
    SAME(store.people("an", 5).size(), 1u);

    // Moved, then read: both told by where it was
    Change move, read;
    move.id = NewChangeId();
    move.kind = Change::Kind::Move;
    move.box = "Trash";
    move.messages = { { "INBOX", 1 } };
    read.id = NewChangeId();
    read.flags = Flag::Seen;
    read.messages = { { "INBOX", 1 } };
    OK(move.id < read.id);
    files.saveChange(move);
    files.saveChange(read);
    OK(*files.change(move.id) == move);
    store.load({ "acc" });
    SAME(store.account("acc")->messages["INBOX"].size(), 1u);
    SAME(store.account("acc")->messages["Trash"].size(), 1u);
    SAME(store.message("acc/INBOX/1")->box, "Trash");
    OK(store.message("acc/INBOX/1")->has(Flag::Seen));
    SAME(store.mailbox("acc", Role::Inbox)->unseen, 0u);
    SAME(store.mailbox("acc", Role::Trash)->unseen, 0u);

    // The first one was done by the task
    Message moved { a };
    moved.box = "Trash";
    moved.ref = { "Trash", 7 };
    files.saveMoved({ { { "INBOX", 1 }, { "Trash", 7 } } });
    files.saveIndex("Trash", { moved });
    files.saveIndex("INBOX", { b });
    OK(files.removeChange(move.id));
    OK(!files.removeChange(move.id));
    store.load({ "acc" });
    SAME(store.message("acc/INBOX/1")->ref.uid, 7u);
    OK(store.message("acc/Trash/7")->has(Flag::Seen));

    // To be sent
    Mail mail;
    mail.from = { "", "ana@x.org" };
    mail.subject = "Out";
    Change send;
    send.id = NewChangeId();
    send.kind = Change::Kind::Send;
    WriteFile(files.messagePath({ "@" + send.id, 1 }), mail.build(true));
    files.saveChange(send);
    store.load({ "acc" });
    OK(store.mailbox("acc", Role::Outbox));
    SAME(store.account("acc")->messages["@outbox"].front().subject, "Out");
    OK(files.takeChange(send.id));
    OK(!files.takeChange(send.id));
    SAME(files.changes().size(), 2u);
    files.returnChanges();
    OK(files.takeChange(send.id));
    OK(files.removeChange(send.id));

    // Refused by the server, to be tried again
    Change refused;
    refused.id = NewChangeId();
    refused.kind = Change::Kind::Erase;
    refused.messages = { { "A b", 3 } };
    refused.after = 1234;
    refused.tries = 2;
    files.saveChange(refused);
    OK(files.change(refused.id) == refused);
    OK(files.removeChange(refused.id));

    files.request({ "message", "A/b c", "7" });
    files.request({ "message", "A/b c", "7" });
    const auto requests { files.takeRequests() };
    SAME(requests.size(), 1u);
    SAME(requests[0][1], "A/b c");
    SAME(files.takeRequests().size(), 0u);

    Settings s;
    s.signature = "a\nb";
    s.organize = false;
    s.pictures = PictureQuality::Medium;
    OK(s.save());
    SAME(Settings::Load().signature, "a\nb");
    OK(!Settings::Load().organize);
    OK(Settings::Load().pictures == PictureQuality::Medium);

    SAME(files.signaturePicture(), "");
    OK(files.setSignaturePicture("picture"));
    SAME(files.signaturePicture(), "picture");
    OK(files.setSignaturePicture(""));
    SAME(files.signaturePicture(), "");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

static void Forwarding() noexcept
{
    const std::string written { "<html><head><meta charset=\"utf-8\"></head><body>\n<div>Look</div>\n</body></html>\n" };
    const std::string original { "<!DOCTYPE html><html><head><style>td { color: red }</style></head><body style=\"margin:0\" bgcolor=\"#eee\"><table><tr><td>Hi</td></tr></table></body></html>" };
    const std::string sent { WithForwarded(written, original) };

    // The styles in the head, the body as it was, after what's written
    OK(sent.find("<style>td { color: red }</style>") < sent.find("</head>"));
    OK(sent.find("<div>Look</div>") < sent.find("<div data-cz-forwarded style=\"margin:0\" bgcolor=\"#eee\">"));
    OK(sent.find("<table><tr><td>Hi</td></tr></table>") != std::string::npos);
    SAME(sent.find("<body", sent.find("<body") + 1), std::string::npos);

    // A draft: split again
    std::string text, html;
    OK(SplitForwarded(sent, text, html));
    OK(text.find("<div>Look</div>") != std::string::npos);
    SAME(text.find("Hi"), std::string::npos);
    OK(html.find("<style>td { color: red }</style>") != std::string::npos);
    OK(html.find("<td>Hi</td>") != std::string::npos);
    OK(!SplitForwarded(written, text, html));

    // Without a body
    OK(WithForwarded(written, "<p>Only</p>").find("<p>Only</p>\n</div>") != std::string::npos);
}

int main()
{
    Headers();
    Encodings();
    Build();
    Styles();
    Parse();
    Html();
    Storing();
    Forwarding();
    printf(s_failed ? "%d failed\n" : "All right\n", s_failed);
    return s_failed ? 1 : 0;
}

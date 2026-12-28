#include <App/ComposeWindow.h>
#include <App/App.h>
#include <App/Loader.h>
#include <App/Paint.h>
#include <App/Pictures.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKScene.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/Events/CZCloseEvent.h>
#include <CZ/Core/Events/CZColorSchemeEvent.h>
#include <CZ/Core/Events/CZKeyboardKeyEvent.h>
#include <CZ/Core/Events/CZLayoutEvent.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/Marco/MDNDOffer.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <sys/epoll.h>
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <cmath>
#include <utility>

#include <CZ/Core/CZKeymap.h>
#include <CZ/Core/CZWeak.h>

using namespace CZ;
namespace fs = std::filesystem;

namespace ML
{

static constexpr uint64_t MaxFiles { 25 << 20 };    // What most servers take
static constexpr uint64_t MaxPictures { 200 << 20 }; // The ones added, before they're compressed
static constexpr size_t MaxQuoted { 400 };          // Lines

/* -------------------------------------------- Draft -------------------------------------------- */

/// A picture that can be compressed gets a number.
static void Number(Attachment &a) noexcept
{
    static uint32_t last { 0 };

    if (!Pictures::IsSignature(a.id) && Pictures::CanCompress(a))
        a.added = ++last;
}

static void AddPicture(Rich &text, const Attachment &picture) noexcept
{
    Rich::Style style;
    style.picture = picture.id;
    style.width = Pictures::SignatureSize(picture.data).width();
    text.lines.back().add("", style);
}

Rich Letter::signature() noexcept
{
    const std::string written { App::Data().settings.signature };
    Attachment picture { Pictures::Signature(account) };
    Rich out { Rich::FromText(written.empty() ? "" : "\n\n" + written) };

    if (!picture.data.empty())
    {
        out.add(Rich::FromText(written.empty() ? "\n" : ""));
        AddPicture(out, picture);
        mail.attachments.push_back(std::move(picture));
    }

    return out;
}

Letter Letter::New(const std::string &account) noexcept
{
    Letter d;
    d.account = App::Data().account(account) ? account : App::DefaultAccount();
    d.text = d.signature();
    return d;
}

Letter Letter::FromLink(const std::string &link) noexcept
{
    Letter d { New("") };
    std::string rest { StartsWithNoCase(link, "mailto:") ? link.substr(7) : link };
    const size_t question { std::min(rest.find('?'), rest.size()) };
    d.mail.to = ParseAddresses(DecodeFile(rest.substr(0, question)));

    for (const std::string &field : Split(question < rest.size() ? std::string_view(rest).substr(question + 1) : std::string_view(), '&'))
    {
        const size_t equal { field.find('=') };

        if (equal == std::string::npos)
            continue;

        // Only the ones that can't do any harm (never files)
        const std::string name { Lower(field.substr(0, equal)) }, value { DecodeFile(field.substr(equal + 1)) };
        const auto add { [&value](std::vector<Address> &list){
            for (Address &a : ParseAddresses(value))
                list.push_back(std::move(a));
        } };

        if (name == "to")
            add(d.mail.to);
        else if (name == "cc")
            add(d.mail.cc);
        else if (name == "bcc")
            add(d.mail.bcc);
        else if (name == "subject")
            d.mail.subject = value;
        else if (name == "body")
        {
            std::string body { value };
            std::erase(body, '\r');

            // Before the signature
            Rich text { Rich::FromText(body) };
            d.text.lines.erase(d.text.lines.begin());
            text.add(std::move(d.text));
            d.text = std::move(text);
        }
        else if (name == "in-reply-to" && !value.empty())
        {
            const std::string id { value.starts_with('<') ? value.substr(1, value.find('>') - 1) : value };
            d.mail.references = { id };
        }
    }

    return d;
}

static std::string List(const std::vector<Address> &list) noexcept
{
    std::string out;

    for (const Address &a : list)
        out += (out.empty() ? "" : ", ") + a.text();

    return out;
}

Letter Letter::Answering(const Message &m, const Mail &mail, Answer answer, const std::string &selected) noexcept
{
    Letter d;
    d.account = m.account;
    d.answers = m.ref;
    d.answerFlag = answer == Answer::Forward ? Flag::Forwarded : Flag::Answered;
    d.mail.subject = Prefixed(answer == Answer::Forward ? "Fwd: " : "Re: ", mail.subject);

    if (answer != Answer::Forward)
    {
        d.mail.references = mail.references;

        if (!mail.id.empty())
            d.mail.references.push_back(mail.id);

        const std::string own { Lower(App::Sender(m.account).email) };
        const bool mine { Lower(mail.from.email) == own };
        d.mail.to = mine ? mail.to : !mail.replyTo.empty() ? mail.replyTo : std::vector<Address> { mail.from };

        if (answer == Answer::ReplyAll)
        {
            const auto add { [&](std::vector<Address> &list, const Address &a){
                const std::string email { Lower(a.email) };
                const auto has { [&email](const std::vector<Address> &l){
                    return std::any_of(l.begin(), l.end(), [&email](const Address &x){ return Lower(x.email) == email; }); } };

                if (email != own && !has(d.mail.to) && !has(d.mail.cc))
                    list.push_back(a);
            } };

            if (!mine)
                for (const Address &a : mail.to)
                    add(d.mail.to, a);

            for (const Address &a : mail.cc)
                add(d.mail.cc, a);
        }
    }

    // With its styles, as far as they can be edited. Forwarded with HTML: as it is, below
    const bool rich { selected.empty() && mail.rich };

    if (answer == Answer::Forward && rich)
        d.forwarded = std::make_shared<const Mail>(mail);

    Rich quoted { d.forwarded ? Rich() : rich ? Rich::FromHtml(mail.html) : Rich::FromText(Trim(selected.empty() ? mail.text : selected)) };

    // Too long to be written over: only its start
    if (quoted.lines.size() > MaxQuoted)
    {
        quoted.lines.resize(MaxQuoted);
        quoted.lines.emplace_back().add("[…]");
    }

    d.text = d.signature();
    std::string about;

    if (answer == Answer::Forward)
    {
        d.below = "Begin forwarded message:";
        about = "\n\n" + d.below + "\n\nFrom: " + mail.from.text() + "\nSubject: " + mail.subject + "\nDate: " + LongDate(mail.date) + "\nTo: " + List(mail.to);

        if (!mail.cc.empty())
            about += "\nCc: " + List(mail.cc);

        about += "\n";
    }
    else
    {
        d.below = "On " + LongDate(mail.date) + ", " + mail.from.text() + " wrote:";
        about = "\n\n" + d.below + "\n";

        for (Rich::Line &line : quoted.lines)
            line.quote = uint8_t(std::min(line.quote + 1, 8));
    }

    d.text.add(Rich::FromText(about));
    d.text.add(std::move(quoted));

    // The pictures in what's quoted go with it. Forwarded: all the files
    const std::vector<std::string> pictures { d.text.pictures() };

    for (const Attachment &a : mail.attachments)
    {
        const bool shown { a.shown && (std::find(pictures.begin(), pictures.end(), a.id) != pictures.end() ||
                                       (d.forwarded && d.forwarded->html.find("cid:" + a.id) != std::string::npos)) };

        if (!shown && answer != Answer::Forward)
            continue;

        Attachment &copy { d.mail.attachments.emplace_back(a) };
        copy.shown = shown;

        if (!shown)
            copy.id.clear();
    }

    return d;
}

Letter Letter::Saved(const Message &m, const Mail &mail) noexcept
{
    Letter d;
    d.account = m.account;
    d.mail = mail;
    d.saved = m.ref;

    // Written in another app: it ends with a line break
    d.text = mail.rich ? Rich::FromHtml(mail.html) : Rich::FromText(std::string_view(mail.text).substr(0, mail.text.size() - mail.text.ends_with('\n')));

    // What it forwards (see Letter::forwarded): split again
    if (std::string written, html; mail.rich && SplitForwarded(mail.html, written, html))
    {
        d.text = Rich::FromHtml(written);
        auto forwarded { std::make_shared<Mail>(mail) };
        forwarded->html = std::move(html);
        d.forwarded = std::move(forwarded);
    }

    // Which ones were added isn't known: not the ones in what it answers to
    std::vector<std::string> quoted;

    for (const Rich::Line &line : d.text.lines)
        for (const Rich::Run &run : line.runs)
            if (line.quote > 0 && !run.style.picture.empty())
                quoted.push_back(run.style.picture);

    for (Attachment &a : d.mail.attachments)
    {
        if (!a.shown)
            a.id.clear();

        if (std::find(quoted.begin(), quoted.end(), a.id) == quoted.end())
            Number(a);
    }

    return d;
}

/* ----------------------------------------- Suggestions ----------------------------------------- */

class ComposeWindow::Suggestion final : public AKRoundSolidColor
{
public:
    Suggestion(const Address &a, AKNode *parent) noexcept : AKRoundSolidColor(0, CZBorderRadius::Make(5), parent), person(a)
    {
        layout().setFlexDirection(YGFlexDirectionRow);
        layout().setAlignItems(YGAlignCenter);
        layout().setHeight(26.f);
        layout().setPadding(YGEdgeHorizontal, 8.f);
        layout().setGap(YGGutterColumn, 8.f);

        for (AKText *t : { &name, &email })
        {
            t->setPassive();
            t->setFontSize(13.f);
            t->setTruncates(true);
            t->layout().setFlexShrink(1.f);
        }

        name.setText(a.shown());
        email.setText(a.name.empty() ? "" : a.email);
    }

    void setSelected(bool selected) noexcept
    {
        setBackgroundColor(selected ? AKTheme::ControlAccent : CZAdaptiveColor(SK_ColorTRANSPARENT));
        name.setTextColor(selected ? AKTheme::White : AKTheme::Label);
        email.setTextColor(selected ? AKTheme::White : AKTheme::SecondaryLabel);
    }

    std::function<void()> onChosen, onHovered;
    Address person;
    AKText name { "", this }, email { "", this };

protected:
    void pointerButtonEvent(const CZPointerButtonEvent &e) override
    {
        if (e.pressed && e.button == BTN_LEFT)
            onChosen();
    }

    void pointerMoveEvent(const CZPointerMoveEvent &) override { onHovered(); }
};

/* -------------------------------------------- Window -------------------------------------------- */

ComposeWindow::Field::Field(const std::string &text, AKNode *parent) noexcept : row(YGFlexDirectionRow, false, parent)
{
    row.layout().setAlignItems(YGAlignCenter);
    row.layout().setHeight(32.f);
    row.layout().setFlexShrink(0.f);
    row.layout().setGap(YGGutterColumn, 4.f);
    title.setText(text);
    title.setFontSize(13.f);
    title.setTextColor(AKTheme::SecondaryLabel);
    title.layout().setFlexShrink(0.f);
    input.setPlain(true);
    input.layout().setFlex(1.f);
    line.setColor(AKTheme::Separator);
    line.layout().setPositionType(YGPositionTypeAbsolute);
    line.layout().setPosition(YGEdgeHorizontal, 0.f);
    line.layout().setPosition(YGEdgeBottom, 0.f);
    line.layout().setHeight(1.f);
}

ComposeWindow::ComposeWindow(Letter draft) noexcept : m_draft(std::move(draft)), m_quality(App::Data().settings.pictures)
{
    // The first one: others are in what it answers to or forwards
    m_signs = m_draft.saved.box.empty();

    for (const Rich::Line &line : m_draft.text.lines)
        for (const Rich::Run &run : line.runs)
            if (m_signature.empty() && line.quote == 0 && Pictures::IsSignature(run.style.picture) &&
                (!m_signs || std::any_of(m_draft.mail.attachments.begin(), m_draft.mail.attachments.end(), [&run, this](const Attachment &a){
                    return a.id == run.style.picture && a.data == Files(m_draft.account).signaturePicture(); })))
                m_signature = run.style.picture;

    layout().setFlexDirection(YGFlexDirectionColumn);
    layout().setWidth(660.f);
    layout().setHeight(520.f);
    setMinSize(SkISize::Make(560, 340));

    m_main.layout().setFlex(1.f);
    m_main.layout().setWidthPercent(100.f);
    m_main.layout().setFlexDirection(YGFlexDirectionColumn);
    m_main.setColor(AKTheme::WindowBackground);

    m_bar.layout().setHeight(44.f);
    m_bar.layout().setFlexShrink(0.f);
    m_bar.layout().setAlignItems(YGAlignCenter);
    m_bar.layout().setPadding(YGEdgeHorizontal, 12.f);
    m_bar.layout().setGap(YGGutterColumn, 12.f);
    m_bar.userCaps.add(UCWindowMove);
    m_space.layout().setFlex(1.f);
    m_space.layout().setFlexShrink(1.f);
    m_space.userCaps.add(UCWindowMove);
    m_title.setPassive();
    m_title.setFontSize(13.f);
    m_title.setFontStyle({ SkFontStyle::kSemiBold_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant });
    m_title.setTruncates(true);
    m_title.layout().setFlexShrink(1.f);
    m_send.onClick.subscribe(this, [this](const CZPointerButtonEvent &){ later([this]{ send(); }); });
    App::SetHelpTag(&m_send, "send");
    App::SetHelpTag(&m_attach, "attach");
    App::SetHelpTag(&m_formatButton, "format-bar");
    App::SetHelpTag(&m_more, "bcc");
    m_attach.onClick.subscribe(this, [this](const CZPointerButtonEvent &){ later([this]{ chooseFiles(); }); });

    m_formatButton.onClick.subscribe(this, [](const CZPointerButtonEvent &){
        App::EditSettings([](Settings &s){ s.formatBar = !s.formatBar; });
    });
    App::OnChanged().subscribe(this, [this]{ setFormatBarShown(App::Data().settings.formatBar); });
    setFormatBarShown(App::Data().settings.formatBar);

    m_fields.layout().setPadding(YGEdgeHorizontal, 16.f);
    m_fields.layout().setFlexShrink(0.f);

    for (Field *f : { &m_to, &m_cc, &m_bcc })
    {
        f->input.editor.onTextChanged.subscribe(this, [this, f]{
            if (!m_choosing)
                later([this, f]{ suggest(*f); });
            m_send.setEnabled(!(m_to.input.text() + m_cc.input.text() + m_bcc.input.text()).empty());
        });
        f->input.editor.addFocusArea(&m_suggestions); // Else a click in one closes them before it's chosen
        f->input.editor.onEditingFinished.subscribe(this, [this]{ later([this]{ hideSuggestions(); }); });
    }

    m_subject.input.editor.onTextChanged.subscribe(this, [this]{ updateTitle(); });

    const Mail &mail { m_draft.mail };
    const auto fill { [](Field &f, const std::vector<Address> &list){ f.input.setText(list.empty() ? "" : List(list)); } };
    fill(m_to, mail.to);
    fill(m_cc, mail.cc);
    fill(m_bcc, mail.bcc);
    m_subject.input.setText(mail.subject);
    m_bcc.row.setVisible(!mail.bcc.empty());
    m_more.setVisible(mail.bcc.empty());
    m_more.onClick.subscribe(this, [this](const CZPointerButtonEvent &){
        later([this]{
            m_bcc.row.setVisible(true);
            m_more.setVisible(false);
            m_bcc.input.focus();
        });
    });

    /* From, when there's where to choose */

    std::vector<std::string> names;
    size_t from { 0 };

    for (const Store::Account &a : App::Data().accounts)
    {
        if (a.id == m_draft.account)
            from = names.size();

        m_accounts.push_back(a.id);
        names.push_back(App::Sender(a.id).text());
    }

    m_fromRow.layout().setHeight(34.f);
    m_fromRow.layout().setAlignItems(YGAlignCenter);
    m_fromRow.layout().setGap(YGGutterColumn, 8.f);
    m_fromRow.setVisible(names.size() > 1);
    m_fromTitle.setFontSize(13.f);
    m_fromTitle.setTextColor(AKTheme::SecondaryLabel);
    m_from.setItems(names, from);
    m_from.onSelected.subscribe(this, [this](size_t i){
        // What's saved is in the other one's Drafts
        if (i < m_accounts.size() && m_accounts[i] != m_draft.account)
        {
            if (!m_draft.saved.box.empty())
            {
                Change c;
                c.kind = Change::Kind::Erase;
                c.messages = { m_draft.saved };
                App::Do(m_draft.account, std::move(c));
                m_draft.saved = {};
                m_savedState.clear();
            }

            m_draft.account = m_accounts[i];
            m_draft.answers = {};
            later([this]{ updateSignature(); });
        }
    });
    m_fromLine.setColor(AKTheme::Separator);
    m_fromLine.layout().setPositionType(YGPositionTypeAbsolute);
    m_fromLine.layout().setPosition(YGEdgeHorizontal, 0.f);
    m_fromLine.layout().setPosition(YGEdgeBottom, 0.f);
    m_fromLine.layout().setHeight(1.f);

    /* The pictures, when there are */

    m_picturesRow.layout().setHeight(34.f);
    m_picturesRow.layout().setAlignItems(YGAlignCenter);
    m_picturesRow.layout().setGap(YGGutterColumn, 8.f);
    m_picturesRow.setVisible(false);
    m_picturesTitle.setFontSize(13.f);
    m_picturesTitle.setTextColor(AKTheme::SecondaryLabel);
    m_picturesSize.setFontSize(13.f);
    m_picturesSize.setTextColor(AKTheme::SecondaryLabel);
    m_pictures.setSelectedIndex(size_t(m_quality));
    m_pictures.onSelected.subscribe(this, [this](size_t i){
        later([this, i]{
            m_quality = PictureQuality(i);
            m_compressed.clear();
            m_pending.clear();
            App::EditSettings([i](Settings &s){ s.pictures = PictureQuality(i); });
            updatePictures();
        });
    });
    m_picturesLine.setColor(AKTheme::Separator);
    m_picturesLine.layout().setPositionType(YGPositionTypeAbsolute);
    m_picturesLine.layout().setPosition(YGEdgeHorizontal, 0.f);
    m_picturesLine.layout().setPosition(YGEdgeBottom, 0.f);
    m_picturesLine.layout().setHeight(1.f);

    m_files.setVisible(false);
    m_files.layout().setFlexWrap(YGWrapWrap);
    m_files.layout().setGap(YGGutterAll, 8.f);
    m_files.layout().setPadding(YGEdgeHorizontal, 16.f);
    m_files.layout().setPadding(YGEdgeTop, 10.f);
    m_files.layout().setFlexShrink(0.f);

    /* The text */

    m_scroll.setKeyboardScrolling(false); // The arrow keys move the caret
    m_scroll.layout().setFlex(1.f);
    m_scroll.verticalBar().setRailVisible(false);
    m_page.layout().setPadding(YGEdgeHorizontal, 16.f);
    m_page.layout().setPadding(YGEdgeVertical, 12.f);
    m_page.layout().setFlexShrink(0.f);
    m_page.setCursor(CZCursorShape::Text);
    m_scroll.setCursor(CZCursorShape::Text);
    m_text.setFocusArea(&m_scroll);
    m_text.addFocusArea(&m_format);
    m_text.addFocusArea(&m_bar);
    m_text.load(m_draft.text, mail.attachments);
    m_text.setCaret(0);

    if (m_draft.forwarded)
    {
        // Pictures of the web as the viewer would (it's sent with them anyway)
        m_forwarded = std::make_unique<BodyView>(&m_page);
        m_forwarded->layout().setMargin(YGEdgeTop, 8.f);
        m_forwarded->setMail(m_draft.forwarded, App::Data().settings.loadRemote);
        m_forwarded->onResized = [this]{ updateForwarded(); };
        m_forwarded->onPressed = [this]{ m_text.setKeyboardFocus(false); };
        m_forwarded->onLink = [](const std::string &url){ App::Open(url); };
        m_scroll.onOffsetChanged.subscribe(this, [this]{ updateForwarded(); });
    }
    m_text.onPicture = [this](const std::string &type, const std::string &data){
        Attachment a;
        a.type = type;
        a.name = "Pasted Image." + (type == "image/jpeg" ? std::string("jpg") : type.substr(6));
        a.data = data;
        later([this, a = std::move(a)]() mutable { attach(std::move(a)); updateFiles(); });
    };
    m_format.update();
    m_text.onSelectionChanged.subscribe(this, [this]{ later([this]{ showCaret(); m_format.update(); }); });
    m_text.onTextChanged.subscribe(this, [this]{
        m_followCaret = true;
        later([this]{ showCaret(); updatePictures(); }); // Some may have been deleted
    });

    // A picture makes it much longer: it can't be scrolled there until it's laid out
    m_scroll.onContentBoundsChanged.subscribe(this, [this]{
        if (std::exchange(m_followCaret, false))
            later([this]{ showCaret(); });
    });

    m_suggestions.layout().setPositionType(YGPositionTypeAbsolute);
    m_suggestions.layout().setFlexDirection(YGFlexDirectionColumn);
    m_suggestions.layout().setPadding(YGEdgeAll, 5.f);
    m_suggestions.layout().setWidth(380.f);
    m_suggestions.setVisible(false);

    onBeforeClose.subscribe(this, [this](const CZCloseEvent &e){
        e.ignore();
        later([this]{ finish(); });
    });

    /* Files dropped on it */

    const auto over { [this](MDNDOffer &offer, const SkPoint &pos){
        const bool files { offer.hasMimeType("text/uri-list") };
        offer.accept(files ? "text/uri-list" : "");

        if (!files)
            return;

        offer.setActions(MDNDOffer::Copy, MDNDOffer::Copy);
        showDrop(pos);
    } };
    onDNDEnter.subscribe(this, [over](MDNDOffer &offer, const SkPoint &pos){ over(offer, pos); });
    onDNDMotion.subscribe(this, [over](MDNDOffer &offer, const SkPoint &pos){ over(offer, pos); });
    onDNDLeave.subscribe(this, [this](MDNDOffer &){ hideDrop(); });
    onDNDDrop.subscribe(this, [this](MDNDOffer &offer, const SkPoint &pos){ dropped(offer, pos); });

    for (AKNode *n : { (AKNode*)&m_dropArea, (AKNode*)&m_dropCaret })
    {
        n->setPassive();
        n->setVisible(false);
        n->layout().setPositionType(YGPositionTypeAbsolute);
    }

    m_dropCaret.setColor(AKTheme::ControlAccent);
    m_dropCaret.layout().setWidth(2.f);
    m_dropArea.setStrokeWidth(3);
    m_dropArea.setStrokeColor(AKTheme::ControlAccent);

    updateFiles();
    updateTitle();
    m_send.setEnabled(!(m_to.input.text() + m_cc.input.text() + m_bcc.input.text()).empty());
    m_savedState = state();

    // Where to write first
    if (m_to.input.text().empty())
        m_to.input.focus();
    else if (mail.subject.empty())
        m_subject.input.focus();
    else
        m_text.setKeyboardFocus(true);
}

ComposeWindow::~ComposeWindow() noexcept
{
    m_people.clear();
}

void ComposeWindow::updateTitle() noexcept
{
    const std::string title { Trim(m_subject.input.text()) };
    setTitle(title.empty() ? "New Message" : title);
    m_title.setText(title.empty() ? "New Message" : title);
}

void ComposeWindow::updateFiles() noexcept
{
    m_chips.clear();
    auto &files { m_draft.mail.attachments };

    bool any { false };

    for (size_t i = 0; i < files.size(); i++)
    {
        // In the text
        if (files[i].shown)
            continue;

        any = true;
        auto &chip { m_chips.emplace_back(std::make_unique<FileChip>(files[i].name, files[i].data.size(), &m_files)) };
        if (files[i].type.starts_with("image/"))
            chip->setPicture(files[i].data);

        chip->setRemovable([this, i]{
            later([this, i]{
                if (i < m_draft.mail.attachments.size())
                    m_draft.mail.attachments.erase(m_draft.mail.attachments.begin() + long(i));
                updateFiles();
            });
        });
        chip->onOpen = [this, i]{
            if (i < m_draft.mail.attachments.size())
                App::OpenFile(m_draft.mail.attachments[i]);
        };
    }

    m_files.setVisible(any);
    updatePictures();
}

/* ------------------------------------------ Pictures ------------------------------------------ */

size_t ComposeWindow::findPicture(const std::string &id) const noexcept
{
    const AKRichText text { m_text.richText() };
    size_t at { 0 };

    for (const AKRichText::Run &run : text.runs)
    {
        if (run.style.picture && run.style.picture->id == id)
            return at;

        at += run.length;
    }

    return std::string::npos;
}

void ComposeWindow::updateSignature() noexcept
{
    static constexpr size_t npos { std::string::npos };
    Attachment picture { Pictures::Signature(m_draft.account) };
    const size_t was { m_signature.empty() ? npos : findPicture(m_signature) };

    // Deleted by the user, or a draft that may have had none on purpose
    if (was == npos && (!m_signature.empty() || !m_signs))
        return;

    if (was == npos && picture.data.empty())
        return;

    const bool untouched { !edited() };
    const size_t caret { m_text.caret() }, size { m_text.text().size() };
    size_t at { was };

    if (was != npos)
    {
        // With its line, if there isn't another one
        const size_t length { std::string_view(AKRichText::Object).size() };
        const bool line { picture.data.empty() && was > 0 && m_text.text()[was - 1] == '\n' };
        at = was - line;
        m_text.setSelection(at, was + length);
    }
    else
    {
        // After the signature (or what's written), before the message it answers to
        const std::string &text { m_text.text() };
        at = m_draft.below.empty() ? npos : text.find(m_draft.below);
        at = at == npos ? text.size() : at;

        for (int i = 0; i < 3 && at < text.size() && at > 0 && text[at - 1] == '\n'; i++)
            at--;

        m_text.setCaret(at);
        m_text.insert(App::Data().settings.signature.empty() ? std::string("\n\n") : std::string("\n"));
    }

    if (picture.data.empty())
        m_text.insert(std::string());
    else
        m_text.insert(picture, Pictures::SignatureSize(picture.data).width());

    m_signature = picture.id;

    if (!picture.data.empty())
        m_draft.mail.attachments.push_back(std::move(picture));

    // Where it was
    m_text.setCaret(caret <= at ? caret : size_t(std::max<int64_t>(int64_t(at), int64_t(caret) + int64_t(m_text.text().size()) - int64_t(size))));

    if (untouched)
        m_savedState = state();
}

void ComposeWindow::updatePictures() noexcept
{
    const auto &files { m_draft.mail.attachments };

    if (std::none_of(files.begin(), files.end(), [](const Attachment &a){ return a.added; }))
        return m_picturesRow.setVisible(false);

    // Called while typing: without copying the files
    const std::vector<std::string> shown { m_text.written().pictures() };
    bool any { false };
    uint64_t total { 0 };

    for (const Attachment &a : files)
    {
        if (a.shown && std::find(shown.begin(), shown.end(), a.id) == shown.end())
            continue;

        const auto it { m_compressed.find(a.added) };
        total += a.added && it != m_compressed.end() && !it->second.empty() ? it->second.size() : a.data.size();

        if (!a.added)
            continue;

        any = true;

        if (m_quality == PictureQuality::Original || m_compressed.contains(a.added) || !m_pending.insert(a.added).second)
            continue;

        Loader::Run("picture " + std::to_string(a.added) + " " + std::to_string(int(m_quality)),
            [data { std::make_shared<const std::string>(a.data) }, quality { m_quality }]{ return Pictures::Compress(*data, quality); },
            [self { CZWeak<ComposeWindow>(this) }, number { a.added }, quality { m_quality }](const std::string &data){
                // Another one was chosen meanwhile
                if (!self || self->m_quality != quality)
                    return;

                self->m_pending.erase(number);
                self->m_compressed[number] = data;
                self->later([w = self.get()]{
                    w->updatePictures();

                    if (!w->compressing() && std::exchange(w->m_sendWhenReady, false))
                        w->send();
                });
            });
    }

    m_picturesRow.setVisible(any);
    m_picturesSize.setText(compressing() ? "Compressing…" : "Attachments: " + SizeText(total));
}

bool ComposeWindow::compressing() const noexcept
{
    const auto &files { m_draft.mail.attachments };
    return std::any_of(files.begin(), files.end(), [this](const Attachment &a){ return a.added && m_pending.contains(a.added); });
}

void ComposeWindow::compress(Mail &mail) const noexcept
{
    for (Attachment &a : mail.attachments)
        if (const auto it { m_compressed.find(a.added) }; a.added && it != m_compressed.end() && !it->second.empty())
            Pictures::Replace(a, it->second);
}

void ComposeWindow::format(const std::string &what) noexcept
{
    FormatBar::Format(m_text, what);
}

void ComposeWindow::setFormatBarShown(bool shown) noexcept
{
    m_format.setVisible(shown);
    m_formatButton.setChecked(shown);
}

/// Pictures go in the text, where the caret is.
void ComposeWindow::attach(Attachment file) noexcept
{
    if (file.type.starts_with("image/") && !Paint::PictureSize(file.data).isEmpty())
    {
        file.id = Mail::NewId(App::Sender(m_draft.account).email);
        file.shown = m_text.insert(file);
        m_text.setKeyboardFocus(true);

        if (!file.shown)
            file.id.clear();
    }

    Number(file);
    m_draft.mail.attachments.push_back(std::move(file));
}

void ComposeWindow::attach(const std::vector<fs::path> &paths) noexcept
{
    std::string failed;
    uint64_t total { 0 }, pictures { 0 }; // These are measured once compressed, when it's sent
    std::error_code ec;

    for (const Attachment &a : written().attachments)
        (a.added ? pictures : total) += a.data.size();

    for (const fs::path &path : paths)
    {
        const uint64_t size { fs::file_size(path, ec) };

        if (ec || !fs::is_regular_file(path, ec))
        {
            failed = "“" + path.filename().string() + "” couldn’t be attached.";
            continue;
        }

        const std::string type { TypeOf(path.filename().string()) };
        const bool picture { type.starts_with("image/") && type != "image/gif" && type != "image/svg+xml" };

        // Before reading it
        if (picture ? pictures + size > MaxPictures : total + size > MaxFiles)
        {
            failed = "“" + path.filename().string() + "” is too large: messages can have up to " + SizeText(MaxFiles) + " of files.";
            continue;
        }

        Attachment a;
        a.name = path.filename().string();
        a.type = type;
        a.data = ReadFile(path);

        if (a.data.size() != size)
        {
            failed = "“" + a.name + "” couldn’t be read.";
            continue;
        }

        (picture ? pictures : total) += size;
        attach(std::move(a));
    }

    updateFiles();

    if (!failed.empty())
        tell(failed, "");
}

void ComposeWindow::chooseFiles() noexcept
{
    MFileChooser::Options options;
    options.title = "Attach Files";
    options.acceptLabel = "Choose File";
    options.multiple = true;
    m_chooser.open(this, options, [this](const std::vector<fs::path> &files, size_t){
        if (!files.empty())
            attach(files);
    });
}

size_t ComposeWindow::textAt(const SkPoint &pos) const noexcept
{
    if (!SkRect::Make(m_scroll.worldRect()).contains(pos.x(), pos.y()))
        return std::string::npos;

    const SkIRect text { m_text.worldRect() };
    return m_text.positionAt(SkPoint::Make(pos.x() - float(text.x()), pos.y() - float(text.y())));
}

void ComposeWindow::showDrop(const SkPoint &pos) noexcept
{
    const SkIRect area { m_scroll.worldRect() }, text { m_text.worldRect() }, page { m_page.worldRect() };
    m_dropArea.layout().setPosition(YGEdgeLeft, float(area.x() - worldRect().x()) + 4.f);
    m_dropArea.layout().setPosition(YGEdgeTop, float(area.y() - worldRect().y()) + 4.f);
    m_dropArea.layout().setWidth(float(area.width()) - 8.f);
    m_dropArea.layout().setHeight(float(area.height()) - 8.f);
    m_dropArea.setVisible(true);

    // Where the pictures would go. Out of the text: where the caret is
    const size_t at { textAt(pos) };
    m_dropCaret.setVisible(at != std::string::npos);

    if (at == std::string::npos)
        return;

    const SkRect caret { m_text.caretRect(at) };
    m_dropCaret.layout().setPosition(YGEdgeLeft, float(text.x() - page.x()) + std::round(caret.left()));
    m_dropCaret.layout().setPosition(YGEdgeTop, float(text.y() - page.y()) + std::round(caret.top()));
    m_dropCaret.layout().setHeight(caret.height());
}

void ComposeWindow::hideDrop() noexcept
{
    m_dropArea.setVisible(false);
    m_dropCaret.setVisible(false);
}

void ComposeWindow::dropped(MDNDOffer &offer, const SkPoint &pos) noexcept
{
    hideDrop();

    const int fd { offer.hasMimeType("text/uri-list") ? offer.receive("text/uri-list") : -1 };

    if (fd < 0)
        return;

    if (const size_t at { textAt(pos) }; at != std::string::npos)
    {
        m_text.setKeyboardFocus(true);
        m_text.setCaret(at);
    }

    fcntl(fd, F_SETFL, O_NONBLOCK);
    m_dropText.clear();
    m_drop = CZEventSource::Make(fd, EPOLLIN, CZOwn::Own, [this](int fd, UInt32, CZEventSource*){
        char buffer[4096];
        ssize_t n;

        while ((n = read(fd, buffer, sizeof(buffer))) > 0)
            m_dropText.append(buffer, size_t(n));

        if (n < 0 && errno == EAGAIN)
            return;

        // It may be told several times that it ended, until it's closed: the files only the first one
        later([this, text { std::exchange(m_dropText, {}) }]{
            m_drop.reset();
            std::vector<fs::path> paths;

            for (const std::string &line : Split(text, '\n'))
                if (const std::string path { MFileChooser::UriToPath(Trim(line)) }; !path.empty())
                    paths.emplace_back(path);

            if (!paths.empty())
                attach(paths);
        });
    });
    offer.finish();
}

/* ------------------------------------------- Writing ------------------------------------------- */

void ComposeWindow::updateWidth() noexcept
{
    const float width { float(worldRect().width()) };
    m_page.layout().setWidth(width);
    m_text.setWrapWidth(std::max(100.f, width - 32.f));

    if (m_forwarded)
    {
        m_forwarded->setWidth(std::max(100.f, width - 32.f));
        updateForwarded();
    }
}

void ComposeWindow::updateForwarded() noexcept
{
    if (!m_forwarded)
        return;

    const float top { -float(m_scroll.offsetY()) - float(m_forwarded->worldRect().top() - m_page.worldRect().top()) };
    m_forwarded->showRange(top, top + float(m_scroll.worldRect().height()));
}

void ComposeWindow::layoutEvent(const CZLayoutEvent &e)
{
    BaseWindow::layoutEvent(e);
    updateWidth();
    hideSuggestions();
}

void ComposeWindow::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    BaseWindow::pointerButtonEvent(e);

    if (e.pressed && e.button == BTN_RIGHT && scene().pointerFocus() == &m_text)
        return showMenu(e, [this](MMenu &menu){
            const bool some { m_text.hasSelection() };
            const auto event { []() -> const CZInputEvent& { return AKApp::Get()->latestInput(); } };

            // The press in the menu took the keyboard from it
            const auto back { [this]{ later([this]{ m_text.setKeyboardFocus(true); }); } };
            menu.addAction("Cut", [this, event, back]{ m_text.cut(event()); back(); }, some).setShortcut("Ctrl+X");
            menu.addAction("Copy", [this, event, back]{ m_text.copy(event()); back(); }, some).setShortcut("Ctrl+C");
            menu.addAction("Paste", [this, back]{ m_text.paste(); back(); }).setShortcut("Ctrl+V");
            menu.addAction("Paste and Match Style", [this, back]{ m_text.paste(true); back(); }).setShortcut("Ctrl+Shift+V");
            menu.addDivider();
            menu.addAction("Select All", [this, back]{ m_text.selectAll(); back(); }).setShortcut("Ctrl+A");
        });

    const SkPoint pos { AKApp::Get()->pointer().pos() };
    const AKNode *at { scene().pointerFocus() };

    // Below the text: at its end
    if (e.pressed && e.button == BTN_LEFT && at && at != &m_text && (at == &m_page || at == m_page.parent() || at == &m_scroll))
        later([this, below { pos.y() > float(m_text.worldRect().bottom()) }]{
            const bool was { m_text.editing() };
            m_text.setKeyboardFocus(true);

            if (below || !was)
                m_text.setCaret(below ? m_text.text().size() : m_text.caret());
        });
}

void ComposeWindow::colorSchemeEvent(const CZColorSchemeEvent &e)
{
    BaseWindow::colorSchemeEvent(e);
    hideSuggestions();
}

void ComposeWindow::showCaret() noexcept
{
    if (!m_text.editing())
        return;

    const SkRect caret { m_text.caretRect(m_text.caret()) };
    const float y { float(m_text.worldRect().top() - m_page.worldRect().top()) };
    m_scroll.reveal(SkRect::MakeXYWH(-m_scroll.offsetX(), y + caret.top(), 1.f, caret.height()), 0.f, 12.f);
}

/// The address being typed: where it starts.
static size_t LastStart(const std::string &text) noexcept
{
    bool quoted { false };
    size_t start { 0 };

    for (size_t i = 0; i < text.size(); i++)
        if (text[i] == '"')
            quoted = !quoted;
        else if ((text[i] == ',' || text[i] == ';') && !quoted)
            start = i + 1;

    return start;
}

void ComposeWindow::suggest(Field &field) noexcept
{
    hideSuggestions();

    if (!field.input.editor.editing())
        return;

    const std::string text { field.input.text() }, typed { Trim(std::string_view(text).substr(LastStart(text))) };

    if (typed.empty() || typed.find('>') != std::string::npos)
        return;

    auto people { App::Data().people(typed, 6) };

    // It's written already
    if (people.empty() || (people.size() == 1 && Lower(people.front().email) == Lower(typed)))
        return;

    m_suggesting = &field;
    m_suggested = 0;

    for (size_t i = 0; i < people.size(); i++)
    {
        auto &s { m_people.emplace_back(std::make_unique<Suggestion>(people[i], &m_suggestions)) };
        s->onChosen = [this, i]{ later([this, i]{ choose(i); }); };
        s->onHovered = [this, i]{
            m_suggested = i;
            for (size_t j = 0; j < m_people.size(); j++)
                m_people[j]->setSelected(j == i);
        };
        s->setSelected(i == 0);
    }

    m_suggestions.setBackgroundColor(CZAdaptiveColor(0xFFF6F6F6, 0xFF2C2C2E));
    m_suggestions.setStrokeWidth(1);
    m_suggestions.setStrokeColor(AKTheme::Separator);
    m_suggestions.layout().setPosition(YGEdgeLeft, float(field.input.worldRect().x() - worldRect().x()) - 4.f);
    m_suggestions.layout().setPosition(YGEdgeTop, float(field.row.worldRect().bottom() - worldRect().y()) + 2.f);
    m_suggestions.setVisible(true);
}

void ComposeWindow::hideSuggestions() noexcept
{
    m_suggesting = nullptr;
    m_suggestions.setVisible(false);
    m_people.clear();
}

void ComposeWindow::choose(size_t index) noexcept
{
    if (!m_suggesting || index >= m_people.size())
        return;

    Field &field { *m_suggesting };
    const std::string text { field.input.text() };
    const std::string before { text.substr(0, LastStart(text)) };
    const std::string now { before + (before.empty() ? "" : " ") + m_people[index]->person.text() + ", " };
    hideSuggestions();
    m_choosing = true;
    field.input.setText(now);
    field.input.focus();
    field.input.editor.setCaret(now.size());
    m_choosing = false;
}

void ComposeWindow::focusNext(bool back) noexcept
{
    std::vector<AKCoreTextEditor*> all { &m_to.input.editor, &m_cc.input.editor };

    if (m_bcc.row.visible())
        all.push_back(&m_bcc.input.editor);

    all.push_back(&m_subject.input.editor);
    all.push_back(&m_text);
    const auto at { std::find(all.begin(), all.end(), scene().keyboardFocus()) };
    const size_t i { at == all.end() ? 0 : (size_t(at - all.begin()) + (back ? all.size() - 1 : 1)) % all.size() };
    all[i]->setKeyboardFocus(true);

    if (all[i] != &m_text)
        all[i]->selectAll();
}

void ComposeWindow::keyboardKeyEvent(const CZKeyboardKeyEvent &e)
{
    const bool ctrl { CZKeymap::CtrlHeld() }, shift { CZKeymap::ShiftHeld() }, alt { CZKeymap::AltHeld() };

    // Before the field has them
    BaseWindow::keyboardKeyEvent(e);

    if (!e.isPressed)
        return;

    if (m_suggesting && !ctrl)
        switch (e.code)
        {
        case KEY_UP:
        case KEY_DOWN:
            m_suggested = (m_suggested + (e.code == KEY_DOWN ? 1 : m_people.size() - 1)) % m_people.size();
            for (size_t i = 0; i < m_people.size(); i++)
                m_people[i]->setSelected(i == m_suggested);
            return;
        case KEY_ENTER:
        case KEY_KPENTER:
        case KEY_TAB:
            return later([this, i { m_suggested }]{ choose(i); });
        case KEY_ESC:
            return later([this]{ hideSuggestions(); });
        }

    // In a list, its level
    if (e.code == KEY_TAB && !ctrl && !alt && m_text.editing() && m_text.currentLineStyle().list != AKLineStyle::List::None)
        return format(shift ? "outdent" : "indent");

    if (e.code == KEY_TAB && !ctrl && !alt)
        return later([this, back { shift }]{ focusNext(back); });

    if (!ctrl)
        return;

    if (e.code == KEY_W)
        later([this]{ finish(); });
    else if (e.code == KEY_S)
        later([this]{ save(); });
    else if ((e.code == KEY_D && shift) || e.code == KEY_ENTER)
        later([this]{ send(); });
    else if (e.code == KEY_A && shift)
        later([this]{ chooseFiles(); });
    else if (e.code == KEY_M)
        setMinimized();
    else if (m_text.editing())
    {
        // Ctrl+B, I and U are the editor's
        if (e.code == KEY_RIGHTBRACE)
            format("indent");
        else if (e.code == KEY_LEFTBRACE)
            format("outdent");
        else if (e.code == KEY_EQUAL || e.code == KEY_KPPLUS || e.symbol == XKB_KEY_plus)
            format("bigger");
        else if (e.code == KEY_MINUS || e.code == KEY_KPMINUS || e.symbol == XKB_KEY_minus)
            format("smaller");
        else if (e.code == KEY_T && shift)
            format("plain");
    }
}

/* ------------------------------------------ Finishing ------------------------------------------ */

Mail ComposeWindow::written() const noexcept
{
    Mail m;
    m.from = App::Sender(m_draft.account);
    m.to = ParseAddresses(m_to.input.text());
    m.cc = ParseAddresses(m_cc.input.text());
    m.bcc = ParseAddresses(m_bcc.input.text());
    m.subject = Trim(m_subject.input.text());
    m.references = m_draft.mail.references;
    m.id = m_draft.mail.id;

    const Rich text { m_text.written() };
    const std::vector<std::string> pictures { text.pictures() };
    const auto forwards { [this](const Attachment &a){ return m_draft.forwarded && !a.id.empty() && m_draft.forwarded->html.find("cid:" + a.id) != std::string::npos; } };

    // Not the pictures deleted from the text (they come back if it's undone)
    for (const Attachment &a : m_draft.mail.attachments)
        if (!a.shown || std::find(pictures.begin(), pictures.end(), a.id) != pictures.end() || forwards(a))
            m.attachments.push_back(a);

    // Only text if it says it all, as others do
    m.text = text.text();
    m.rich = !text.plain();
    m.html = m.rich ? text.html() : "";

    // What's forwarded, as it came (see Letter::forwarded)
    if (m_draft.forwarded)
    {
        m.html = WithForwarded(text.html(), m_draft.forwarded->html);
        m.text += "\n" + m_draft.forwarded->text;
        m.rich = true;
    }
    m.date = Now();
    return m;
}

std::string ComposeWindow::state() const noexcept
{
    std::string out { m_to.input.text() + '\1' + m_cc.input.text() + '\1' + m_bcc.input.text() + '\1' + m_subject.input.text() + '\1' + m_text.written().html() };

    for (const Attachment &a : m_draft.mail.attachments)
        if (!a.shown)
            out += '\1' + a.name + std::to_string(a.data.size());

    return out;
}

bool ComposeWindow::edited() const noexcept
{
    return !m_closed && state() != m_savedState;
}

static constexpr const char *TooLarge { "This message is too large." };

static std::string TooLargeDetails() noexcept
{
    return "Messages can have up to " + SizeText(MaxFiles) + " of files. Choose a lower image quality, or remove some.";
}

static bool Fits(const Mail &mail) noexcept
{
    uint64_t total { 0 };
    bool added { false };

    for (const Attachment &a : mail.attachments)
    {
        total += a.data.size();
        added |= a.added > 0;
    }

    // The others were checked when they were attached, or came in what's forwarded
    return !added || total <= MaxFiles;
}

bool ComposeWindow::save() noexcept
{
    const Mailbox *drafts { App::Data().mailbox(m_draft.account, Role::Drafts) };

    if (!drafts)
    {
        tell("The draft couldn’t be saved.", "“" + App::AccountName(m_draft.account) + "” has no mailbox for them yet. Try again once it’s been updated.");
        return false;
    }

    // As they are, to be able to choose again. If they don't fit, as small as they need to be
    Mail mail { written() };

    for (int q = std::max(int(m_quality), int(PictureQuality::High)); q <= int(PictureQuality::Low) && !Fits(mail); q++)
    {
        mail = written();

        for (Attachment &a : mail.attachments)
            if (a.added)
                if (const std::string data { Pictures::Compress(a.data, PictureQuality(q)) }; !data.empty())
                    Pictures::Replace(a, data);
    }

    if (!Fits(mail))
    {
        tell(TooLarge, TooLargeDetails());
        return false;
    }

    if (m_draft.mail.id.empty())
        m_draft.mail.id = Mail::NewId(App::Sender(m_draft.account).email);

    Change c;
    c.kind = Change::Kind::Save;
    c.box = drafts->name;
    c.flags = Flag::Seen | Flag::Draft;
    c.answers = m_draft.answers;
    c.answerFlag = m_draft.answerFlag;

    if (!m_draft.saved.box.empty())
        c.messages = { m_draft.saved };

    mail.id = m_draft.mail.id;
    const std::string id { App::Do(m_draft.account, std::move(c), mail.build(true)) };

    if (id.empty())
        return false;

    m_draft.saved = { "@" + id, 1 };
    m_savedState = state();
    return true;
}

void ComposeWindow::finish(std::function<void()> then) noexcept
{
    const auto done { [this, then]{
        close();
        if (then)
            then();
    } };

    if (!edited())
        return done();

    activate();
    ask("Do you want to save this message as a draft?", "It’s kept in Drafts, to finish it later.", { "Cancel", "Don’t Save", "Save" }, [this, done](size_t button){
        if (button == 1 || (button == 2 && save()))
            done();
    });
}

void ComposeWindow::close() noexcept
{
    if (m_closed)
        return;

    m_closed = true;
    setMapped(false);

    if (onClosed)
        onClosed();
}

void ComposeWindow::send() noexcept
{
    hideSuggestions();

    // Once they are
    if (compressing())
    {
        m_sendWhenReady = true;
        return;
    }

    checkThenSend(0);
}

void ComposeWindow::checkThenSend(int step) noexcept
{
    Mail mail { written() };
    compress(mail);

    if (mail.to.empty() && mail.cc.empty() && mail.bcc.empty())
        return tell("Who is it for?", "Write at least an address in To, Cc or Bcc.");

    for (const auto *list : { &mail.to, &mail.cc, &mail.bcc })
        for (const Address &a : *list)
        {
            const size_t at { a.email.rfind('@') };

            if (at == std::string::npos || at == 0 || at + 1 == a.email.size() || a.email.find(' ') != std::string::npos)
                return tell("“" + (a.email.empty() ? a.name : a.email) + "” isn’t an email address.", "Check who the message is for.");
        }

    if (step < 1 && mail.subject.empty())
        return ask("This message has no subject.", "Do you want to send it anyway?", { "Cancel", "Send" }, [this](size_t button){
            if (button == 1)
                checkThenSend(1);
        });

    if (!Fits(mail))
        return tell(TooLarge, TooLargeDetails());

    if (!App::Data().account(m_draft.account))
        return tell("The message can’t be sent.", "Its account isn’t in System Settings anymore.");

    Mail sent { mail };
    sent.id = Mail::NewId(sent.from.email); // The draft's one may be in the server still
    Change c;
    c.kind = Change::Kind::Send;
    c.after = Now() + App::Data().settings.undoSeconds;
    c.answers = m_draft.answers;
    c.answerFlag = m_draft.answerFlag;

    if (!m_draft.saved.box.empty())
        c.messages = { m_draft.saved };

    // With Bcc: the task takes it out before it's sent
    const std::string id { App::Do(m_draft.account, std::move(c), sent.build(true)) };

    if (id.empty())
        return;

    if (onSent)
        onSent(m_draft.account, id);

    close();
}

}

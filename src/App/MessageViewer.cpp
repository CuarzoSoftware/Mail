#include <App/MessageViewer.h>
#include <App/App.h>
#include <App/Paint.h>
#include <CZ/Marco/MApp.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/CZTime.h>
#include <CZ/Core/Events/CZLayoutEvent.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/skia/core/SkPaint.h>
#include <CZ/skia/core/SkRRect.h>
#include <CZ/skia/core/SkShader.h>
#include <CZ/skia/effects/SkGradientShader.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <linux/input-event-codes.h>
#include <algorithm>
#include <cmath>

using namespace CZ;

namespace ML
{

static const SkFontStyle Bold { SkFontStyle::kSemiBold_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant };
static constexpr float PageMargin { 12.f };

/* ------------------------------------------ Initials ------------------------------------------ */

Initials::Initials(float size, AKNode *parent) noexcept : AKCanvas(parent)
{
    layout().setWidth(size);
    layout().setHeight(size);
    layout().setFlexShrink(0.f);
}

void Initials::setPerson(const Address &person) noexcept
{
    // The first letters of the first and last words
    std::string text;
    const auto add { [&text](std::string_view word){
        size_t n { 1 };
        while (n < word.size() && (uint8_t(word[n]) & 0xC0) == 0x80)
            n++;
        std::string letter { word.substr(0, n) };
        if (letter.size() == 1 && letter[0] >= 'a' && letter[0] <= 'z')
            letter[0] -= 32;
        text += letter;
    } };

    std::vector<std::string> words;

    for (const std::string &word : CZStringUtils::Split(person.shown(), ' '))
        if (!word.empty() && (std::isalnum(uint8_t(word[0])) || uint8_t(word[0]) >= 0x80))
            words.push_back(word);

    if (!words.empty())
        add(words.front());

    if (words.size() > 1)
        add(words.back());

    if (text == m_text)
        return;

    m_text = text;
    redraw();
}

void Initials::draw(SkCanvas &c, const SkSize &size)
{
    const float r { size.width() / 2.f };
    const SkPoint ends[] { { 0.f, 0.f }, { 0.f, size.height() } };
    const SkColor colors[] { 0xFFA5ABB9, 0xFF858995 };
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setShader(SkGradientShader::MakeLinear(ends, colors, nullptr, 2, SkTileMode::kClamp));
    c.drawCircle(r, r, r, paint);
    const SkFont font { Paint::Font(size.width() * 0.4f, 600) };
    Paint::DrawText(c, m_text, (size.width() - Paint::TextWidth(m_text, font)) / 2.f, Paint::CenterBaseline(font, 0.f, size.height()), font, SK_ColorWHITE);
}

/* ------------------------------------------ FileChip ------------------------------------------ */

FileChip::FileChip(const std::string &name, uint64_t size, AKNode *parent) noexcept : AKRoundSolidColor(0, CZBorderRadius::Make(7), parent)
{
    layout().setFlexDirection(YGFlexDirectionRow);
    layout().setAlignItems(YGAlignCenter);
    layout().setHeight(42.f);
    layout().setMaxWidth(230.f);
    layout().setFlexShrink(0.f);
    layout().setPadding(YGEdgeHorizontal, 8.f);
    layout().setGap(YGGutterColumn, 7.f);

    const std::string type { TypeOf(name) };
    m_icon.setIconFromName(type.starts_with("image/") ? "image" : type.starts_with("audio/") ? "audiotrack" : type.starts_with("video/") ? "movie" :
        type == "application/pdf" ? "picture_as_pdf" : type.find("zip") != std::string::npos || type.find("compressed") != std::string::npos ? "folder_zip" : "insert_drive_file");
    m_icon.setPassive();
    m_texts.setPassive();
    m_texts.layout().setFlexShrink(1.f);
    m_texts.layout().setGap(YGGutterRow, 1.f);
    m_name.setPassive();
    m_name.setText(name);
    m_name.setFontSize(12.f);
    m_name.setTruncates(true);
    m_name.layout().setMaxWidthPercent(100.f); // Of the chip, not as long as it is
    m_size.setPassive();
    m_size.setText(CZStringUtils::FormatBytes(size));
    m_size.setFontSize(10.f);
    m_size.setTextColor(AKTheme::SecondaryLabel);
    setBackgroundColor(AKTheme::ControlFill);
    m_icon.setColor(AKTheme::SystemBlue);
}

/// A small one, cut to a square.
class Thumbnail final : public AKCanvas
{
public:
    Thumbnail(sk_sp<SkImage> image, AKNode *parent) noexcept : AKCanvas(parent), m_image(std::move(image))
    {
        setPassive();
        layout().setWidth(30.f);
        layout().setHeight(30.f);
        layout().setFlexShrink(0.f);
    }

protected:
    void draw(SkCanvas &c, const SkSize &size) override
    {
        const float side { float(std::min(m_image->width(), m_image->height())) };
        const SkRect from { SkRect::MakeXYWH((float(m_image->width()) - side) / 2.f, (float(m_image->height()) - side) / 2.f, side, side) };
        c.clipRRect(SkRRect::MakeRectXY(SkRect::MakeSize(size), 4.f, 4.f), true);
        c.drawImageRect(m_image, from, SkRect::MakeSize(size), SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear), nullptr, SkCanvas::kFast_SrcRectConstraint);
    }

private:
    sk_sp<SkImage> m_image;
};

void FileChip::setPicture(const std::string &data) noexcept
{
    auto image { Paint::Picture(data, 256) };

    if (!image)
        return;

    m_picture = std::make_unique<Thumbnail>(std::move(image), nullptr);
    m_picture->insertBefore(&m_icon);
    m_icon.setVisible(false);
}

void FileChip::setRemovable(std::function<void()> remove) noexcept
{
    m_remove = std::make_unique<AKIconButton>("close", 18, this);
    App::SetHelpTag(m_remove.get(), "Remove");
    m_remove->onClick.subscribe(this, [remove](const CZPointerButtonEvent &){ remove(); });
}

void FileChip::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    AKRoundSolidColor::pointerButtonEvent(e);

    if (!e.pressed)
        return;

    if (e.button == BTN_RIGHT && onContextMenu)
        return onContextMenu(e);

    if (e.button != BTN_LEFT)
        return;

    if (m_doubleClick.press() && onOpen)
        onOpen();
}

/* ----------------------------------------- MessageCard ----------------------------------------- */

MessageCard::MessageCard(ViewerActions &actions, AKNode *parent) noexcept : AKRoundSolidColor(0, CZBorderRadius::Make(8), parent), m_actions(actions)
{
    layout().setFlexDirection(YGFlexDirectionColumn);
    layout().setFlexShrink(0.f);
    layout().setPadding(YGEdgeHorizontal, Padding);
    layout().setPadding(YGEdgeVertical, 14.f);

    for (AKNode *node : std::initializer_list<AKNode*> { &m_header, &m_line, &m_notice })
        node->insertBefore(&body);

    m_header.layout().setGap(YGGutterColumn, 10.f);
    m_header.layout().setFlexShrink(0.f);
    m_header.setInputRegion(nullptr);
    m_initials.setPassive();
    m_names.layout().setFlex(1.f);
    m_names.layout().setFlexShrink(1.f);
    m_names.layout().setGap(YGGutterRow, 3.f);
    m_fromRow.layout().setGap(YGGutterColumn, 6.f);
    m_fromRow.layout().setAlignItems(YGAlignCenter);
    m_from.setFontSize(13.f);
    m_from.setFontStyle(Bold);
    m_from.setTruncates(true);
    m_from.layout().setFlexShrink(1.f);
    m_email.setFontSize(12.f);
    m_email.setTextColor(AKTheme::SecondaryLabel);
    m_email.setTruncates(true);
    m_email.layout().setFlexShrink(3.f);
    m_subject.setFontSize(12.f);
    m_subject.setWraps(true);
    m_to.setFontSize(12.f);
    m_to.setTextColor(AKTheme::SecondaryLabel);
    m_to.setTruncates(true);

    m_right.layout().setFlexShrink(0.f);
    m_right.layout().setAlignItems(YGAlignFlexEnd);
    m_right.layout().setGap(YGGutterRow, 3.f);
    m_dateRow.layout().setGap(YGGutterColumn, 4.f);
    m_dateRow.layout().setAlignItems(YGAlignCenter);
    m_date.setFontSize(11.f);
    m_date.setTextColor(AKTheme::SecondaryLabel);
    m_place.setFontSize(11.f);
    m_place.setTextColor(AKTheme::TertiaryLabel);
    m_buttons.layout().setGap(YGGutterColumn, 2.f);

    for (const auto &[icon, command] : { std::pair { "delete", "trash" }, { "reply", "reply" }, { "reply_all", "reply-all" }, { "forward", "forward" } })
    {
        auto &b { m_actionButtons.emplace_back(std::make_unique<AKIconButton>(icon, 20, &m_buttons)) };
        App::SetHelpTag(b.get(), command);
        b->onClick.subscribe(this, [this, command = std::string(command)](const CZPointerButtonEvent &){
            if (m_actions.command)
                m_actions.command(command, m_key);
        });
    }

    for (AKNode *node : std::initializer_list<AKNode*> { &m_date, &m_place, &m_flag, &m_clip, &m_subject })
        node->setPassive();

    m_line.layout().setHeight(1.f);
    m_line.layout().setFlexShrink(0.f);
    m_line.layout().setMargin(YGEdgeTop, 10.f);
    m_line.layout().setMargin(YGEdgeBottom, 12.f);
    m_line.setColor(AKTheme::Separator);

    m_notice.layout().setFlexDirection(YGFlexDirectionRow);
    m_notice.layout().setAlignItems(YGAlignCenter);
    m_notice.layout().setGap(YGGutterColumn, 8.f);
    m_notice.layout().setPadding(YGEdgeHorizontal, 10.f);
    m_notice.layout().setPadding(YGEdgeVertical, 7.f);
    m_notice.layout().setMargin(YGEdgeBottom, 12.f);
    m_notice.layout().setFlexShrink(0.f);
    m_notice.setVisible(false);
    m_noticeText.setFontSize(12.f);
    m_noticeText.setWraps(true);
    m_noticeText.layout().setFlex(1.f);
    m_noticeButton.layout().setFlexShrink(0.f);
    m_noticeButton.onClick.subscribe(this, [this](const CZPointerButtonEvent &){
        if (m_noticeCommand == "load-remote")
        {
            if (m_actions.remote)
                m_actions.remote([ref { CZWeak<MessageCard>(this) }]{
                    if (ref)
                        ref->loadRemote();
                });
            else
                loadRemote();
        }
        else if (m_actions.command)
            m_actions.command(m_noticeCommand, m_key);
    });

    body.onLink = [this](const std::string &url){
        if (m_actions.link)
            m_actions.link(url);
    };
    body.onBlocked = [this]{ updateBody(); };
    body.onContextMenu = [this](const std::string &link, const CZPointerButtonEvent &e){
        if (m_actions.text)
            m_actions.text(m_key, link, e);
    };

    m_wait.layout().setGap(YGGutterColumn, 8.f);
    m_wait.layout().setAlignItems(YGAlignCenter);
    m_wait.layout().setPadding(YGEdgeVertical, 8.f);
    m_wait.setVisible(false);
    m_waitText.setFontSize(12.f);
    m_waitText.setTextColor(AKTheme::SecondaryLabel);

    m_more.setVisible(false);
    m_more.layout().setAlignSelf(YGAlignFlexStart);
    m_more.layout().setMargin(YGEdgeTop, 10.f);
    m_more.setBackgroundColor(AKTheme::ControlFill);
    m_more.setHoverBackgroundColor(AKTheme::ControlHoverFill);
    m_more.setPressedBackgroundColor(AKTheme::ControlPressedFill);
    m_more.setContentColor(AKTheme::Link);
    m_more.onClick.subscribe(this, [this](const CZPointerButtonEvent &){
        m_whole = true;
        updateBody();
    });

    m_files.setVisible(false);
    m_files.layout().setFlexWrap(YGWrapWrap);
    m_files.layout().setGap(YGGutterAll, 8.f);
    m_files.layout().setMargin(YGEdgeTop, 14.f);
    m_files.layout().setAlignItems(YGAlignCenter);
    m_files.layout().setFlexShrink(0.f);
    updateColors();
}

void MessageCard::updateColors() noexcept
{
    setBackgroundColor(m_several ? CZAdaptiveColor(0xFFFFFFFF, 0xFF2A2A2C) : SK_ColorTRANSPARENT);
    setStrokeWidth(m_several ? 1 : 0);
    setStrokeColor(AKTheme::Separator);
    m_flag.setColor(AKTheme::SystemOrange);
    m_clip.setColor(AKTheme::SecondaryLabel);
    m_notice.setBackgroundColor(AKTheme::SecondarySystemFill);
    m_noticeIcon.setColor(AKTheme::SecondaryLabel);
}

void MessageCard::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    AKRoundSolidColor::pointerButtonEvent(e);

    if (!e.pressed)
        return;

    const auto over { [pos { AKApp::Get()->pointer().pos() }](const AKNode &node){ return node.visible() && node.worldRect().contains(int(pos.x()), int(pos.y())); } };

    if (over(m_from) || over(m_email))
    {
        if (m_actions.person)
            m_actions.person(m_message.from, e);
    }
    else if (over(m_to) && e.button == BTN_LEFT)
    {
        m_details = !m_details;
        updateHeader();
    }

    if (m_actions.pressed)
        m_actions.pressed();
}

void MessageCard::show(const Message &message, bool several) noexcept
{
    const bool other { message.key() != m_key };
    m_message = message;
    m_key = message.key();

    if (m_several != several)
    {
        m_several = several;
        updateColors();
    }

    if (other)
        m_mail.reset();

    updateHeader();

    if (!m_mail && message.loaded)
    {
        const std::string source { ReadFile(Files(message.account).messagePath(message.ref)) };

        if (!source.empty())
            setMail(std::make_shared<Mail>(Mail::Parse(source)));
    }

    const bool waits { !m_mail };

    if (waits && m_actions.wanted && !m_wait.visible())
        m_actions.wanted(m_key);

    m_wait.setVisible(waits);
    waits ? m_spinner.start() : m_spinner.stop();
    updateBody();
}

void MessageCard::showFile(std::shared_ptr<const Mail> mail) noexcept
{
    m_message.from = mail->from;
    m_message.to = mail->to;
    m_message.cc = mail->cc;
    m_message.subject = mail->subject;
    m_message.date = mail->date;
    updateHeader();
    setMail(std::move(mail));
    updateBody();
}

void MessageCard::setMail(std::shared_ptr<const Mail> mail) noexcept
{
    m_mail = std::move(mail);
    m_whole = false;
    m_remoteWanted = false;
    body.setMail(nullptr, false);
    updateFiles();
    updateHeader();
}

static std::string Names(const std::vector<Address> &list, bool whole) noexcept
{
    std::string out;

    for (const Address &a : list)
        out += (out.empty() ? "" : ", ") + (whole ? a.text() : a.shown());

    return out;
}

void MessageCard::updateHeader() noexcept
{
    const Message &m { m_message };
    m_initials.setPerson(m.from);
    m_from.setText(m.from.shown().empty() ? "(No Sender)" : m.from.shown());
    m_email.setText(m.from.name.empty() ? "" : m.from.email);
    m_email.setVisible(m_details && !m.from.name.empty());
    m_subject.setText(m.subject.empty() ? "(No Subject)" : m.subject);

    std::string to;

    if (!m.to.empty())
        to = "To: " + Names(m.to, m_details);

    if (!m.cc.empty())
        to += (to.empty() ? "Cc: " : m_details ? "\nCc: " : "   Cc: ") + Names(m.cc, m_details);

    if (m_details && m_mail && !m_mail->bcc.empty())
        to += "\nBcc: " + Names(m_mail->bcc, true);

    if (m_details && m_mail && !m_mail->replyTo.empty())
        to += "\nReply-To: " + Names(m_mail->replyTo, true);

    m_to.setTruncates(!m_details);
    m_to.setWraps(m_details);
    m_to.setText(to);
    m_to.setVisible(!to.empty());
    m_date.setText(m_details ? LongDate(m.date) : ShortDate(m.date, Now()));
    m_flag.setVisible(m.has(Flag::Flagged));
    m_clip.setVisible(m.attachments);

    const Mailbox *box { App::Data().mailbox(m.account, m.box) };
    m_place.setText(box ? box->title + (App::Data().accounts.size() > 1 ? " – " + App::AccountName(m.account) : "") : "");
    m_place.setVisible(box != nullptr);

    for (auto &button : m_actionButtons)
        button->setIconColor(AKTheme::SecondaryLabel);

    m_buttons.setVisible(m_several && !m_key.empty() && (!box || box->role != Role::Outbox));
}

void MessageCard::loadRemote() noexcept
{
    m_remoteWanted = true;
    updateBody();
}

void MessageCard::updateBody() noexcept
{
    if (!m_mail)
    {
        body.setVisible(false);
        m_more.setVisible(false);
        m_notice.setVisible(false);
        return;
    }

    // Junk: never by itself, whoever sent it would know that the address is read
    const Mailbox *in { App::Data().mailbox(m_message.account, m_message.box) };
    const bool remote { m_remoteWanted || (App::Data().settings.loadRemote && !(in && in->role == Role::Junk)) };
    body.setVisible(true);
    const std::string brief { m_several && !m_whole ? WithoutQuote(m_mail->html) : m_mail->html };
    const bool cut { brief.size() != m_mail->html.size() };

    if (body.empty() || m_more.visible() != cut || body.remote() != remote)
    {
        if (cut)
        {
            auto mail { std::make_shared<Mail>(*m_mail) };
            mail->html = brief;
            body.setMail(std::move(mail), remote);
        }
        else
            body.setMail(m_mail, remote);

        body.setWidth(m_width - 2.f * Padding);
        m_more.setVisible(cut);
    }

    // One thing at a time, the most important one
    const Store &store { App::Data() };
    const Mailbox *box { store.mailbox(m_message.account, m_message.box) };
    std::string text, button, icon { "info" };
    m_noticeCommand.clear();

    if (box && box->role == Role::Outbox)
    {
        const auto change { Files(m_message.account).change(m_message.ref.box.substr(1)) };
        const bool failed { change && !change->error.empty() };
        text = failed ? "It couldn’t be sent: " + change->error : "Waiting to be sent.";
        icon = failed ? "error" : "schedule";
        button = failed ? "Try Again" : "";
        m_noticeCommand = "send-again";
    }
    else if (box && box->role == Role::Drafts)
    {
        text = "This is a draft.";
        button = "Edit";
        icon = "edit";
        m_noticeCommand = "edit-draft";
    }
    else if (box && box->role == Role::Junk)
    {
        text = "This message is in Junk. Its pictures and links may not be safe.";
        button = "Not Junk";
        icon = "report";
        m_noticeCommand = "junk";
    }
    else if (body.blocked())
    {
        text = "To protect your privacy, the pictures of the web in this message weren’t loaded.";
        button = "Load Remote Content";
        icon = "image";
        m_noticeCommand = "load-remote";
    }

    m_notice.setVisible(!text.empty());
    m_noticeText.setText(text);
    m_noticeIcon.setIconFromName(icon);
    m_noticeButton.setVisible(!button.empty());
    m_noticeButton.textNode().setText(button);
}

void MessageCard::updateFiles() noexcept
{
    m_pictures.clear();
    m_chips.clear();
    m_saveAll.reset();
    std::vector<Attachment> files;

    if (m_mail)
        for (const Attachment &a : m_mail->attachments)
            if (!a.shown)
                files.push_back(a);

    m_files.setVisible(!files.empty());

    for (size_t i = 0; m_mail && i < m_mail->attachments.size(); i++)
    {
        const Attachment &a { m_mail->attachments[i] };

        if (a.shown)
            continue;

        // Pictures are seen, after the text
        if (PictureView::Can(a))
        {
            auto &picture { m_pictures.emplace_back(std::make_unique<PictureView>(m_mail, i, nullptr)) };
            picture->insertBefore(&m_files);
            picture->setMaxWidth(m_width - 2.f * Padding);
            picture->onOpen = [this, mail { m_mail }, i]{
                if (m_actions.open)
                    m_actions.open(mail->attachments[i]);
            };
            picture->onContextMenu = [this, mail { m_mail }, i](const CZPointerButtonEvent &e){
                if (m_actions.file)
                    m_actions.file(mail->attachments[i], mail, e);
            };
            continue;
        }

        auto &chip { m_chips.emplace_back(std::make_unique<FileChip>(a.name, a.data.size(), &m_files)) };
        chip->onOpen = [this, mail { m_mail }, i]{
            if (m_actions.open)
                m_actions.open(mail->attachments[i]);
        };
        chip->onContextMenu = [this, mail { m_mail }, i](const CZPointerButtonEvent &e){
            if (m_actions.file)
                m_actions.file(mail->attachments[i], mail, e);
        };
    }

    if (files.empty())
        return;

    m_saveAll = std::make_unique<AKButton>(files.size() > 1 ? "Save All…" : "Save…", &m_files);
    m_saveAll->onClick.subscribe(this, [this, mail { m_mail }](const CZPointerButtonEvent &){
        std::vector<Attachment> files;

        for (const Attachment &a : mail->attachments)
            if (!a.shown)
                files.push_back(a);

        if (m_actions.save)
            m_actions.save(files);
    });
}

void MessageCard::setWidth(float width) noexcept
{
    m_width = width;
    layout().setWidth(width);
    body.setWidth(width - 2.f * Padding);

    for (const auto &picture : m_pictures)
        picture->setMaxWidth(width - 2.f * Padding);
}

/* ----------------------------------------- PictureView ----------------------------------------- */

PictureView::PictureView(std::shared_ptr<const Mail> mail, size_t file, AKNode *parent) noexcept :
    AKCanvas(parent), m_mail(std::move(mail)), m_file(file), m_size(Paint::PictureSize(m_mail->attachments[file].data))
{
    layout().setFlexShrink(0.f);
    layout().setMargin(YGEdgeTop, 14.f);
}

bool PictureView::Can(const Attachment &file) noexcept
{
    return file.type.starts_with("image/") && !Paint::PictureSize(file.data).isEmpty();
}

void PictureView::setMaxWidth(float width) noexcept
{
    // Very long ones, whole still
    static constexpr float MaxHeight { 1600.f };
    const float scale { std::min({ 1.f, std::max(width, 20.f) / float(m_size.width()), MaxHeight / float(m_size.height()) }) };
    layout().setWidth(std::max(1.f, std::round(float(m_size.width()) * scale)));
    layout().setHeight(std::max(1.f, std::round(float(m_size.height()) * scale)));
}

void PictureView::draw(SkCanvas &c, const SkSize &size)
{
    if (!m_decoded)
    {
        m_decoded = true;
        m_image = Paint::Picture(m_mail->attachments[m_file].data);
    }

    if (m_image)
        c.drawImageRect(m_image, SkRect::MakeSize(size), SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear));
}

void PictureView::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    AKCanvas::pointerButtonEvent(e);

    if (e.pressed && e.button == BTN_RIGHT && onContextMenu)
        onContextMenu(e);
    else if (e.pressed && e.button == BTN_LEFT && doubleClick() && onOpen)
        onOpen();
}

/* ---------------------------------------- MessageViewer ---------------------------------------- */

MessageViewer::MessageViewer(AKNode *parent) noexcept : AKContainer(YGFlexDirectionColumn, true, parent)
{
    m_scroll.setKeyboardScrolling(false); // The arrow keys move the list's selection
    m_scroll.layout().setFlex(1.f);
    m_scroll.verticalBar().setRailVisible(false);
    m_page.layout().setFlexShrink(0.f);
    m_page.layout().setPadding(YGEdgeAll, PageMargin);
    m_page.layout().setPadding(YGEdgeTop, 4.f);
    m_page.layout().setGap(YGGutterRow, 10.f);

    m_cover.setPassive();
    m_cover.setColor(AKTheme::WindowBackground);
    m_cover.setVisible(false);
    m_cover.layout().setPositionType(YGPositionTypeAbsolute);
    m_cover.layout().setPosition(YGEdgeAll, 0.f);

    m_none.setPassive();
    m_none.setFontSize(20.f);
    m_none.setTextColor(AKTheme::TertiaryLabel);
    m_addAccount.setVisible(false);
    m_addAccount.onClick.subscribe(this, [](const CZPointerButtonEvent &){ MApp::Get()->launch({ "cz-settings", "accounts" }); });
    m_middle.layout().setPositionType(YGPositionTypeAbsolute);
    m_middle.layout().setWidthPercent(100.f);
    m_middle.layout().setHeightPercent(100.f);
    m_middle.layout().setPadding(YGEdgeBottom, 40.f);
    m_middle.layout().setJustifyContent(YGJustifyCenter);
    m_middle.layout().setAlignItems(YGAlignCenter);

    m_scroll.onOffsetChanged.subscribe(this, [this]{ update(); });
    m_scroll.onContentBoundsChanged.subscribe(this, [this]{ m_updateTimer.start(0); });
    m_updateTimer.setCallback([this](CZTimer*){ update(); });

    // They take longer than expected: at least who they're from
    m_revealTimer.setCallback([this](CZTimer*){
        m_hidden = 0;
        m_cover.setVisible(false);
    });

    // Seen for a moment: read
    m_seenTimer.setCallback([this](CZTimer*){
        std::vector<std::string> keys;

        if (!activated() || !ready())
        {
            m_seenTimer.start(500);
            return;
        }

        const SkIRect view { m_scroll.worldRect() };

        for (const auto &card : m_cards)
            if (const SkIRect rect { card->worldRect() }; !card->key().empty() && !card->message().has(Flag::Seen) && card->mail() &&
                rect.bottom() > view.top() + 40 && rect.top() < view.bottom() - 60)
                keys.push_back(card->key());

        if (!keys.empty() && actions.seen)
            actions.seen(keys);
    });
}

MessageViewer::~MessageViewer() noexcept
{
    m_cards.clear();
}

MessageCard *MessageViewer::card(const std::string &key) const noexcept
{
    for (const auto &card : m_cards)
        if (card->key() == key)
            return card.get();

    return nullptr;
}

void MessageViewer::show(const std::vector<const Message*> &messages, const std::string &focus, const std::string &text) noexcept
{
    bool same { messages.size() == m_cards.size() && !messages.empty() };

    for (size_t i = 0; same && i < messages.size(); i++)
        same = m_cards[i]->key() == messages[i]->key();

    const float width { float(worldRect().width()) - 2.f * PageMargin };

    // The ones that stay aren't made again: they keep their place and what's selected in them
    if (!same)
    {
        std::vector<std::unique_ptr<MessageCard>> before { std::move(m_cards) };
        const bool another { std::none_of(before.begin(), before.end(), [&](const auto &c){
            return std::any_of(messages.begin(), messages.end(), [&c](const Message *m){ return c->key() == m->key(); }); }) };
        m_cards.clear();

        for (const Message *m : messages)
        {
            const auto it { std::find_if(before.begin(), before.end(), [m](const auto &c){ return c && c->key() == m->key(); }) };
            auto &card { m_cards.emplace_back(it != before.end() ? std::move(*it) : std::make_unique<MessageCard>(actions, &m_page)) };
            card->setParent(nullptr);
            card->setParent(&m_page);
            card->setWidth(width);
            card->body.onPressed = [this, c { card.get() }]{ pressedIn(*c); };
            card->body.onResized = [this]{ m_updateTimer.start(0); };
            card->body.onAnchor = [this, c { card.get() }](float y){ scrollToAnchor(*c, y); };
        }

        if (another)
        {
            m_scroll.setOffsetY(0);
            m_focus = messages.size() > 1 ? focus : "";
            m_focusTries = 0;
            hideUntilReady();
        }
    }

    for (size_t i = 0; i < messages.size(); i++)
        m_cards[i]->show(*messages[i], messages.size() > 1);

    m_none.setText(messages.empty() ? text : "");
    m_none.setVisible(messages.empty());
    m_middle.setVisible(messages.empty());
    m_updateTimer.start(0);
    m_seenTimer.start(600);
}

void MessageViewer::showFile(std::shared_ptr<const Mail> mail) noexcept
{
    m_cards.clear();
    auto &card { m_cards.emplace_back(std::make_unique<MessageCard>(actions, &m_page)) };
    card->setWidth(float(worldRect().width()) - 2.f * PageMargin);
    card->body.onPressed = [this, c { card.get() }]{ pressedIn(*c); };
    card->body.onResized = [this]{ m_updateTimer.start(0); };
    card->body.onAnchor = [this, c { card.get() }](float y){ scrollToAnchor(*c, y); };
    card->showFile(std::move(mail));
    hideUntilReady();
    m_middle.setVisible(false);
    m_updateTimer.start(0);
}

bool MessageViewer::ready() const noexcept
{
    return std::all_of(m_cards.begin(), m_cards.end(), [](const auto &c){ return c->body.ready(); });
}

void MessageViewer::hideUntilReady() noexcept
{
    m_cover.setVisible(true);
    m_hidden = 2;
    m_revealTimer.start(400);
}

void MessageViewer::pressedIn(MessageCard &card) noexcept
{
    for (const auto &c : m_cards)
        if (c.get() != &card)
            c->body.clearSelection();

    if (actions.pressed)
        actions.pressed();
}

void MessageViewer::update() noexcept
{
    const SkIRect view { m_scroll.worldRect() };

    const bool all { ready() };

    // Once they have their heights, which may still change a bit (e.g. a notice above the text)
    if (!m_focus.empty() && all)
    {
        if (MessageCard *c { card(m_focus) }; c && c->worldRect().height() > 0 && ++m_focusTries < 25)
        {
            const int to { c->worldRect().top() - m_page.worldRect().top() - int(PageMargin) };
            m_scroll.setOffsetY(-std::max(0, to));
            m_updateTimer.start(16);
        }
        else if (!c || m_focusTries >= 25)
            m_focus.clear();
    }

    // From the offset: where they are is only known once laid out
    for (const auto &card : m_cards)
    {
        const float top { -float(m_scroll.offsetY()) - float(card->body.worldRect().top() - m_page.worldRect().top()) };
        card->body.showRange(top, top + float(view.height()));
    }

    // Laid out, and in its place
    if (m_hidden > 0 && all)
    {
        if (--m_hidden == 0)
        {
            m_revealTimer.stop();
            m_cover.setVisible(false);
        }
        else
            m_updateTimer.start(16);
    }

    m_seenTimer.start(600);
}

void MessageViewer::scrollToAnchor(const MessageCard &card, float y) noexcept
{
    m_focus.clear();
    m_scroll.setOffsetY(-Int32(std::max(0.f, float(card.body.worldRect().top() - m_page.worldRect().top()) + y)));
}

void MessageViewer::layoutEvent(const CZLayoutEvent &e)
{
    AKContainer::layoutEvent(e);
    const float width { float(worldRect().width()) };

    if (e.changes.has(CZLayoutChangeSize))
        for (const auto &card : m_cards)
            card->setWidth(width - 2.f * PageMargin);

    m_page.layout().setWidth(width);
    m_updateTimer.start(0);
}

bool MessageViewer::hasSelection() const noexcept
{
    return std::any_of(m_cards.begin(), m_cards.end(), [](const auto &c){ return c->body.hasSelection(); });
}

std::string MessageViewer::selectedText() const noexcept
{
    for (const auto &c : m_cards)
        if (c->body.hasSelection())
            return c->body.selectedText();

    return {};
}

void MessageViewer::selectAll() noexcept
{
    if (!m_cards.empty())
        m_cards.back()->body.selectAll();
}

void MessageViewer::scrollBy(float y) noexcept
{
    m_focus.clear();
    m_scroll.setOffsetY(Int32(m_scroll.offsetY() - y));
}

bool MessageViewer::atEnd() const noexcept
{
    return !m_scroll.contentHidden(CZEdgeBottom);
}

}

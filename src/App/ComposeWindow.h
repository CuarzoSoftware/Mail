#ifndef ML_COMPOSEWINDOW_H
#define ML_COMPOSEWINDOW_H

#include <App/BaseWindow.h>
#include <App/FormatBar.h>
#include <App/LetterEditor.h>
#include <App/MessageViewer.h>
#include <Model/Files.h>
#include <CZ/AK/Nodes/AKScroll.h>
#include <CZ/AK/Nodes/AKSolidColor.h>
#include <CZ/AK/Nodes/AKTextInput.h>
#include <CZ/AK/Nodes/AKToolbarButton.h>
#include <CZ/AK/Nodes/AKWindowButtonGroup.h>
#include <CZ/Core/CZEventSource.h>
#include <CZ/Marco/MFileChooser.h>
#include <CZ/Marco/Nodes/MPopUpButton.h>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace ML
{

/// A message being written.
struct Letter
{
    std::string account;
    Mail mail;
    Rich text;                  ///< What's written
    std::string below;          ///< The line the signature goes before (empty: it goes at the end)
    Ref answers;                ///< The message it answers or forwards...
    uint32_t answerFlag { 0 };  ///< ...gets this flag once sent
    Ref saved;                  ///< It's in Drafts already: replaced

    /// A message with HTML forwarded: shown below what's written as it is (not editable), and
    /// sent as it is, so it looks the same to whoever gets it (see WithForwarded()).
    std::shared_ptr<const Mail> forwarded;

    static Letter New(const std::string &account) noexcept;
    static Letter FromLink(const std::string &mailto) noexcept;

    enum class Answer { Reply, ReplyAll, Forward };
    static Letter Answering(const Message &message, const Mail &mail, Answer answer, const std::string &selected) noexcept;

    /// One saved before (or waiting to be sent).
    static Letter Saved(const Message &message, const Mail &mail) noexcept;

private:
    /// Its account's signature, with its picture. After what's written: it starts in its last line.
    Rich signature() noexcept;
};

/// Where a message is written: who to, its subject, its files and its text.
class ComposeWindow final : public BaseWindow
{
public:
    explicit ComposeWindow(Letter draft) noexcept;
    ~ComposeWindow() noexcept;

    /// Closes it, asking whether to keep what's written (@p then: once it's decided, unless it was to stay).
    void finish(std::function<void()> then = {}) noexcept;
    bool closed() const noexcept { return m_closed; }
    void send() noexcept;
    bool save() noexcept;
    bool edited() const noexcept;
    void attach(const std::vector<std::filesystem::path> &files) noexcept;
    void chooseFiles() noexcept;
    void format(const std::string &what) noexcept;      ///< See FormatBar::Format()
    void setFormatBarShown(bool shown) noexcept;

    std::function<void()> onClosed;
    std::function<void(const std::string &account, const std::string &change)> onSent;

protected:
    void keyboardKeyEvent(const CZ::CZKeyboardKeyEvent &e) override;
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;
    void layoutEvent(const CZ::CZLayoutEvent &e) override;
    void colorSchemeEvent(const CZ::CZColorSchemeEvent &e) override;

private:
    struct Field
    {
        Field(const std::string &title, CZ::AKNode *parent) noexcept;
        CZ::AKContainer row;
        CZ::AKText title { "", &row };
        CZ::AKTextInput input { "", &row };
        CZ::AKSolidColor line { 0, &row };
    };

    Mail written() const noexcept;
    std::string state() const noexcept;     // To tell whether something changed
    void updateTitle() noexcept;
    void updateFiles() noexcept;
    void updateWidth() noexcept;
    void updateForwarded() noexcept;
    void showCaret() noexcept;
    void suggest(Field &field) noexcept;
    void choose(size_t index) noexcept;
    void hideSuggestions() noexcept;
    void focusNext(bool back) noexcept;
    void checkThenSend(int step) noexcept;
    void attach(Attachment file) noexcept;
    void dropped(CZ::MDNDOffer &offer, const SkPoint &pos) noexcept;

    /// Files are over the window: where they'd go.
    void showDrop(const SkPoint &pos) noexcept;
    void hideDrop() noexcept;

    /// The place in the text at @p pos (of the window). npos: out of it.
    size_t textAt(const SkPoint &pos) const noexcept;
    void close() noexcept;

    /// Where the picture with this Content-ID is in the text (npos: it isn't).
    size_t findPicture(const std::string &id) const noexcept;

    /// The picture of the signature becomes the one of the account it's from now.
    void updateSignature() noexcept;

    /* The pictures added, compressed when it's sent (the draft keeps them as they are) */

    void updatePictures() noexcept;
    bool compressing() const noexcept;
    void compress(Mail &mail) const noexcept;

    Letter m_draft;
    std::string m_signature;                        // The Content-ID of the signature's picture
    bool m_signs { true };                          // Others may have written it already
    PictureQuality m_quality;
    std::map<uint32_t, std::string> m_compressed;   // By Attachment::added. Empty: not worth it
    std::set<uint32_t> m_pending;
    bool m_sendWhenReady { false };
    std::string m_savedState;
    bool m_closed { false }, m_followCaret { false };

    CZ::AKSolidColor m_main { 0, this };
    CZ::AKContainer m_bar { YGFlexDirectionRow, false, &m_main };
    CZ::AKWindowButtonGroup m_buttons { &m_bar };
    CZ::AKToolbarButton m_send { "send", &m_bar };
    CZ::AKContainer m_space { YGFlexDirectionRow, false, &m_bar };
    CZ::AKText m_title { "", &m_space };
    CZ::AKToolbarButton m_attach { "attach_file", &m_bar };
    CZ::AKToolbarButton m_formatButton { "text_fields", &m_bar };
    FormatBar m_format { m_text, &m_main };
    CZ::AKContainer m_fields { YGFlexDirectionColumn, false, &m_main };
    Field m_to { "To:", &m_fields }, m_cc { "Cc:", &m_fields }, m_bcc { "Bcc:", &m_fields }, m_subject { "Subject:", &m_fields };
    CZ::AKContainer m_fromRow { YGFlexDirectionRow, false, &m_fields };
    CZ::AKText m_fromTitle { "From:", &m_fromRow };
    CZ::MPopUpButton m_from { {}, &m_fromRow };
    CZ::AKSolidColor m_fromLine { 0, &m_fromRow };
    CZ::AKContainer m_picturesRow { YGFlexDirectionRow, false, &m_fields };
    CZ::AKText m_picturesTitle { "Image Quality:", &m_picturesRow };
    CZ::MPopUpButton m_pictures { { "Original", "High", "Medium", "Low" }, &m_picturesRow };
    CZ::AKText m_picturesSize { "", &m_picturesRow };
    CZ::AKSolidColor m_picturesLine { 0, &m_picturesRow };
    CZ::AKToolbarButton m_more { "expand_more", &m_to.row };  // Shows Bcc
    CZ::AKContainer m_files { YGFlexDirectionRow, false, &m_main };
    std::vector<std::unique_ptr<FileChip>> m_chips;
    CZ::AKScroll m_scroll { &m_main };
    CZ::AKContainer m_page { YGFlexDirectionColumn, false, &m_scroll };
    LetterEditor m_text { &m_page };
    std::unique_ptr<BodyView> m_forwarded;          // See Letter::forwarded
    CZ::AKSolidColor m_dropCaret { 0, &m_page };
    CZ::AKRoundSolidColor m_dropArea { 0, CZ::CZBorderRadius::Make(8), this };

    /* People that match what's being typed */

    class Suggestion;
    CZ::AKRoundSolidColor m_suggestions { 0, CZ::CZBorderRadius::Make(7), this };
    std::vector<std::unique_ptr<Suggestion>> m_people;
    Field *m_suggesting { nullptr };
    size_t m_suggested { 0 };
    bool m_choosing { false };

    std::vector<std::string> m_accounts;
    CZ::MFileChooser m_chooser;
    std::shared_ptr<CZ::CZEventSource> m_drop;
    std::string m_dropText;
    std::shared_ptr<int> m_alive { std::make_shared<int>(0) };
};

}

#endif // ML_COMPOSEWINDOW_H

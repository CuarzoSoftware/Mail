#ifndef ML_MESSAGEVIEWER_H
#define ML_MESSAGEVIEWER_H

#include <App/BodyView.h>
#include <Model/Files.h>
#include <CZ/AK/Nodes/AKCanvas.h>
#include <CZ/AK/Nodes/AKActivityIndicator.h>
#include <CZ/AK/Nodes/AKButton.h>
#include <CZ/AK/Nodes/AKFontIcon.h>
#include <CZ/AK/Nodes/AKIconButton.h>
#include <CZ/AK/Nodes/AKRoundSolidColor.h>
#include <CZ/AK/Nodes/AKScroll.h>
#include <CZ/Core/CZDoubleClick.h>
#include <CZ/AK/Nodes/AKSolidColor.h>
#include <CZ/AK/Nodes/AKText.h>
#include <CZ/Core/CZTimer.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ML
{

/// Who wrote: their initials in a circle.
class Initials final : public CZ::AKCanvas
{
public:
    Initials(float size, CZ::AKNode *parent = nullptr) noexcept;
    void setPerson(const Address &person) noexcept;
protected:
    void draw(SkCanvas &canvas, const SkSize &size) override;
private:
    std::string m_text;
};

/// A file of a message: opened with a double click.
class FileChip final : public CZ::AKRoundSolidColor
{
public:
    FileChip(const std::string &name, uint64_t size, CZ::AKNode *parent = nullptr) noexcept;
    std::function<void()> onOpen;
    std::function<void(const CZ::CZPointerButtonEvent &e)> onContextMenu;
    void setRemovable(std::function<void()> remove) noexcept;

    /// Shown instead of its icon (@p data: the file).
    void setPicture(const std::string &data) noexcept;
protected:
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;
private:
    CZ::AKFontIcon m_icon { "", 26, this };
    std::unique_ptr<CZ::AKCanvas> m_picture;
    CZ::AKContainer m_texts { YGFlexDirectionColumn, false, this };
    CZ::AKText m_name { "", &m_texts }, m_size { "", &m_texts };
    std::unique_ptr<CZ::AKIconButton> m_remove;
    CZ::CZDoubleClick m_doubleClick;
};

/// A picture: the whole of it, at most as wide as @p maxWidth.
class PictureView final : public CZ::AKCanvas
{
public:
    /// @p data: the file, alive while @p mail is (decoded once it's seen).
    PictureView(std::shared_ptr<const Mail> mail, size_t file, CZ::AKNode *parent = nullptr) noexcept;

    /// Whether @p file can be shown like this.
    static bool Can(const Attachment &file) noexcept;

    void setMaxWidth(float width) noexcept;
    std::function<void()> onOpen;
    std::function<void(const CZ::CZPointerButtonEvent &e)> onContextMenu;
protected:
    void draw(SkCanvas &canvas, const SkSize &size) override;
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;
private:
    std::shared_ptr<const Mail> m_mail;
    size_t m_file;
    SkISize m_size;
    sk_sp<SkImage> m_image;
    bool m_decoded { false };
};

/// What the viewer asks for (its window does it). @p key: Message::key(), empty for a file.
struct ViewerActions
{
    std::function<void(const std::string &command, const std::string &key)> command;    ///< "reply", "trash"...
    std::function<void(const std::string &url)> link;
    std::function<void(std::function<void()> load)> remote;                             ///< The pictures of the web are wanted: runs load if so
    std::function<void(const Attachment &file)> open;
    std::function<void(const std::vector<Attachment> &files)> save;
    std::function<void(const Address &person, const CZ::CZPointerButtonEvent &e)> person;
    std::function<void(const Attachment &file, const std::shared_ptr<const Mail> &mail, const CZ::CZPointerButtonEvent &e)> file;
    std::function<void(const std::string &key, const std::string &link, const CZ::CZPointerButtonEvent &e)> text;
    std::function<void(const std::vector<std::string> &keys)> seen;                     ///< They've been in view for a moment
    std::function<void(const std::string &key)> wanted;                                 ///< Not downloaded yet
    std::function<void()> pressed;
};

/// A message: who, when, what and its files.
class MessageCard final : public CZ::AKRoundSolidColor
{
public:
    MessageCard(ViewerActions &actions, CZ::AKNode *parent) noexcept;

    void show(const Message &message, bool several) noexcept;
    void showFile(std::shared_ptr<const Mail> mail) noexcept;
    void setWidth(float width) noexcept;

    const std::string &key() const noexcept { return m_key; }
    const Message &message() const noexcept { return m_message; }
    std::shared_ptr<const Mail> mail() const noexcept { return m_mail; }
    void loadRemote() noexcept;

    BodyView body { this };

protected:
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;

private:
    static constexpr float Padding { 16.f };

    void setMail(std::shared_ptr<const Mail> mail) noexcept;
    void updateHeader() noexcept;
    void updateBody() noexcept;
    void updateFiles() noexcept;
    void updateColors() noexcept;

    ViewerActions &m_actions;
    std::string m_key;
    Message m_message;
    std::shared_ptr<const Mail> m_mail;     // As it came
    bool m_several { false }, m_details { false }, m_whole { false }, m_remoteWanted { false };
    float m_width { 0.f };

    /* Top to bottom, before the body */

    CZ::AKContainer m_header { YGFlexDirectionRow };
    Initials m_initials { 36.f, &m_header };
    CZ::AKContainer m_names { YGFlexDirectionColumn, false, &m_header };
    CZ::AKContainer m_fromRow { YGFlexDirectionRow, false, &m_names };
    CZ::AKText m_from { "", &m_fromRow }, m_email { "", &m_fromRow };
    CZ::AKText m_subject { "", &m_names };
    CZ::AKText m_to { "", &m_names };
    CZ::AKContainer m_right { YGFlexDirectionColumn, false, &m_header };
    CZ::AKContainer m_dateRow { YGFlexDirectionRow, false, &m_right };
    CZ::AKFontIcon m_flag { "flag", 14, &m_dateRow };
    CZ::AKFontIcon m_clip { "attach_file", 14, &m_dateRow };
    CZ::AKText m_date { "", &m_dateRow };
    CZ::AKText m_place { "", &m_right };
    CZ::AKContainer m_buttons { YGFlexDirectionRow, false, &m_right };  // In a conversation: each one's
    std::vector<std::unique_ptr<CZ::AKIconButton>> m_actionButtons;
    CZ::AKSolidColor m_line { 0 };
    CZ::AKRoundSolidColor m_notice { 0, CZ::CZBorderRadius::Make(6) };
    CZ::AKFontIcon m_noticeIcon { "info", 16, &m_notice };
    CZ::AKText m_noticeText { "", &m_notice };
    CZ::AKButton m_noticeButton { "", &m_notice };
    std::string m_noticeCommand;

    /* After it */

    CZ::AKContainer m_wait { YGFlexDirectionRow, false, this };
    CZ::AKActivityIndicator m_spinner { 16, &m_wait };
    CZ::AKText m_waitText { "Downloading…", &m_wait };
    CZ::AKButton m_more { "See More", this };
    CZ::AKContainer m_files { YGFlexDirectionRow, false, this };
    std::vector<std::unique_ptr<PictureView>> m_pictures;
    std::vector<std::unique_ptr<FileChip>> m_chips;
    std::unique_ptr<CZ::AKButton> m_saveAll;
};

/// The messages of a conversation, one below the other, the last one at the end (like macOS's Mail).
class MessageViewer final : public CZ::AKContainer
{
public:
    MessageViewer(CZ::AKNode *parent = nullptr) noexcept;
    ~MessageViewer() noexcept;

    /// Shows @p messages (by date), with @p focus in view. With none, @p text.
    void show(const std::vector<const Message*> &messages, const std::string &focus, const std::string &text) noexcept;
    void showFile(std::shared_ptr<const Mail> mail) noexcept;

    const std::vector<std::unique_ptr<MessageCard>> &cards() const noexcept { return m_cards; }
    MessageCard *card(const std::string &key) const noexcept;

    bool hasSelection() const noexcept;
    std::string selectedText() const noexcept;
    void selectAll() noexcept;
    void scrollBy(float y) noexcept;
    bool atEnd() const noexcept;

    /// Shown while there are no accounts: opens their settings.
    void setAddAccount(bool shown) noexcept { m_addAccount.setVisible(shown); }

    ViewerActions actions;

protected:
    void layoutEvent(const CZ::CZLayoutEvent &e) override;

private:
    void update() noexcept;
    void pressedIn(MessageCard &card) noexcept;
    bool ready() const noexcept;
    void hideUntilReady() noexcept;
    void scrollToAnchor(const MessageCard &card, float y) noexcept;

    CZ::AKScroll m_scroll { this };
    CZ::AKContainer m_page { YGFlexDirectionColumn, false, &m_scroll };
    std::vector<std::unique_ptr<MessageCard>> m_cards;
    CZ::AKSolidColor m_cover { 0, this };   // While they're laid out
    CZ::AKContainer m_middle { YGFlexDirectionColumn, false, this };
    CZ::AKText m_none { "", &m_middle };
    CZ::AKButton m_addAccount { "Internet Accounts…", &m_middle }; // Without any
    std::string m_focus;        // To be scrolled to once it's laid out
    int m_focusTries { 0 };
    int m_hidden { 0 };         // Laid out, but not seen yet: the updates left
    CZ::CZTimer m_seenTimer, m_updateTimer, m_revealTimer;
};

}

#endif // ML_MESSAGEVIEWER_H

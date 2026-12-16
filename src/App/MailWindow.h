#ifndef ML_MAILWINDOW_H
#define ML_MAILWINDOW_H

#include <App/BaseWindow.h>
#include <App/ComposeWindow.h>
#include <App/MessageList.h>
#include <App/MessageViewer.h>
#include <App/MessageWindow.h>
#include <CZ/AK/Effects/AKEdgeShadow.h>
#include <CZ/AK/Nodes/AKActivityIndicator.h>
#include <CZ/AK/Nodes/AKResizeHandle.h>
#include <CZ/AK/Nodes/AKSearchField.h>
#include <CZ/AK/Nodes/AKSidebarList.h>
#include <CZ/AK/Nodes/AKToolbarButton.h>
#include <CZ/AK/Nodes/AKWindowButtonGroup.h>
#include <CZ/Marco/MFileChooser.h>
#include <CZ/Marco/Nodes/MSidebar.h>
#include <map>
#include <set>

namespace CZ::HNClientAPI { class HNTopbar; class HNObject; class HNAction; class HNToggle; }

namespace ML
{

/**
 * @brief Mail's window, like macOS Ventura's: the mailboxes (favorites, then by account), the
 *        messages of the one selected, and the conversation selected.
 *
 * Its commands are in the menu bar (Heaven) with Mail's shortcuts (⌘ as ⌃).
 */
class MailWindow final : public BaseWindow
{
public:
    MailWindow() noexcept;
    ~MailWindow() noexcept;

    void present() noexcept;
    void openFile(const std::string &path) noexcept;        ///< A message saved (.eml)
    void reveal(const std::string &key) noexcept;           ///< Shows a message ("outbox": what waits to be sent)
    void compose(const std::string &link) noexcept;         ///< A mailto: link, or a new message
    bool hasWindows() const noexcept;                       ///< Others than this one

    /// Runs a command by its id (menus, shortcuts; tests: MAIL_COMMANDS).
    void command(const std::string &id) noexcept;

protected:
    void keyboardKeyEvent(const CZ::CZKeyboardKeyEvent &e) override;

private:
    struct Command
    {
        std::string title, shortcut;
        uint32_t key { 0 };
        bool ctrl {}, shift {}, alt {};
        std::function<void()> run;
        std::function<bool()> enabled;
        std::function<bool()> checked;
    };

    /// What's selected in the sidebar: the ones of all the accounts for a role, or a mailbox.
    struct Place
    {
        Role role { Role::Inbox };  ///< With no account
        std::string account, box;

        std::string key() const noexcept { return account.empty() ? "@" + std::to_string(int(role)) : account + "/" + box; }
        static Place From(const std::string &key) noexcept;
        bool operator==(const Place &) const noexcept = default;
    };

    /* What's shown */

    void buildLayout() noexcept;
    void setViewer(MessageViewer &viewer, BaseWindow &window) noexcept;
    void reload() noexcept;
    void reloadSidebar() noexcept;
    void reloadList() noexcept;
    void updateViewer() noexcept;
    void updateTools() noexcept;
    void updateStatus() noexcept;
    void go(const Place &place) noexcept;
    void setSidebarShown(bool shown) noexcept;
    std::vector<std::pair<const Store::Account*, const Mailbox*>> boxesOf(const Place &place) const noexcept;
    std::vector<const Message*> messagesOf(const Place &place) const noexcept;
    Role roleOf(const Place &place) const noexcept;
    std::string titleOf(const Place &place) const noexcept;

    /* Commands */

    void addCommands() noexcept;
    void add(const std::string &id, const std::string &title, const std::string &shortcut, std::function<void()> run,
             std::function<bool()> enabled = {}, std::function<bool()> checked = {}) noexcept;
    void buildMenuBar() noexcept;
    void updateMenuBar() noexcept;
    bool shortcut(const CZ::CZKeyboardKeyEvent &e) noexcept;

    /// @p keys: which messages (empty: the ones selected).
    void act(const std::string &command, std::vector<std::string> keys, BaseWindow &window) noexcept;
    void answer(Letter::Answer how, const std::string &key, BaseWindow &window, const MessageViewer *viewer) noexcept;
    void openComposer(Letter draft) noexcept;
    void editDraft(const std::string &key) noexcept;
    void undoSend() noexcept;
    void openSeparately(const std::string &key) noexcept;
    void moveTo(const std::vector<std::string> &keys, const std::string &place) noexcept;
    void saveFiles(const std::vector<Attachment> &files, BaseWindow &window) noexcept;
    void openAttachment(const Attachment &file, BaseWindow &window) noexcept;
    void openLink(const std::string &url, BaseWindow &window) noexcept;
    void saveMessage(const std::string &key) noexcept;
    void nameMailbox(const Place &place, bool rename) noexcept;
    void deleteMailbox(const Place &place) noexcept;
    void openSettings() noexcept;
    void askRemote(BaseWindow &window, std::function<void()> load) noexcept;
    void selectNext() noexcept;
    ComposeWindow *activeComposer() const noexcept;

    void fillMoveMenu(CZ::MMenu &menu, const std::string &account, std::function<void(const std::string &place)> chosen) noexcept;
    void showMailboxMenu(const std::string &key, const CZ::CZPointerButtonEvent &e) noexcept;
    void showMessageMenu(const std::string &id, const CZ::CZPointerButtonEvent &e) noexcept;

    Place m_place;
    std::string m_sidebarWas;           // What it was made from
    bool m_sidebarShown { true }, m_reloading { false };
    bool m_onlyUnread { false };
    std::set<std::string> m_kept;       // Read since only the unread ones are shown
    bool m_inViewer { false };          // Where Ctrl + A and C go
    std::string m_dropKey;              // The sidebar's row under what's dragged
    std::string m_sentAccount, m_sentChange; // That can be taken back still
    std::set<std::string> m_wanted;     // Messages asked for

    /* Layout */

    CZ::MSidebar sidebar { this };
    Still<CZ::AKSidebarList> m_mailboxes { &sidebar.content };
    CZ::AKContainer m_undoBox { YGFlexDirectionRow, false, &sidebar.content };
    CZ::AKButton m_undoSend { "Undo Send", &m_undoBox };
    std::map<std::string, std::unique_ptr<CZ::AKText>> m_counts;                    // By row
    std::map<std::string, std::unique_ptr<CZ::AKActivityIndicator>> m_spinners;     // By account
    std::vector<std::unique_ptr<CZ::AKIconButton>> m_sectionButtons;

    CZ::AKSolidColor m_main { 0xFFFFFFFF, this };
    CZ::AKEdgeShadow m_sidebarShadow { CZ::CZEdgeLeft, &m_main };
    CZ::AKContainer m_column { YGFlexDirectionColumn, false, &m_main };
    CZ::AKContainer m_header { YGFlexDirectionRow, false, &m_column };
    CZ::AKContainer m_buttonsBox { YGFlexDirectionRow, false, &m_header }; // With the sidebar hidden
    CZ::AKWindowButtonGroup m_buttons { &m_buttonsBox };
    CZ::AKContainer m_titles { YGFlexDirectionColumn, false, &m_header };
    CZ::AKText m_title { "", &m_titles }, m_status { "", &m_titles };
    CZ::AKToolbarButton m_filter { "filter_list", &m_header };
    CZ::AKContainer m_listBox { YGFlexDirectionColumn, true, &m_column };
    MessageList m_list { &m_listBox };
    CZ::AKText m_empty { "", &m_listBox };
    CZ::AKSolidColor m_line { 0, &m_main };
    CZ::AKContainer m_right { YGFlexDirectionColumn, false, &m_main };
    CZ::AKContainer m_toolbar { YGFlexDirectionRow, false, &m_right };
    std::map<std::string, std::unique_ptr<CZ::AKToolbarButton>> m_tools; // By command
    std::vector<std::unique_ptr<CZ::AKNode>> m_gaps;
    CZ::AKSearchField m_search { "Search" };
    CZ::AKSolidColor m_toolbarLine { 0, &m_right };
    MessageViewer m_viewer { &m_right };
    CZ::AKResizeHandle m_columnHandle { m_column, &m_right };

    CZ::AKRoundSolidColor m_drag { 0, CZ::CZBorderRadius::Make(9), this }; // What's dragged, beside the pointer
    CZ::AKText m_dragText { "", &m_drag };

    /* Commands and menus */

    std::map<std::string, Command> m_commands;
    std::vector<std::string> m_commandOrder;
    std::shared_ptr<CZ::HNClientAPI::HNTopbar> m_topbar;
    std::vector<std::shared_ptr<CZ::HNClientAPI::HNObject>> m_menuObjects;
    std::vector<std::pair<std::string, std::shared_ptr<CZ::HNClientAPI::HNAction>>> m_menuActions;
    std::vector<std::pair<std::string, std::shared_ptr<CZ::HNClientAPI::HNToggle>>> m_menuToggles;

    CZ::MFileChooser m_chooser;
    std::vector<std::unique_ptr<ComposeWindow>> m_composers;
    std::vector<std::unique_ptr<MessageWindow>> m_windows;
    CZ::CZTimer m_undoTimer, m_moreTimer;
};

}

#endif // ML_MAILWINDOW_H

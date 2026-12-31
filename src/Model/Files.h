#ifndef ML_FILES_H
#define ML_FILES_H

#include <Model/Mime.h>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

/*
 * The mail in this computer: what Mail shows, and its task (cz-mail-task) keeps up to date.
 *
 * $XDG_DATA_HOME/cz-mail/
 *   settings.conf                 Mail's settings
 *   accounts/<account>/
 *     mailboxes                   The account's mailboxes
 *     index/<mailbox>             The messages of each: what lists show
 *     messages/<mailbox>/<uid>    The ones downloaded, as they were sent
 *     moved                       Where messages the user moved ended up
 *     state                       Why it couldn't be updated, if so
 *     notices                     What the server didn't let be done, for Mail to tell
 *     changes/<id>                What the user did, to be done in the server (.eml: a message to send or save)
 *     requests/<kind>             What Mail asks for: a message, older ones, to sync now
 *     signature                   The picture after the signature, if any (PNG, JPEG or GIF)
 *
 * Only the task writes all but the changes, the requests, the signatures and the settings, which only Mail writes
 * (the task removes them once done). Mail shows the messages with the changes applied over them
 * (see Store), so they show at once, and the servers get them when there's a connection.
 */
namespace ML
{

enum class Role { None, Inbox, Drafts, Sent, Junk, Trash, Archive, All, Flagged, Outbox };

struct Mailbox
{
    std::string name;           ///< As the server has it
    std::string title;
    std::string parent;
    Role role { Role::None };
    bool selectable { true };
    char separator { '/' };
    uint32_t uidValidity { 0 }, uidNext { 0 };
    uint32_t total { 0 }, unseen { 0 };     ///< In the server
    uint64_t modSeq { 0 };
    uint32_t limit { 0 };                   ///< How many are kept here (0: the usual)
    bool more { false };                    ///< The server has older ones
};

enum Flag : uint32_t
{
    Seen = 1 << 0, Flagged = 1 << 1, Answered = 1 << 2, Draft = 1 << 3, Forwarded = 1 << 4, Junk = 1 << 5, NotJunk = 1 << 6
};

/// Where a message is. While it's a change not done yet: "@<change>" and 1.
struct Ref
{
    std::string box;
    uint32_t uid { 0 };
    auto operator<=>(const Ref &) const noexcept = default;
};

/// A message, as lists show it.
struct Message
{
    std::string account;
    Ref ref;                    ///< Its name everywhere (see Store)
    std::string box;            ///< The mailbox it's shown in (it may be moving there)
    uint32_t flags { 0 };
    uint32_t size { 0 };
    Time date { 0 };
    bool attachments { false };
    bool loaded { false };      ///< It's in this computer, whole
    Address from;
    std::vector<Address> to, cc;
    std::string subject, id, preview;
    std::vector<std::string> references;
    std::string uidl;           ///< POP: its id in the server

    bool has(Flag flag) const noexcept { return flags & flag; }

    /// account, mailbox and uid: the same while it isn't moved.
    std::string key() const noexcept { return account + "/" + EncodeFile(ref.box) + "/" + std::to_string(ref.uid); }

    /// Fills it from its source (or only its start).
    void read(std::string_view source) noexcept;
};

/// Something the user did.
struct Change
{
    enum class Kind
    {
        Flags,          ///< Adds or removes flags
        Move,           ///< To `box`
        Erase,          ///< For good
        Save,           ///< Saves the message `<id>.eml` in `box`, with `flags`
        Send,           ///< Sends it, and saves it in Sent
        Create,         ///< The mailbox `name` in `box` (empty: at the top)
        Rename,         ///< `box` to `name`
        Delete          ///< `box`
    };

    std::string id;             ///< Their order
    Kind kind { Kind::Flags };
    std::vector<Ref> messages;  ///< Save, Send: the draft it replaces
    std::string box, name;
    uint32_t flags { 0 };
    bool add { true };
    Time after { 0 };           ///< Not before
    int tries { 0 };            ///< Times the server said no (it's tried again some)
    std::string error;          ///< Send: why it wasn't sent
    Ref answers;                ///< Send: the message it answers or forwards...
    uint32_t answerFlag { 0 };  ///< ...gets this flag

    bool operator==(const Change &) const noexcept = default;
};

/// The files of an account.
class Files
{
public:
    explicit Files(const std::string &account) noexcept;

    static std::filesystem::path Dir() noexcept;        ///< $XDG_DATA_HOME/cz-mail
    static std::filesystem::path AccountsDir() noexcept;

    const std::string &account() const noexcept { return m_account; }
    const std::filesystem::path &dir() const noexcept { return m_dir; }

    std::vector<Mailbox> mailboxes() const noexcept;
    bool saveMailboxes(const std::vector<Mailbox> &mailboxes) const noexcept;

    std::filesystem::path indexPath(const std::string &box) const noexcept;
    std::vector<Message> index(const std::string &box) const noexcept;
    bool saveIndex(const std::string &box, const std::vector<Message> &messages) const noexcept;

    /// The source of a message (of a change: the one it saves or sends).
    std::filesystem::path messagePath(const Ref &ref) const noexcept;

    /// Where messages moved ended up, the last ones.
    std::vector<std::pair<Ref, Ref>> moved() const noexcept;
    bool saveMoved(const std::vector<std::pair<Ref, Ref>> &moved) const noexcept;

    /// The changes not done yet, in order.
    std::vector<Change> changes() const noexcept;
    bool saveChange(const Change &change) const noexcept;
    std::optional<Change> change(const std::string &id) const noexcept;
    bool removeChange(const std::string &id) const noexcept; ///< False: it's gone already
    std::filesystem::path changesDir() const noexcept { return m_dir / "changes"; }

    /// A change being done can't be undone: the task takes it (false: it's gone).
    bool takeChange(const std::string &id) const noexcept;
    void returnChanges() const noexcept; ///< The ones taken when the task was stopped

    /// "sync", "open <mailbox>", "more <mailbox>", "message <mailbox> <uid>".
    void request(const std::vector<std::string> &words) const noexcept;
    std::vector<std::vector<std::string>> takeRequests() const noexcept;
    std::filesystem::path requestsDir() const noexcept { return m_dir / "requests"; }

    /// The picture that goes after the signature of its messages (empty: none).
    std::string signaturePicture() const noexcept;
    bool setSignaturePicture(const std::string &data) const noexcept;

    /// Why it couldn't be updated (empty: it was).
    std::string problem() const noexcept;
    void setProblem(const std::string &text) const noexcept;

    /// Things the server didn't let be done, told once.
    void addNotice(const std::string &text) const noexcept;
    std::vector<std::string> takeNotices() const noexcept;

private:
    std::string m_account;
    std::filesystem::path m_dir;
};

/// The accounts the task is syncing now (a file each in $XDG_RUNTIME_DIR/cz-mail).
std::filesystem::path SyncingDir() noexcept;
void SetSyncing(const std::string &account, bool syncing) noexcept;
std::vector<std::string> SyncingAccounts() noexcept;

/// A new Change::id: after the ones before.
std::string NewChangeId() noexcept;

/// How much the pictures added to a message are compressed when it's sent.
enum class PictureQuality { Original, High, Medium, Low };

struct Settings
{
    bool loadRemote { false };          ///< Images of the web: they tell the sender it was read
    bool remoteAsked { false };         ///< Already asked whether to always load them
    int undoSeconds { 10 };             ///< Before messages are sent
    bool notify { true };
    std::string signature;
    std::string account;                ///< New messages are from it (empty: the first one)
    bool formatBar { true };            ///< Shown while writing
    bool organize { true };             ///< By conversation
    PictureQuality pictures { PictureQuality::Original };   ///< The last one chosen
    std::vector<std::string> collapsed; ///< Mailboxes and sections of the sidebar

    static Settings Load() noexcept;
    bool save() const noexcept;
};

}

#endif // ML_FILES_H

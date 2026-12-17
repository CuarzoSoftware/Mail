#ifndef ML_STORE_H
#define ML_STORE_H

#include <Model/Files.h>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ML
{

/// What Mail shows: every account's mailboxes and messages, with the changes not done yet applied.
class Store
{
public:
    struct Account
    {
        std::string id;
        std::vector<Mailbox> mailboxes;             ///< An Outbox last, if something waits there
        std::map<std::string, std::vector<Message>> messages; ///< By Mailbox::name
        std::vector<Change> changes;
        std::string problem;
    };

    std::vector<Account> accounts;

    /// Reads the accounts @p ids (only what changed since the last time).
    void load(const std::vector<std::string> &ids) noexcept;

    Account *account(const std::string &id) noexcept;
    const Account *account(const std::string &id) const noexcept;
    const Mailbox *mailbox(const std::string &account, const std::string &name) const noexcept;
    const Mailbox *mailbox(const std::string &account, Role role) const noexcept;

    /// Where archived messages go: Archive, or Gmail's All Mail.
    const Mailbox *archive(const std::string &account) const noexcept;

    /// By Message::key() (also the one it had before being moved).
    const Message *message(const std::string &key) const noexcept;

    /// The messages of the conversation of @p key, by date (only itself if it isn't in one).
    std::vector<const Message*> conversation(const std::string &key) const noexcept;

    /// What tells a conversation from the others.
    size_t conversationOf(const Message &message) const noexcept;

    /// Unread, in the server if there are ones not downloaded.
    size_t unread(const std::string &account, const Mailbox &mailbox) const noexcept;

    /// People written to or who wrote, the most frequent ones first, that match what's typed.
    std::vector<Address> people(const std::string &typed, size_t max) const noexcept;

    /// Applies @p change to what's shown (load() does it with the ones saved).
    static void Apply(Account &account, const Change &change, const Files &files) noexcept;

private:
    void link() noexcept;

    struct Cached { std::filesystem::file_time_type time; bool recent { false }; std::vector<Message> messages; };
    std::map<std::string, std::map<std::string, Cached>> m_cache;   // The indexes as they are in disk
    std::map<std::string, std::map<std::string, Message>> m_pending; // Messages of changes, by id
    std::unordered_map<std::string, const Message*> m_byKey;
    std::unordered_map<std::string, size_t> m_threads;              // By Message-ID
    std::unordered_map<size_t, std::vector<const Message*>> m_inThread;
    std::map<std::string, std::pair<Address, int>> m_people;        // By address
};

/// What matches what's typed in the search field (every word somewhere).
bool Matches(const Message &message, const std::vector<std::string> &words) noexcept;

/// @p typed in words, ready for Matches().
std::vector<std::string> SearchWords(const std::string &typed) noexcept;

}

#endif // ML_STORE_H

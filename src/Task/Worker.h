#ifndef ML_WORKER_H
#define ML_WORKER_H

#include <Model/Files.h>
#include <CZ/Services/SVAccounts.h>
#include <CZ/Services/SVIMAP.h>
#include <CZ/Services/SVPOP3.h>
#include <atomic>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace ML
{

/**
 * Keeps the mail of an account up to date, in a thread of its own: does the changes made in Mail
 * in the server, sends messages, downloads new ones, and waits for more (IDLE).
 *
 * It only writes the account's files (see Model/Files.h).
 */
class Worker
{
public:
    /// What the task has to know. Called from the thread.
    struct Event
    {
        enum Kind { NewMail, Sent, NotSent, Problem, Log } kind;
        std::string account;
        std::vector<Message> messages;  // NewMail
        std::string title, text;        // Sent, NotSent: the subject (and why not)
    };
    using OnEvent = std::function<void(Event event)>;

    Worker(const CZ::SVAccount &account, const std::string &password, OnEvent onEvent) noexcept;
    ~Worker() noexcept;

    /// There are changes or requests. Any thread.
    void wake() noexcept;

    const CZ::SVAccount &account() const noexcept { return m_account; }

private:
    void run() noexcept;
    void log(const std::string &text) noexcept;

    /* Both protocols */

    void readRequests() noexcept;
    void sendMessages() noexcept;                   // The ones whose time came
    bool doChanges() noexcept;                      // False: the connection was lost
    bool doChange(Change &change) noexcept;         // Refused, but to be tried again: its `tries` grow
    bool waits(const Change &change, const std::vector<Change> &waiting) const noexcept; // For one of them
    bool service() noexcept;                        // Between steps of something long: what the user is waiting for
    Mailbox *box(const std::string &name) noexcept;
    Mailbox *box(Role role) noexcept;
    Message *find(const Ref &ref) noexcept;
    Ref now(Ref ref) const noexcept;                // Where it is, if it was moved
    void saveIndex(const std::string &box) noexcept;
    void saveBoxes() noexcept;
    void place(const std::string &box, uint32_t uid, const std::string &source, uint32_t flags) noexcept;
    void relocate(const Ref &from, const Ref &to) noexcept;
    void forget(const Ref &ref) noexcept;           // Its files, and from its index
    void download(Message &message, const std::string &source) noexcept;
    void count(const std::string &box) noexcept;
    bool sleep(int ms) noexcept;                    // False: woken

    /* IMAP */

    bool connect() noexcept;
    bool listBoxes() noexcept;
    bool select(const std::string &box) noexcept;
    bool syncAll() noexcept;
    bool syncBox(const std::string &box) noexcept;
    bool fetchWanted() noexcept;
    bool prefetch() noexcept;
    bool lost() const noexcept { return !m_imap.isOpen(); }

    /* POP */

    bool syncPOP() noexcept;

    const CZ::SVAccount m_account;
    const std::string m_password;
    const OnEvent m_onEvent;
    const bool m_pop;
    Files m_files;
    CZ::SVIMAP m_imap;
    std::vector<Mailbox> m_boxes;
    std::map<std::string, std::vector<Message>> m_index;    // By uid
    std::vector<std::pair<Ref, Ref>> m_moved;
    std::string m_selected;
    CZ::SVIMAP::Selected m_selection;

    std::set<std::string> m_dirty;          // Mailboxes to sync, whatever their status says
    std::vector<Ref> m_wanted;              // Messages the user is waiting for
    bool m_listDirty { true }, m_full { true }, m_urgent { false };
    Time m_nextSend { 0 };                  // 0: nothing waits
    Time m_nextTry { 0 };                   // Of the changes the server refused. 0: none
    std::map<std::pair<std::string, std::string>, CZ::SVIMAP::Moved> m_copied; // By change and mailbox: moved, but still to be erased there
    Time m_lastFull { 0 };
    bool m_inService { false };

    int m_wakeFd { -1 };
    std::atomic<bool> m_quit { false };
    std::thread m_thread;
};

}

#endif // ML_WORKER_H

/*
 * cz-mail-task: the mail of the Internet accounts, kept up to date even while Mail isn't running.
 *
 * A task of cz-taskd (installed in its tasks directory). For each account with Mail turned on in
 * System Settings it runs a Worker (a thread): it receives the new messages as they arrive, does in
 * the server what the user did in Mail, and sends messages. New ones are told with desktop
 * notifications (Gazette).
 *
 * It uses the accounts only once the user lets Mail do it (Mail asks: it never does).
 */

#include <Task/Worker.h>
#include <CZ/Core/CZBus.h>
#include <CZ/Core/CZEventSource.h>
#include <CZ/Core/CZTimer.h>
#include <CZ/Core/Utils/CZProcess.h>
#include <CZ/Services/SVNotificationsClient.h>
#include <CZ/Taskd/TDFileMonitor.h>
#include <CZ/Taskd/TDTask.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <mutex>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include <systemd/sd-bus.h>

using namespace CZ;
using namespace ML;

static constexpr const char *AppId { "org.cuarzo.Mail" };
static constexpr size_t MaxNotifications { 4 }; // At once: more are told in one

class MailTask final : public CZObject
{
public:
    explicit MailTask(TDTask &task) noexcept : m_task(task)
    {
        m_eventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        m_events = CZEventSource::Make(m_eventFd, EPOLLIN, CZOwn::Own, [this](int fd, UInt32, CZEventSource*){
            uint64_t n;
            [[maybe_unused]] const ssize_t r { read(fd, &n, sizeof(n)) };
            std::vector<Worker::Event> events;

            {
                const std::lock_guard<std::mutex> lock { m_mutex };
                events.swap(m_queue);
            }

            for (Worker::Event &e : events)
                handle(e);
        });

        m_notifications->onActionInvoked.subscribe(this, [this](UInt32 id, const std::string &action){ actionInvoked(id, action); });
        m_notifications->onClosed.subscribe(this, [this](UInt32 id, SVNotification::CloseReason){ m_shown.erase(id); m_tokens.erase(id); });
        m_notifications->onActivationToken.subscribe(this, [this](UInt32 id, const std::string &token){ m_tokens[id] = token; });
        m_accounts->onChanged.subscribe(this, [this]{ update(); });

        m_update.setCallback([this](CZTimer*){ update(); }); // Again, if a password couldn't be read
    }

    /// Once m_self is set.
    void begin() noexcept { update(); }

    ~MailTask() noexcept
    {
        m_workers.clear(); // Waits for them
    }

    std::weak_ptr<MailTask> m_self;

private:
    struct Entry
    {
        std::unique_ptr<Worker> worker; // None: its password is being read
        std::vector<std::unique_ptr<TDFileMonitor>> monitors;
    };

    static bool Used(const SVAccount &a) noexcept
    {
        return a.type == SVAccount::Type::Mail && a.uses(SVAccount::Mail);
    }

    /// The accounts, or what the user lets Mail do with them, changed.
    void update() noexcept
    {
        const bool allowed { m_accounts->access(AppId) == SVAccounts::Access::Allowed };

        // Turned off, deleted, or with other servers
        for (auto it = m_workers.begin(); it != m_workers.end(); )
        {
            const SVAccount *a { m_accounts->find(it->first) };
            const bool same { a && allowed && Used(*a) && (!it->second.worker || (it->second.worker->account().mail == a->mail)) };
            it = same ? std::next(it) : m_workers.erase(it);
        }

        // Deleted: so is what's here
        std::error_code ec;
        std::vector<std::filesystem::path> gone;

        for (std::filesystem::directory_iterator it { Files::AccountsDir(), ec }, end; !ec && it != end; it.increment(ec))
            if (!m_accounts->find(DecodeFile(it->path().filename().string())))
                gone.push_back(it->path());

        for (const auto &path : gone)
        {
            m_task.log()(CZInfo, "An account was deleted: its mail is too");
            std::filesystem::remove_all(path, ec);
        }

        if (!allowed)
            return;

        for (const SVAccount &a : m_accounts->accounts())
        {
            if (!Used(a) || m_workers.contains(a.id))
                continue;

            m_workers[a.id];
            auto self { m_self };
            m_accounts->password(a.id, AppId, [self, id { a.id }](std::optional<std::string> password){
                if (auto task { self.lock() })
                    task->start(id, password);
            });
        }
    }

    void start(const std::string &id, const std::optional<std::string> &password) noexcept
    {
        const SVAccount *account { m_accounts->find(id) };
        const auto it { m_workers.find(id) };

        if (!account || it == m_workers.end() || it->second.worker)
            return;

        const Files files { id };

        if (!password)
        {
            m_task.log()(CZWarning, "The password of {} can't be read", account->description);
            files.setProblem("Its password couldn’t be read from the keyring.");
            m_workers.erase(it);
            m_update.start(5 * 60 * 1000);
            return;
        }

        m_task.log()(CZInfo, "Account {} ({})", account->description, account->typeName());
        std::error_code ec;

        for (const auto &dir : { files.changesDir(), files.requestsDir() })
        {
            std::filesystem::create_directories(dir, ec);
            it->second.monitors.push_back(std::make_unique<TDFileMonitor>(dir, [this, id](TDFileMonitor*){
                if (const auto w { m_workers.find(id) }; w != m_workers.end() && w->second.worker)
                    w->second.worker->wake();
            }, 20));
        }

        it->second.worker = std::make_unique<Worker>(*account, *password, [this](Worker::Event event){
            {
                const std::lock_guard<std::mutex> lock { m_mutex };
                m_queue.push_back(std::move(event));
            }

            const uint64_t one { 1 };
            [[maybe_unused]] const ssize_t n { write(m_eventFd, &one, sizeof(one)) };
        });
    }

    // Like macOS Mail's swoosh, once the server took the message (Mail may be closed by then).
    // Played by Crystals (org.cuarzo.Crystals PlayInterfaceSound), unless interface sounds are off
    void PlaySentSound() noexcept
    {
        if (!m_bus)
            m_bus = CZBus::GetOrMakeUser();

        if (!m_bus)
            return;

        sd_bus_message *call {};
        int r { sd_bus_message_new_method_call(m_bus->bus(), &call, "org.cuarzo.Crystals", "/org/cuarzo/Crystals",
                                               "org.cuarzo.Crystals", "PlayInterfaceSound") };

        if (r >= 0)
            r = sd_bus_message_set_auto_start(call, false); // Not without Crystals

        if (r >= 0)
            r = sd_bus_message_append(call, "s", "mail-sent");

        if (r >= 0)
            r = sd_bus_call_async(m_bus->bus(), nullptr, call, nullptr, nullptr, 0);

        if (call)
            sd_bus_message_unref(call);

        if (r >= 0)
            sd_bus_flush(m_bus->bus());
    }

    std::shared_ptr<CZBus> m_bus; // Kept: the connection closes with its last reference

    void handle(const Worker::Event &e) noexcept
    {
        const SVAccount *account { m_accounts->find(e.account) };
        const std::string name { account ? account->description : e.account };

        if (e.kind == Worker::Event::Log)
            m_task.log()(CZInfo, "{}: {}", name, e.text);
        else if (e.kind == Worker::Event::Sent)
            PlaySentSound();
        else if (e.kind == Worker::Event::NotSent)
        {
            SVNotification n;
            n.summary = e.title.empty() ? "A message wasn’t sent" : "“" + e.title + "” wasn’t sent";
            n.body = e.text;
            notify(n, "outbox");
        }
        else if (e.kind == Worker::Event::NewMail && Settings::Load().notify)
        {
            if (e.messages.size() > MaxNotifications)
            {
                SVNotification n;
                n.summary = std::to_string(e.messages.size()) + " New Messages";

                for (size_t i = e.messages.size(), shown = 0; i-- > 0 && shown < 3; shown++)
                    n.body += (n.body.empty() ? "" : "\n") + e.messages[i].from.shown() + ": " + e.messages[i].subject;

                return notify(n, "");
            }

            for (const Message &m : e.messages)
            {
                SVNotification n;
                n.summary = m.from.shown();
                n.body = (m.subject.empty() ? "(No Subject)" : m.subject) + (m.preview.empty() ? "" : "\n" + Cut(m.preview, 140));
                n.actions = { { "default", "Show" }, { "read", "Mark as Read" }, { "trash", "Delete" } };
                notify(n, m.key());
            }
        }
    }

    void notify(SVNotification n, const std::string &what) noexcept
    {
        n.appName = "Mail";
        n.appIcon = "internet-mail";
        n.desktopEntry = AppId;

        if (n.actions.empty())
            n.actions = { { "default", "Show" } };

        auto self { m_self };
        m_notifications->send(n, [self, what](UInt32 id){
            if (auto task { self.lock() }; task && id)
                task->m_shown[id] = what;
        });
    }

    void actionInvoked(UInt32 id, const std::string &action) noexcept
    {
        const auto it { m_shown.find(id) };

        if (it == m_shown.end())
            return;

        const std::string key { it->second };
        m_shown.erase(it);

        // From Gazette with the click: Mail's window comes forward (also when it was running)
        std::vector<std::string> env;

        if (const auto token { m_tokens.find(id) }; token != m_tokens.end())
        {
            env.emplace_back("XDG_ACTIVATION_TOKEN=" + token->second);
            m_tokens.erase(token);
        }

        if (action == "default")
        {
            if (key.empty())
                CZProcess::SpawnDetached({ "cz-mail" }, std::move(env));
            else
                CZProcess::SpawnDetached({ "cz-mail", "--show", key }, std::move(env));
            return;
        }

        // account/mailbox/uid
        const auto parts { CZStringUtils::Split(key, '/') };

        if (parts.size() != 3 || !m_accounts->find(parts[0]))
            return;

        const Files files { parts[0] };
        Change change;
        change.id = NewChangeId();
        change.messages = { { DecodeFile(parts[1]), uint32_t(strtoul(parts[2].c_str(), nullptr, 10)) } };

        if (action == "read")
            change.flags = Flag::Seen;
        else if (action == "trash")
        {
            change.kind = Change::Kind::Move;

            for (const Mailbox &m : files.mailboxes())
                if (m.role == Role::Trash)
                    change.box = m.name;

            if (change.box.empty())
                return;
        }
        else
            return;

        files.saveChange(change);
    }

    TDTask &m_task;
    int m_eventFd { -1 };
    std::shared_ptr<CZEventSource> m_events;
    std::mutex m_mutex;
    std::vector<Worker::Event> m_queue;
    CZTimer m_update;
    std::shared_ptr<SVNotificationsClient> m_notifications { SVNotificationsClient::GetOrMake() };
    std::map<UInt32, std::string> m_shown;      // Message::key() ("outbox", or empty), by notification
    std::map<UInt32, std::string> m_tokens;     // Activation tokens for their next action (Gazette)
    std::shared_ptr<SVAccounts> m_accounts { SVAccounts::GetOrMake() };
    std::map<std::string, Entry> m_workers;     // By account
};

static bool Load(TDTask &task)
{
    if (!SVNotificationsClient::GetOrMake())
        return false;

    auto mail { std::make_shared<MailTask>(task) };
    mail->m_self = mail;
    mail->begin();
    task.setData(mail);
    return true;
}

static void Unload(TDTask &)
{
    // MailTask waits for its threads when destroyed (right after this)
}

CZ_TASKD_TASK("org.cuarzo.Mail", "Receives and sends the mail of the Internet accounts", Load, Unload);

#include <App/App.h>
#include <App/Loader.h>
#include <App/MailWindow.h>
#include <CZ/Services/SVAccounts.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKClipboard.h>
#include <CZ/Core/CZBus.h>
#include <CZ/Core/CZEventSource.h>
#include <CZ/Core/CZTimer.h>
#include <CZ/Core/Utils/CZProcess.h>
#include <CZ/Marco/MApp.h>
#include <CZ/Marco/Roles/MAboutWindow.h>
#include <CZ/Heaven/Client/HNClient.h>
#include <systemd/sd-bus.h>
#include <algorithm>
#include <cstdio>
#include <deque>
#include <map>
#include <set>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <unistd.h>

using namespace CZ;
namespace fs = std::filesystem;

namespace ML::App
{

static constexpr const char *BusName { "org.cuarzo.Mail" };
static constexpr const char *BusPath { "/org/cuarzo/Mail" };
static constexpr const char *AppId { "org.cuarzo.Mail" };   // For the Internet accounts
static constexpr size_t MaxUndo { 50 };

/// Something that can be undone.
struct Step
{
    std::string name;
    std::function<void()> undo;
};

static Shown s_data;
static std::deque<Step> s_undo;
static std::unique_ptr<MailWindow> s_window;
static std::unique_ptr<MAboutWindow> s_about;
static std::shared_ptr<CZBus> s_bus;
static sd_bus_slot *s_object { nullptr };
static std::shared_ptr<SVAccounts> s_accounts;
static std::shared_ptr<CZEventSource> s_watch;
static std::unique_ptr<CZTimer> s_reload, s_syncingCheck;
static std::vector<std::string> s_syncing;
static std::set<std::string> s_watched;         // Accounts
static int s_inotify { -1 };
static std::set<std::string> s_failed;          // Changes: sends that couldn't be, told already
static fs::path s_filesDir;                     // What's opened with other apps

Shown &Data() noexcept
{
    return s_data;
}

CZSignal<> &OnChanged() noexcept
{
    static CZSignal<> signal;
    return signal;
}

CZSignal<> &OnSyncingChanged() noexcept
{
    static CZSignal<> signal;
    return signal;
}

CZSignal<const std::string &, const std::string &> &OnProblem() noexcept
{
    static CZSignal<const std::string &, const std::string &> signal;
    return signal;
}

/* -------------------------------------- Internet accounts -------------------------------------- */

static std::vector<std::string> Ids() noexcept
{
    std::vector<std::string> out;

    if (s_accounts && s_accounts->access(AppId) == SVAccounts::Access::Allowed)
        for (const SVAccount &a : s_accounts->accounts())
            if (a.type == SVAccount::Type::Mail && a.uses(SVAccount::Mail))
                out.push_back(a.id);

    return out;
}

static void ReadSyncing() noexcept
{
    auto now { SyncingAccounts() };

    // In case the task is gone without telling
    if (!now.empty())
        s_syncingCheck->start(5000);

    if (now == s_syncing)
        return;

    s_syncing = std::move(now);
    OnSyncingChanged().notify();
}

static void WatchAccount(const std::string &id) noexcept
{
    if (s_inotify < 0 || !s_watched.insert(id).second)
        return;

    std::error_code ec;
    const Files files { id };

    for (const fs::path &dir : { files.dir(), files.dir() / "index", files.changesDir() })
    {
        fs::create_directories(dir, ec);
        inotify_add_watch(s_inotify, dir.c_str(), IN_MOVED_TO | IN_DELETE);
    }
}

/// Reads it again, and tells what went wrong.
static void Reload() noexcept
{
    const auto ids { Ids() };

    for (const std::string &id : ids)
        WatchAccount(id);

    s_data.load(ids);
    OnChanged().notify();

    for (const Store::Account &a : s_data.accounts)
    {
        for (const std::string &text : Files(a.id).takeNotices())
            OnProblem().notify("Something couldn’t be done in “" + AccountName(a.id) + "”.", text);

        for (const Change &c : a.changes)
            if (c.kind == Change::Kind::Send && !c.error.empty() && s_failed.insert(c.id).second)
                OnProblem().notify("A message couldn’t be sent.", c.error + "\n\nIt’s in the Outbox, to be tried again or changed.");
    }
}

/// The task changed something.
static void Watch() noexcept
{
    s_reload = std::make_unique<CZTimer>([](CZTimer*){ Reload(); });
    s_syncingCheck = std::make_unique<CZTimer>([](CZTimer*){ ReadSyncing(); });
    s_inotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);

    if (s_inotify < 0)
        return;

    std::error_code ec;

    if (const auto dir { SyncingDir() }; !dir.empty())
    {
        fs::create_directories(dir, ec);
        inotify_add_watch(s_inotify, dir.c_str(), IN_MOVED_TO | IN_DELETE);
    }

    s_watch = CZEventSource::Make(s_inotify, EPOLLIN, CZOwn::Own, [](int fd, UInt32, CZEventSource*){
        alignas(inotify_event) char buffer[8192];
        bool changed { false }, syncing { false };

        for (ssize_t n; (n = read(fd, buffer, sizeof(buffer))) > 0; )
            for (ssize_t i = 0; i < n; )
            {
                const auto *event { reinterpret_cast<const inotify_event*>(buffer + i) };
                const std::string_view name { event->len ? event->name : "" };
                const bool is { name.ends_with(".syncing") };
                syncing |= is;
                changed |= !is;
                i += ssize_t(sizeof(inotify_event) + event->len);
            }

        if (changed)
            s_reload->start(80);

        if (syncing)
            ReadSyncing();
    });

    ReadSyncing();
}

void Load() noexcept
{
    s_data.settings = Settings::Load();
    s_accounts = SVAccounts::GetOrMake();
    s_accounts->onChanged.subscribe(s_accounts.get(), []{
        AskForAccounts();
        s_reload->start(0);
    });

    Watch();
    s_data.load(Ids());

    for (const std::string &id : Ids())
        WatchAccount(id);

    Refresh();
    s_reload->start(300); // What was refused while it was closed
}

void Unload() noexcept
{
    s_about.reset();
    s_window.reset(); // Saves what's being written
    s_watch.reset();
    s_inotify = -1;
    s_reload.reset();
    s_syncingCheck.reset();
    s_undo.clear();
    s_accounts.reset();
    Loader::Stop();
    std::error_code ec;

    if (!s_filesDir.empty())
        fs::remove_all(s_filesDir, ec);
}

void AskForAccounts() noexcept
{
    static bool asked { false };

    if (asked || !s_accounts || s_accounts->access(AppId) != SVAccounts::Access::Undecided)
        return;

    const auto &accounts { s_accounts->accounts() };

    if (std::none_of(accounts.begin(), accounts.end(), [](const SVAccount &a){ return a.type == SVAccount::Type::Mail && a.uses(SVAccount::Mail); }))
        return;

    asked = true;
    s_accounts->requestAccess(AppId, [](bool){
        if (s_reload)
            s_reload->start(0);
    });
}

bool HasAccounts() noexcept
{
    return !Ids().empty();
}

bool Denied() noexcept
{
    return s_accounts && s_accounts->access(AppId) == SVAccounts::Access::Denied;
}

std::string AccountName(const std::string &id) noexcept
{
    const SVAccount *a { s_accounts ? s_accounts->find(id) : nullptr };
    return !a ? "Mail" : a->description.empty() ? a->email : a->description;
}

Address Sender(const std::string &id) noexcept
{
    const SVAccount *a { s_accounts ? s_accounts->find(id) : nullptr };
    return a ? Address { a->fullName, a->email } : Address {};
}

std::string DefaultAccount() noexcept
{
    if (s_data.account(s_data.settings.account))
        return s_data.settings.account;

    return s_data.accounts.empty() ? "" : s_data.accounts.front().id;
}

bool Syncing(const std::string &account) noexcept
{
    return std::find(s_syncing.begin(), s_syncing.end(), account) != s_syncing.end();
}

void Refresh() noexcept
{
    for (const std::string &id : Ids())
        Files(id).request({ "sync" });
}

void AskMore(const std::string &account, const std::string &box) noexcept
{
    Files(account).request({ "more", box });
}

void AskOpen(const std::string &account, const std::string &box) noexcept
{
    Files(account).request({ "open", box });
}

void AskMessage(const Message &m) noexcept
{
    if (!m.ref.box.starts_with('@'))
        Files(m.account).request({ "message", m.ref.box, std::to_string(m.ref.uid) });
}

/* ------------------------------------------- Changes ------------------------------------------- */

static void Remember(Step step) noexcept
{
    s_undo.push_back(std::move(step));

    if (s_undo.size() > MaxUndo)
        s_undo.pop_front();
}

/// At once: not when the files tell it.
static void ShowNow() noexcept
{
    s_data.load(Ids());
    OnChanged().notify();
}

std::string Do(const std::string &account, Change change, const std::string &source) noexcept
{
    const Files files { account };

    if (change.id.empty())
        change.id = NewChangeId();

    if ((!source.empty() && !WriteFile(files.messagePath({ "@" + change.id, 1 }), source)) || !files.saveChange(change))
    {
        OnProblem().notify("The change couldn’t be saved.", "Check that there’s space in the disk.");
        return {};
    }

    s_reload->start(0);
    return change.id;
}

/// @p keys by account.
static std::map<std::string, std::vector<const Message*>> ByAccount(const std::vector<std::string> &keys) noexcept
{
    std::map<std::string, std::vector<const Message*>> out;

    for (const std::string &key : keys)
        if (const Message *m { s_data.message(key) })
            out[m->account].push_back(m);

    return out;
}

void SetFlags(const std::vector<std::string> &keys, uint32_t flags, bool add, const std::string &name) noexcept
{
    std::vector<std::string> changed;

    for (const auto &[account, messages] : ByAccount(keys))
    {
        Change c;
        c.kind = Change::Kind::Flags;
        c.flags = flags;
        c.add = add;

        for (const Message *m : messages)
            if ((add ? (m->flags & flags) != flags : (m->flags & flags) != 0) && !m->box.starts_with('@'))
            {
                c.messages.push_back(m->ref);
                changed.push_back(m->key());
            }

        if (!c.messages.empty())
            Do(account, std::move(c));
    }

    if (changed.empty())
        return;

    if (!name.empty())
        Remember({ name, [=]{ SetFlags(changed, flags, !add); } });

    ShowNow();
}

void Move(const std::vector<std::string> &keys, const std::function<const Mailbox*(const Message&)> &where, const std::string &name) noexcept
{
    std::map<std::pair<std::string, std::string>, std::vector<Ref>> to;     // By account and mailbox
    std::map<std::string, std::vector<std::string>> before;                 // By where they were

    for (const auto &[account, messages] : ByAccount(keys))
        for (const Message *m : messages)
            if (const Mailbox *box { where(*m) }; box && box->name != m->box && !m->box.starts_with('@'))
            {
                to[{ account, box->name }].push_back(m->ref);
                before[m->box].push_back(m->key());
            }

    if (to.empty())
        return;

    std::vector<std::pair<std::string, std::string>> made; // Account and change

    for (auto &[place, refs] : to)
    {
        Change c;
        c.kind = Change::Kind::Move;
        c.messages = std::move(refs);
        c.box = place.second;

        if (const std::string id { Do(place.first, std::move(c)) }; !id.empty())
            made.emplace_back(place.first, id);
    }

    if (!name.empty())
        Remember({ name, [before, made]{
            bool all { true };

            // Not done yet: it won't be. Else they're moved back
            for (const auto &[account, id] : made)
                all = Files(account).removeChange(id) && all;

            if (!all)
                for (const auto &[box, keys] : before)
                    Move(keys, [&box](const Message &m){ return s_data.mailbox(m.account, box); }, "");

            ShowNow();
        } });

    ShowNow();
}

void Erase(const std::vector<std::string> &keys) noexcept
{
    for (const auto &[account, messages] : ByAccount(keys))
    {
        Change c;
        c.kind = Change::Kind::Erase;

        for (const Message *m : messages)
            if (m->box == "@outbox")
                Files(account).removeChange(m->ref.box.substr(1));
            else
                c.messages.push_back(m->ref);

        if (!c.messages.empty())
            Do(account, std::move(c));
    }

    ShowNow();
}

bool TakeBack(const std::string &key) noexcept
{
    const Message *m { s_data.message(key) };

    if (!m || m->box != "@outbox")
        return false;

    const bool done { Files(m->account).removeChange(m->ref.box.substr(1)) };
    ShowNow();
    return done;
}

bool CanUndo() noexcept { return !s_undo.empty(); }
std::string UndoName() noexcept { return s_undo.empty() ? "Undo" : "Undo " + s_undo.back().name; }

void Undo() noexcept
{
    if (s_undo.empty())
        return;

    const Step step { std::move(s_undo.back()) };
    s_undo.pop_back();
    step.undo();
}

void EditSettings(const std::function<void(Settings&)> &change) noexcept
{
    change(s_data.settings);

    if (!s_data.settings.save())
        fprintf(stderr, "cz-mail: can't save the settings in %s\n", Files::Dir().c_str());

    OnChanged().notify();
}

/* ------------------------------------------- Others ------------------------------------------- */

bool OpenFile(const Attachment &file) noexcept
{
    const std::string type { TypeOf(file.name) }, name { Lower(file.name) };

    // Nothing that would run just by being opened
    for (const char *end : { ".desktop", ".sh", ".appimage", ".run", ".exe", ".msi", ".bat", ".cmd", ".com", ".scr", ".jar", ".py", ".pl", ".rb", ".js", ".vbs", ".ps1", ".bin", ".deb", ".rpm", ".flatpakref" })
        if (name.ends_with(end))
            return false;

    std::error_code ec;

    if (s_filesDir.empty())
    {
        const char *runtime { getenv("XDG_RUNTIME_DIR") };
        s_filesDir = (runtime ? fs::path(runtime) : fs::temp_directory_path(ec)) / ("cz-mail-files-" + std::to_string(getpid()));
    }

    static int n { 0 };
    const fs::path path { s_filesDir / std::to_string(++n) / SafeName(file.name) };

    if (!WriteFile(path, file.data))
        return false;

    CZProcess::SpawnDetached({ "xdg-open", path.string() });
    return true;
}

void Open(const std::string &uri) noexcept
{
    CZProcess::SpawnDetached({ "xdg-open", uri });
}

void Copy(const std::string &text) noexcept
{
    auto app { AKApp::Get() };

    if (!app || !app->clipboard())
        return;

    // The click or the key that asked for it
    const CZInputEvent &button { app->pointer().history().button };
    const CZInputEvent &key { app->keyboard().history().key };
    app->clipboard()->setText(text, key.serial > button.serial ? key : button);
}

MailWindow &Window() noexcept
{
    if (!s_window)
    {
        s_window = std::make_unique<MailWindow>();
        s_window->onMappedChanged.subscribe(s_window.get(), []{
            if (!s_window->mapped())
                WindowClosed();
        });
    }

    return *s_window;
}

void WindowClosed() noexcept
{
    // The accounts are still kept up to date, by cz-taskd
    CZTimer::OneShot(0, [](CZTimer*){
        if (s_window && !s_window->mapped() && !s_window->hasWindows())
            MApp::Get()->exit();
    });
}

void About(const std::string &activationToken) noexcept
{
    if (!s_about)
    {
        s_about = std::make_unique<MAboutWindow>(MAboutWindow::Info {
            .name = "Mail",
            .version = APP_VERSION,
            .description = "Receive, organize and send the email of your accounts, all in one place. It keeps checking for new messages even while it’s closed.",
            .details = {
                { "Developer", "Eduardo Hopperdietzel" },
                { "Contact", "ehopperdietzel@gmail.com", "mailto:ehopperdietzel@gmail.com" },
                { "Source Code", "github.com/CuarzoSoftware/Mail", "https://github.com/CuarzoSoftware/Mail" },
                { "Report a Bug", "Issues on GitHub", "https://github.com/CuarzoSoftware/Mail/issues" },
                { "License", "GNU LGPL 2.1", "https://github.com/CuarzoSoftware/Mail/blob/main/LICENSE" },
                { "Part of", "Cuarzo Desktop", "https://github.com/CuarzoSoftware/Cuarzo" } },
            .copyright = "Copyright © 2026 Eduardo Hopperdietzel",
            .icon = "internet-mail" });
        const auto open { s_about->openUrl };
        s_about->openUrl = [open](const std::string &url){ url.starts_with("mailto:") ? Do(Request::Compose, url) : open(url); }; // Here
    }

    s_about->open(activationToken);
}

std::shared_ptr<HNClientAPI::HNClient> Heaven() noexcept
{
    static std::shared_ptr<HNClientAPI::HNClient> client;
    static bool tried { false };

    if (!tried)
    {
        tried = true;
        client = HNClientAPI::HNClient::GetOrMake();

        if (client)
        {
            client->setName("Mail");

            // How the bar knows which windows are Mail'
            auto app { MApp::Get() };
            client->setPrivateHandle(app->privateHandle());
            app->onPrivateHandleChanged.subscribe(app.get(), []{
                if (auto heaven { Heaven() })
                {
                    heaven->setPrivateHandle(MApp::Get()->privateHandle());
                    heaven->commit();
                }
            });

            // The bar's own "About" and "Settings…" items, in the menu with the app's name
            client->onAbout.subscribe(app.get(), []{ About(Heaven()->activationToken()); });
            client->onSettings.subscribe(app.get(), []{
                if (!Window().mapped())
                    Window().present();

                Window().activate(Heaven()->activationToken());
                Window().command("settings");
            });
            client->onQuit.subscribe(app.get(), []{ MApp::Get()->exit(); });
            client->commit();
        }
    }

    return client;
}

/* ---------------------------------------- Single instance ---------------------------------------- */

void Do(Request request, const std::string &what) noexcept
{
    switch (request)
    {
    case Request::Open:     what.empty() ? Window().present() : Window().openFile(what); break;
    case Request::Show:     Window().present(); Window().reveal(what); break;
    case Request::Compose:  Window().compose(what); break;
    }
}

template <Request R>
static int Method(sd_bus_message *m, void *, sd_bus_error *)
{
    const char *what { nullptr };

    if (sd_bus_message_read(m, "s", &what) < 0)
        return -EINVAL;

    // From the event loop (not inside the bus callback)
    CZTimer::OneShot(0, [what = std::string(what)](CZTimer*){ Do(R, what); });
    return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable MailVTable[] {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Open", "s", "", Method<Request::Open>, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Show", "s", "", Method<Request::Show>, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Compose", "s", "", Method<Request::Compose>, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END
};

void InitBus() noexcept
{
    s_bus = CZBus::GetOrMakeUser();

    if (!s_bus)
        return;

    if (sd_bus_add_object_vtable(s_bus->bus(), &s_object, BusPath, BusName, MailVTable, nullptr) >= 0)
        sd_bus_request_name(s_bus->bus(), BusName, 0);
}

bool AskRunning(Request request, const std::string &what) noexcept
{
    sd_bus *bus { nullptr };

    if (sd_bus_open_user(&bus) < 0)
        return false;

    static constexpr const char *methods[] { "Open", "Show", "Compose" };
    sd_bus_message *call { nullptr };
    sd_bus_error error SD_BUS_ERROR_NULL;
    bool done { sd_bus_message_new_method_call(bus, &call, BusName, BusPath, BusName, methods[int(request)]) >= 0 &&
                sd_bus_message_set_auto_start(call, false) >= 0 };

    done = done && sd_bus_message_append(call, "s", what.c_str()) >= 0 && sd_bus_call(bus, call, 2000000, &error, nullptr) >= 0;

    sd_bus_error_free(&error);
    sd_bus_message_unref(call);
    sd_bus_flush_close_unref(bus);
    return done;
}

}

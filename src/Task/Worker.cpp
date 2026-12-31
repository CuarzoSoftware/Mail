#include <Task/Worker.h>
#include <CZ/Services/SVSMTP.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <algorithm>
#include <cerrno>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

using namespace CZ;
namespace fs = std::filesystem;

namespace ML
{

// What a message has in lists
static constexpr const char *Fields { "FROM SENDER TO CC SUBJECT DATE MESSAGE-ID IN-REPLY-TO REFERENCES CONTENT-TYPE CONTENT-TRANSFER-ENCODING" };
static constexpr size_t TextSize { 6000 };          // Enough for a preview, also after an HTML's styles
static constexpr size_t FetchAtOnce { 40 };
static constexpr int FullSeconds { 5 * 60 };        // Between looks at every mailbox
static constexpr int TryAgain[] { 2, 5, 15, 30 };   // Seconds before each new try of what the server refused
static constexpr uint32_t PrefetchMax { 2 << 20 };  // Bigger ones are downloaded when opened

static uint32_t LimitOf(const Mailbox &m) noexcept
{
    return m.limit ? m.limit : m.role == Role::Junk || m.role == Role::Trash ? 200 : 1000;
}

/// The server's answer has a code (RFC 5530) that says trying again is useless.
static bool ForGood(const std::string &answer) noexcept
{
    const std::string lower { CZStringUtils::Lower(answer) };

    for (const char *code : { "[alreadyexists]", "[cannot]", "[noperm]", "[overquota]" })
        if (lower.starts_with(code))
            return true;

    return false;
}

/// How many of the newest messages are downloaded without opening them.
static size_t PrefetchOf(const Mailbox &m) noexcept
{
    switch (m.role)
    {
    case Role::Inbox:   return 300;
    case Role::Drafts:
    case Role::Sent:    return 60;
    case Role::Junk:
    case Role::Trash:
    case Role::All:     return 0;
    default:            return 30;
    }
}

static uint32_t FlagsOf(const std::vector<std::string> &names) noexcept
{
    uint32_t flags { 0 };

    for (const std::string &name : names)
        for (const auto &[flag, text] : { std::pair { Flag::Seen, "\\seen" }, { Flag::Flagged, "\\flagged" }, { Flag::Answered, "\\answered" }, { Flag::Draft, "\\draft" },
                                          { Flag::Forwarded, "$forwarded" }, { Flag::Junk, "$junk" }, { Flag::NotJunk, "$notjunk" } })
            if (CZStringUtils::Lower(name) == text)
                flags |= flag;

    return flags;
}

static std::string FlagNames(uint32_t flags) noexcept
{
    std::string out;

    for (const auto &[flag, text] : { std::pair { Flag::Seen, "\\Seen" }, { Flag::Flagged, "\\Flagged" }, { Flag::Answered, "\\Answered" }, { Flag::Draft, "\\Draft" },
                                      { Flag::Forwarded, "$Forwarded" }, { Flag::Junk, "$Junk" }, { Flag::NotJunk, "$NotJunk" } })
        if (flags & flag)
            out += (out.empty() ? "" : " ") + std::string(text);

    return out;
}

/* ------------------------------------------- Thread ------------------------------------------- */

Worker::Worker(const SVAccount &account, const std::string &password, OnEvent onEvent) noexcept :
    m_account(account), m_password(password), m_onEvent(std::move(onEvent)),
    m_pop(account.mail.protocol == SVMailSettings::Protocol::POP), m_files(account.id)
{
    m_wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    m_imap.setCancelFlag(&m_quit);
    m_thread = std::thread([this]{ run(); });
}

Worker::~Worker() noexcept
{
    m_quit = true;
    wake();
    m_thread.join();
    close(m_wakeFd);
    SetSyncing(m_account.id, false);
}

void Worker::wake() noexcept
{
    const uint64_t one { 1 };
    [[maybe_unused]] const ssize_t n { write(m_wakeFd, &one, sizeof(one)) };
}

bool Worker::sleep(int ms) noexcept
{
    pollfd fd { m_wakeFd, POLLIN, 0 };
    return poll(&fd, 1, ms) <= 0;
}

void Worker::log(const std::string &text) noexcept
{
    m_onEvent({ Event::Log, m_account.id, {}, {}, text });
}

void Worker::run() noexcept
{
    m_files.returnChanges();
    m_boxes = m_files.mailboxes();
    m_moved = m_files.moved();

    for (const Mailbox &m : m_boxes)
        m_index[m.name] = m_files.index(m.name);

    Time retryAt { 0 };
    int failures { 0 };

    // POP: they're only here
    if (m_pop && m_boxes.empty())
    {
        for (const auto &[name, role] : { std::pair { "Inbox", Role::Inbox }, { "Drafts", Role::Drafts }, { "Sent", Role::Sent },
                                          { "Junk", Role::Junk }, { "Trash", Role::Trash }, { "Archive", Role::Archive } })
        {
            Mailbox m;
            m.name = m.title = name;
            m.role = role;
            m.uidValidity = m.uidNext = 1;
            m_boxes.push_back(std::move(m));
        }

        saveBoxes();
    }

    while (!m_quit)
    {
        uint64_t drained;
        [[maybe_unused]] const ssize_t n { read(m_wakeFd, &drained, sizeof(drained)) };
        readRequests();
        sendMessages();

        const Time now { Now() };
        const auto untilSend { [&]{ return m_nextSend ? std::max<Time>(0, m_nextSend - Now()) : 3600; } };
        const auto untilNext { [&]{ return m_nextTry ? std::min(untilSend(), std::max<Time>(0, m_nextTry - Now())) : untilSend(); } };

        if (m_pop)
        {
            doChanges();

            if (m_full || m_urgent || now >= retryAt)
            {
                m_full = m_urgent = false;
                SetSyncing(m_account.id, true);
                const bool ok { syncPOP() };
                SetSyncing(m_account.id, false);
                failures = ok ? 0 : failures + 1;
                retryAt = Now() + (ok ? FullSeconds : std::min(60 << std::min(failures, 4), 900));
            }

            sleep(int(std::min<Time>(std::max<Time>(1, retryAt - Now()), untilSend()) * 1000));
            continue;
        }

        if (lost())
        {
            if (now < retryAt && !m_urgent)
            {
                sleep(int(std::min<Time>(retryAt - now, untilSend()) * 1000));
                continue;
            }

            m_urgent = false;
            SetSyncing(m_account.id, true);

            if (!connect())
            {
                SetSyncing(m_account.id, false);

                if (m_quit)
                    break;

                failures++;
                const bool login { m_imap.error().kind == SVMailError::Kind::BadLogin };
                retryAt = Now() + (login ? 1800 : std::min(15 << std::min(failures, 6), 600));
                m_files.setProblem(m_imap.error().message);
                log(m_imap.error().message + (m_imap.error().answer.empty() ? "" : " (" + m_imap.error().answer + ")"));
                continue;
            }

            failures = 0;
            m_full = true;
            m_dirty.insert("INBOX");
        }

        m_urgent = false;

        // What the user did or waits for, then what changed, then what they may open next
        bool ok { doChanges() && fetchWanted() };

        if (ok && (m_full || m_listDirty || !m_dirty.empty() || now - m_lastFull >= FullSeconds))
        {
            SetSyncing(m_account.id, true);
            ok = syncAll();

            if (ok)
                m_files.setProblem("");
        }

        SetSyncing(m_account.id, false);
        ok = ok && prefetch();

        if (!ok || m_quit)
        {
            // Lost: once more right away (they close it after a while), then slower
            retryAt = Now() + (failures++ == 0 ? 2 : 30);
            continue;
        }

        if (!m_dirty.empty() || m_full)
            continue;

        const int wait { int(std::clamp<Time>(std::min<Time>(m_lastFull + FullSeconds - Now(), untilNext()), 1, FullSeconds) * 1000) };

        if (!m_imap.has("IDLE"))
        {
            // Asked every minute
            if (sleep(std::min(wait, 60000)))
                m_dirty.insert("INBOX");
            continue;
        }

        if (!select("INBOX"))
            continue;

        switch (m_imap.idle(wait, m_wakeFd))
        {
        case SVIMAP::Idle::Changed:
            m_dirty.insert("INBOX");
            break;
        case SVIMAP::Idle::Failed:
            // It says it can, and doesn't
            if (!lost())
                sleep(std::min(wait, 60000));
            break;
        default:
            failures = 0;
        }
    }

    m_imap.disconnect();
}

void Worker::readRequests() noexcept
{
    for (const auto &words : m_files.takeRequests())
        if (words[0] == "sync")
            m_full = m_urgent = true;
        else if (words[0] == "open" && words.size() == 2)
        {
            if (Mailbox *m { box(words[1]) })
            {
                m_dirty.insert(m->name);

                // Not synced until opened once
                if (m->role == Role::All || m->role == Role::Flagged)
                    m->limit = LimitOf(*m);
            }
        }
        else if (words[0] == "more" && words.size() == 2)
        {
            if (Mailbox *m { box(words[1]) })
            {
                m->limit = LimitOf(*m) + 1000;
                m_dirty.insert(m->name);
            }
        }
        else if (words[0] == "message" && words.size() == 3)
        {
            m_wanted.push_back(now({ words[1], uint32_t(strtoul(words[2].c_str(), nullptr, 10)) }));
            m_urgent = true;
        }
}

bool Worker::service() noexcept
{
    if (m_quit)
        return false;

    // Nothing waits, or it's being done
    if (m_inService || sleep(0))
        return true;

    uint64_t drained;
    [[maybe_unused]] const ssize_t n { read(m_wakeFd, &drained, sizeof(drained)) };
    m_inService = true;
    readRequests();
    sendMessages();
    const bool ok { doChanges() && fetchWanted() };
    m_inService = false;
    return ok;
}

/* -------------------------------------------- Files -------------------------------------------- */

Mailbox *Worker::box(const std::string &name) noexcept
{
    for (Mailbox &m : m_boxes)
        if (m.name == name)
            return &m;

    return nullptr;
}

Mailbox *Worker::box(Role role) noexcept
{
    for (Mailbox &m : m_boxes)
        if (m.role == role)
            return &m;

    return nullptr;
}

Message *Worker::find(const Ref &ref) noexcept
{
    const auto it { m_index.find(ref.box) };

    if (it != m_index.end())
        for (Message &m : it->second)
            if (m.ref.uid == ref.uid)
                return &m;

    return nullptr;
}

Ref Worker::now(Ref ref) const noexcept
{
    for (const auto &[from, to] : m_moved)
        if (from == ref)
            ref = to;

    return ref;
}

void Worker::saveIndex(const std::string &name) noexcept
{
    auto &list { m_index[name] };
    std::sort(list.begin(), list.end(), [](const Message &a, const Message &b){ return a.ref.uid < b.ref.uid; });

    if (!m_files.saveIndex(name, list))
        log("Can't write the messages of " + name);
}

void Worker::saveBoxes() noexcept
{
    if (!m_files.saveMailboxes(m_boxes))
        log("Can't write the mailboxes");
}

void Worker::count(const std::string &name) noexcept
{
    if (Mailbox *m { m_pop ? box(name) : nullptr })
    {
        const auto &list { m_index[name] };
        m->total = uint32_t(list.size());
        m->unseen = uint32_t(std::count_if(list.begin(), list.end(), [](const Message &x){ return !x.has(Flag::Seen); }));
    }
}

void Worker::forget(const Ref &ref) noexcept
{
    std::error_code ec;
    fs::remove(m_files.messagePath(ref), ec);

    if (const auto it { m_index.find(ref.box) }; it != m_index.end())
        std::erase_if(it->second, [&ref](const Message &m){ return m.ref.uid == ref.uid; });
}

void Worker::relocate(const Ref &from, const Ref &to) noexcept
{
    m_moved.emplace_back(from, to);

    if (m_moved.size() > 2000)
        m_moved.erase(m_moved.begin(), m_moved.begin() + 500);
}

void Worker::download(Message &m, const std::string &source) noexcept
{
    m.loaded = WriteFile(m_files.messagePath(m.ref), source);
    m.read(source);
    const Mail mail { Mail::Parse(source) };
    m.attachments = std::any_of(mail.attachments.begin(), mail.attachments.end(), [](const Attachment &a){ return !a.shown; });
}

void Worker::place(const std::string &name, uint32_t uid, const std::string &source, uint32_t flags) noexcept
{
    if (find({ name, uid }))
        return;

    Message m;
    m.account = m_account.id;
    m.ref = { name, uid };
    m.box = name;
    m.flags = flags;
    m.size = uint32_t(source.size());
    m.date = Now();
    download(m, source);
    m_index[name].push_back(std::move(m));
}

/* ------------------------------------------- Sending ------------------------------------------- */

void Worker::sendMessages() noexcept
{
    m_nextSend = 0;

    for (Change c : m_files.changes())
    {
        if (c.kind != Change::Kind::Send || !c.error.empty() || m_quit)
            continue;

        if (c.after > Now())
        {
            m_nextSend = m_nextSend ? std::min(m_nextSend, c.after) : c.after;
            continue;
        }

        // From here on it can't be taken back
        if (!m_files.takeChange(c.id))
            continue;

        std::error_code ec;
        const fs::path taken { m_files.changesDir() / (c.id + ".taken") };
        const std::string source { ReadFile(m_files.messagePath({ "@" + c.id, 1 })) };
        Mail mail { Mail::Parse(source) };
        std::vector<std::string> recipients;

        for (const auto *list : { &mail.to, &mail.cc, &mail.bcc })
            for (const Address &a : *list)
                if (std::find(recipients.begin(), recipients.end(), a.email) == recipients.end())
                    recipients.push_back(a.email);

        // Without Bcc: nobody has to know
        std::string sent { source };

        if (!mail.bcc.empty())
            if (const auto at { source.find("\r\nBcc:") }; at != std::string::npos)
            {
                size_t end { source.find("\r\n", at + 2) };

                while (end != std::string::npos && end + 2 < source.size() && source[end + 2] == ' ')
                    end = source.find("\r\n", end + 2);

                sent.erase(at, end - at);
            }

        const SVMailError error { recipients.empty() ? SVMailError { SVMailError::Kind::Refused, "It has no recipients.", {} }
                                                     : SVSMTP::Send(m_account.mail.outgoing, m_password, mail.from.email, recipients, sent) };

        if (error)
        {
            log("“" + mail.subject + "” wasn't sent: " + error.message);

            if (error.kind == SVMailError::Kind::Network)
            {
                // Later
                c.after = Now() + 60;
                m_nextSend = m_nextSend ? std::min(m_nextSend, c.after) : c.after;
                m_files.saveChange(c);
                fs::remove(taken, ec);
                continue;
            }

            c.error = error.message;
            m_files.saveChange(c);
            fs::remove(taken, ec);
            m_onEvent({ Event::NotSent, m_account.id, {}, mail.subject, error.message });
            continue;
        }

        log("Sent “" + mail.subject + "”");
        m_onEvent({ Event::Sent, m_account.id, {}, mail.subject, {} });

        // Now it only has to be saved in Sent (Gmail does it), so it's never sent twice
        if (c.answers.uid && c.answerFlag)
        {
            Change answered;
            answered.id = NewChangeId();
            answered.messages = { c.answers };
            answered.flags = c.answerFlag;
            m_files.saveChange(answered);
        }

        const Mailbox *box_ { box(Role::Sent) };
        const bool saves { m_account.mail.outgoing.host.ends_with("gmail.com") };
        c.kind = saves || !box_ ? Change::Kind::Erase : Change::Kind::Save;
        c.box = box_ ? box_->name : "";
        c.flags = Flag::Seen;

        if (box_ && saves)
            m_dirty.insert(box_->name);

        m_files.saveChange(c);
        fs::remove(taken, ec);
    }
}

/* ------------------------------------------- Changes ------------------------------------------- */

bool Worker::doChanges() noexcept
{
    std::vector<Change> waiting;
    m_nextTry = 0;

    const auto wait { [&](const Change &c){
        if (c.after > Now())
            m_nextTry = m_nextTry ? std::min(m_nextTry, c.after) : c.after;

        waiting.push_back(c);
    } };

    for (Change &c : m_files.changes())
    {
        if (m_quit)
            return false;

        if (c.kind == Change::Kind::Send || !c.error.empty())
            continue;

        // Refused before, or it depends on one that was
        if (c.after > Now() || waits(c, waiting))
        {
            wait(c);
            continue;
        }

        // In the order they were made: the rest wait for this one
        const int tries { c.tries };

        if (!doChange(c))
            return false;

        if (c.tries != tries)
        {
            // Unless it was undone meanwhile
            if (m_files.change(c.id))
            {
                m_files.saveChange(c);
                wait(c);
            }
            continue;
        }

        if (!c.error.empty())
            continue;

        m_files.saveMoved(m_moved);
        m_files.removeChange(c.id);
        std::erase_if(m_copied, [&c](const auto &copied){ return copied.first.first == c.id; });
    }

    return true;
}

bool Worker::waits(const Change &c, const std::vector<Change> &waiting) const noexcept
{
    const auto ofMailboxes { [](const Change &x){ return x.kind == Change::Kind::Create || x.kind == Change::Kind::Rename || x.kind == Change::Kind::Delete; } };

    for (const Change &w : waiting)
    {
        if (ofMailboxes(c) || ofMailboxes(w))
            return true;

        for (const Ref &r : c.messages)
        {
            // The message it saves
            if (r.box == "@" + w.id)
                return true;

            for (const Ref &o : w.messages)
                if (now(r) == now(o))
                    return true;
        }
    }

    return false;
}

bool Worker::doChange(Change &c) noexcept
{
    std::map<std::string, std::vector<uint32_t>> byBox;

    for (const Ref &r : c.messages)
        if (const Ref ref { now(r) }; !ref.box.starts_with('@') && box(ref.box))
            byBox[ref.box].push_back(ref.uid);

    for (auto &[name, uids] : byBox)
    {
        std::sort(uids.begin(), uids.end());
        uids.erase(std::unique(uids.begin(), uids.end()), uids.end());
    }

    const int tries { c.tries };

    // Refused before: the mailbox is opened again, in case that was why
    if (tries > 0)
        m_selected.clear();

    // It said no: it's tried again later, and after some times things go back to how they are there
    const auto refused { [&](const std::string &what, const std::string &name, bool again = true){
        if (lost() || m_quit)
            return false;

        if (again && tries < int(std::size(TryAgain)) && !ForGood(m_imap.error().answer))
        {
            log(what + ", it will be tried again: " + m_imap.error().message);
            c.tries = tries + 1;
            c.after = Now() + TryAgain[tries];
            return true;
        }

        // If the ones of other mailboxes are tried again, these aren't
        if (c.kind == Change::Kind::Flags || c.kind == Change::Kind::Move || c.kind == Change::Kind::Erase)
            std::erase_if(c.messages, [&](const Ref &r){ return now(r).box == name; });

        log(what + ": " + m_imap.error().message);
        m_files.addNotice(what + ". " + m_imap.error().message);
        m_dirty.insert(name);
        return true;
    } };
    const auto eraseAll { [&]{
        for (auto &[name, uids] : byBox)
        {
            if (!m_pop && (!select(name) || !m_imap.erase(SVIMAP::Set(uids))) && !refused("Messages couldn’t be deleted", name))
                return false;

            if (!m_pop && m_imap.error())
                continue;

            for (const uint32_t uid : uids)
            {
                // The server's copy goes with it
                if (const Message *m { m_pop ? find({ name, uid }) : nullptr }; m && !m->uidl.empty())
                    WriteFile(m_files.dir() / "erase" / EncodeFile(m->uidl), m->uidl);

                forget({ name, uid });
            }

            count(name);
            saveIndex(name);
        }

        saveBoxes();
        return true;
    } };

    switch (c.kind)
    {
    case Change::Kind::Flags:
        for (auto &[name, uids] : byBox)
        {
            if (!m_pop && (!select(name) || !m_imap.store(SVIMAP::Set(uids), c.add, FlagNames(c.flags))))
            {
                if (!refused("Messages couldn’t be marked", name))
                    return false;
                continue;
            }

            for (const uint32_t uid : uids)
                if (Message *m { find({ name, uid }) })
                {
                    const bool was { m->has(Flag::Seen) };
                    m->flags = c.add ? m->flags | c.flags : m->flags & ~c.flags;

                    if (Mailbox *b { box(name) }; b && was != m->has(Flag::Seen))
                        b->unseen = uint32_t(std::max(0, int(b->unseen) + (was ? 1 : -1)));
                }

            count(name);
            saveIndex(name);
        }

        saveBoxes();
        return true;

    case Change::Kind::Move:
    {
        Mailbox *to { box(c.box) };

        if (!to)
            return true;

        for (auto &[name, uids] : byBox)
        {
            if (name == c.box)
                continue;

            SVIMAP::Moved moved;

            if (m_pop)
                for (const uint32_t uid : uids)
                    moved.emplace_back(uid, to->uidNext++);
            else
            {
                const std::pair key { c.id, name };
                const bool selected { select(name) };
                bool done { false }, again { true };

                // Without MOVE they're copied, then erased: never copied twice
                if (const auto copied { m_copied.find(key) }; copied != m_copied.end())
                {
                    moved = copied->second;
                    done = selected && m_imap.erase(SVIMAP::Set(uids));
                }
                else if (selected && !(done = m_imap.move(SVIMAP::Set(uids), c.box, moved)))
                {
                    if (!moved.empty())
                        m_copied[key] = moved;
                    else
                        again = m_imap.has("MOVE") || m_imap.has("UIDPLUS"); // Others don't tell if they were copied
                }

                if (!done)
                {
                    if (!refused("Messages couldn’t be moved to “" + to->title + "”", name, again))
                        return false;
                    continue;
                }
            }

            // It didn't tell where they are now: found by their ids
            if (moved.empty() && select(c.box))
                for (const uint32_t uid : uids)
                    if (const Message *m { find({ name, uid }) }; m && !m->id.empty() && m->id.find_first_of("\"\\\r\n") == std::string::npos)
                        if (std::vector<UInt32> found; m_imap.search("HEADER Message-ID \"" + m->id + "\"", found) && !found.empty())
                            moved.emplace_back(uid, found.back());

            if (!m_pop && lost())
                return false;

            for (const auto &[from, uid] : moved)
            {
                Message *m { find({ name, from }) };
                relocate({ name, from }, { c.box, uid });

                if (!m || find({ c.box, uid }))
                    continue;

                Message copy { *m };
                copy.ref = { c.box, uid };
                copy.box = c.box;
                std::error_code ec;
                fs::create_directories(m_files.messagePath(copy.ref).parent_path(), ec);
                fs::rename(m_files.messagePath({ name, from }), m_files.messagePath(copy.ref), ec);

                if (copy.loaded && ec)
                    copy.loaded = false;

                if (!m_pop)
                    to->unseen += !copy.has(Flag::Seen);

                m_index[c.box].push_back(std::move(copy));
            }

            if (Mailbox *b { box(name) }; b && !m_pop)
                b->unseen -= std::min(b->unseen, uint32_t(std::count_if(uids.begin(), uids.end(), [&](uint32_t uid){ const Message *m { find({ name, uid }) }; return m && !m->has(Flag::Seen); })));

            for (const uint32_t uid : uids)
                forget({ name, uid });

            if (moved.size() < uids.size())
                m_dirty.insert(c.box);

            m_files.saveMoved(m_moved);
            count(name);
            count(c.box);
            saveIndex(c.box);
            saveIndex(name);
        }

        saveBoxes();
        return true;
    }

    case Change::Kind::Erase:
        return eraseAll();

    case Change::Kind::Save:
    {
        const Ref own { "@" + c.id, 1 };
        const std::string source { ReadFile(m_files.messagePath(own)) };
        Mailbox *to { box(c.box) };

        if (source.empty() || !to)
            return true;

        UInt32 uid { 0 };

        if (m_pop)
            uid = to->uidNext++;
        else if (!m_imap.append(c.box, FlagNames(c.flags), source, uid))
        {
            if (!refused("A message couldn’t be saved in “" + to->title + "”", c.box))
                return false;

            if (c.tries != tries)
                return true;

            // It may be the only copy: it stays here
            c.error = "It couldn’t be saved";
            m_files.saveChange(c);
            return true;
        }

        if (uid)
        {
            relocate(own, { c.box, uid });
            place(c.box, uid, source, c.flags);
            m_files.saveMoved(m_moved);
            count(c.box);
            saveIndex(c.box);
        }
        else
            m_dirty.insert(c.box);

        // Now only the draft it replaces has to be erased, so it's never saved twice
        if (!byBox.empty())
        {
            c.kind = Change::Kind::Erase;
            m_files.saveChange(c);
        }

        return eraseAll();
    }

    case Change::Kind::Create:
    {
        const Mailbox *parent { c.box.empty() ? nullptr : box(c.box) };
        std::string name;

        if (m_pop)
        {
            Mailbox m;
            m.title = c.name;
            m.parent = parent ? parent->name : "";
            m.name = (parent ? parent->name + "/" : "") + c.name;
            m.uidValidity = m.uidNext = 1;

            if (!box(m.name))
                m_boxes.push_back(std::move(m));

            saveBoxes();
            return true;
        }

        SVIMAP::Mailbox in;

        if (parent)
            in.name = parent->name;

        m_listDirty = true;
        return m_imap.createMailbox(c.name, parent ? &in : nullptr, m_boxes.empty() ? '/' : m_boxes.front().separator, name) ||
               refused("The mailbox “" + c.name + "” couldn’t be created", "INBOX");
    }

    case Change::Kind::Rename:
    case Change::Kind::Delete:
    {
        Mailbox *m { box(c.box) };

        if (!m)
            return true;

        if (m_pop)
        {
            if (c.kind == Change::Kind::Rename)
                m->title = c.name;
            else
            {
                std::error_code ec;

                for (const Message &message : m_index[c.box])
                    if (!message.uidl.empty())
                        WriteFile(m_files.dir() / "erase" / EncodeFile(message.uidl), message.uidl);

                m_index.erase(c.box);
                fs::remove(m_files.indexPath(c.box), ec);
                fs::remove_all(m_files.dir() / "messages" / EncodeFile(c.box), ec);
                std::erase_if(m_boxes, [&c](const Mailbox &x){ return x.name == c.box; });
            }

            saveBoxes();
            return true;
        }

        m_listDirty = true;

        // Not while it's the one open
        if (m_selected == c.box && !select("INBOX"))
            return refused("The mailbox “" + m->title + "” couldn’t be changed", "INBOX");

        if (c.kind == Change::Kind::Delete)
            return m_imap.deleteMailbox(c.box) || refused("The mailbox “" + m->title + "” couldn’t be deleted", "INBOX");

        SVIMAP::Mailbox in;
        in.name = m->name;
        in.parent = m->parent;
        in.separator = m->separator;
        std::string name;
        return m_imap.renameMailbox(in, c.name, name) || refused("The mailbox “" + m->title + "” couldn’t be renamed", "INBOX");
    }

    case Change::Kind::Send:
        break;
    }

    return true;
}

/* --------------------------------------------- IMAP --------------------------------------------- */

bool Worker::connect() noexcept
{
    m_selected.clear();
    m_listDirty = true;
    return m_imap.connect(m_account.mail.incoming, m_password);
}

bool Worker::select(const std::string &name) noexcept
{
    if (m_selected == name)
        return !lost();

    m_selected.clear();

    if (!m_imap.select(name, m_selection))
        return false;

    m_selected = name;
    return true;
}

bool Worker::listBoxes() noexcept
{
    std::vector<SVIMAP::Mailbox> list;

    if (!m_imap.list(list))
        return false;

    std::vector<Mailbox> now;

    for (const SVIMAP::Mailbox &m : list)
    {
        const Mailbox *was { box(m.name) };
        Mailbox &b { now.emplace_back(was ? *was : Mailbox {}) };
        b.name = m.name;
        b.title = m.title;
        b.parent = m.parent;
        b.role = Role(int(m.role)); // The same ones, in the same order
        b.selectable = m.selectable;
        b.separator = m.separator;
    }

    // Gone
    for (const Mailbox &m : m_boxes)
        if (std::none_of(now.begin(), now.end(), [&m](const Mailbox &o){ return o.name == m.name; }))
        {
            std::error_code ec;
            m_index.erase(m.name);
            fs::remove(m_files.indexPath(m.name), ec);
            fs::remove_all(m_files.dir() / "messages" / EncodeFile(m.name), ec);
        }

    m_boxes = std::move(now);
    m_listDirty = false;
    saveBoxes();

    // The ones everyone expects
    for (const auto &[role, title] : { std::pair { Role::Drafts, "Drafts" }, { Role::Sent, "Sent" }, { Role::Trash, "Trash" }, { Role::Junk, "Junk" } })
        if (!box(role))
        {
            std::string name;

            if (!m_imap.createMailbox(title, nullptr, m_boxes.empty() ? '/' : m_boxes.front().separator, name))
            {
                if (lost())
                    return false;
                continue;
            }

            Mailbox m;
            m.name = name;
            m.title = title;
            m.role = role;
            m.separator = m_boxes.empty() ? '/' : m_boxes.front().separator;
            m_boxes.push_back(std::move(m));
            saveBoxes();
        }

    return true;
}

bool Worker::syncAll() noexcept
{
    const bool full { m_full || m_listDirty || Now() - m_lastFull >= FullSeconds };
    m_full = false;

    if (m_listDirty && !listBoxes())
        return false;

    // The Inbox first, then the ones people look at
    std::vector<std::string> names;

    for (const Role role : { Role::Inbox, Role::Drafts, Role::Sent, Role::None, Role::Archive, Role::Trash, Role::Junk, Role::All, Role::Flagged })
        for (const Mailbox &m : m_boxes)
            if (m.role == role && m.selectable)
                names.push_back(m.name);

    // The one the user opened goes before
    std::stable_partition(names.begin(), names.end(), [this](const std::string &n){ return n == "INBOX" || m_dirty.contains(n); });

    for (const std::string &name : names)
    {
        if (!service())
            return false;

        Mailbox *m { box(name) };

        if (!m)
            continue;

        const bool dirty { m_dirty.erase(name) > 0 };

        // Everything again (Gmail's All Mail): only once opened
        if (!dirty && (!full || ((m->role == Role::All || m->role == Role::Flagged) && !m->limit)))
            continue;

        if (!dirty)
        {
            SVIMAP::Status status;

            // Servers don't like being asked about the one that's open
            if (m_selected == name)
                m_selected.clear();

            if (!m_imap.status(name, status))
            {
                if (lost())
                    return false;
                continue;
            }

            if (status.uidValidity == m->uidValidity && status.uidNext == m->uidNext && status.messages == m->total && status.unseen == m->unseen && status.modSeq == m->modSeq)
                continue;

            m->unseen = status.unseen;
        }

        if (!syncBox(name))
        {
            if (lost() || m_quit)
                return false;

            log(name + ": " + m_imap.error().message);
        }
    }

    if (full)
        m_lastFull = Now();

    return true;
}

bool Worker::syncBox(const std::string &name) noexcept
{
    m_selected.clear(); // Asked again: what it says is needed

    if (!select(name))
        return false;

    const SVIMAP::Selected selected { m_selection };
    Mailbox *m { box(name) };
    auto &list { m_index[name] };

    // Their uids are others
    if (m->uidValidity != selected.uidValidity)
    {
        std::error_code ec;
        list.clear();
        fs::remove_all(m_files.dir() / "messages" / EncodeFile(name), ec);
        m->uidValidity = selected.uidValidity;
        m->uidNext = 0;
    }

    const uint32_t before { m->uidNext };
    std::vector<UInt32> all;

    if (selected.messages > 0 && !m_imap.search("UID 1:*", all))
        return false;

    const size_t limit { LimitOf(*m) };
    const std::vector<UInt32> window(all.size() > limit ? all.end() - long(limit) : all.begin(), all.end());
    m->more = window.size() < all.size();

    // The ones that aren't there anymore
    bool changed { false };

    for (size_t i = list.size(); i-- > 0; )
        if (!std::binary_search(window.begin(), window.end(), list[i].ref.uid))
        {
            forget(Ref { list[i].ref });
            changed = true;
        }

    // What was done with the others elsewhere
    std::vector<UInt32> known, missing;
    std::set<uint32_t> have;

    for (const Message &x : list)
        have.insert(x.ref.uid);

    for (const UInt32 uid : window)
        (have.contains(uid) ? known : missing).push_back(uid);

    if (!known.empty())
    {
        std::map<uint32_t, uint32_t> flags;

        if (!m_imap.fetchFlags(SVIMAP::Set(known), [&flags](UInt32 uid, std::vector<std::string> names){ flags[uid] = FlagsOf(names); }))
            return false;

        for (Message &x : list)
            if (const auto it { flags.find(x.ref.uid) }; it != flags.end() && it->second != x.flags)
            {
                x.flags = it->second;
                changed = true;
            }
    }

    if (changed)
        saveIndex(name);

    // The new ones, from the newest
    std::vector<Message> arrived;

    for (size_t left = missing.size(); left > 0; )
    {
        const size_t from { left > FetchAtOnce ? left - FetchAtOnce : 0 };
        const std::vector<UInt32> some(missing.begin() + long(from), missing.begin() + long(left));
        left = from;
        std::vector<SVIMAP::Message> messages;

        if (!select(name) || !m_imap.fetchMessages(SVIMAP::Set(some), Fields, TextSize, messages))
            return false;

        for (const SVIMAP::Message &in : messages)
        {
            if (find({ name, in.uid }))
                continue;

            Message x;
            x.account = m_account.id;
            x.ref = { name, in.uid };
            x.box = name;
            x.flags = FlagsOf(in.flags);
            x.size = in.size;
            x.attachments = in.attachments;
            x.read(in.header + in.text);

            if (const Time received { ParseDate(in.received) }; received && (x.date == 0 || x.date > received + 86400))
                x.date = received;

            if (before && in.uid >= before && name == "INBOX" && !x.has(Flag::Seen))
                arrived.push_back(x);

            m_index[name].push_back(std::move(x));
        }

        saveIndex(name);

        if (!service() || !(m = box(name)))
            return false;
    }

    m = box(name);
    m->uidNext = std::max(selected.uidNext, all.empty() ? 0 : all.back() + 1);
    m->total = selected.messages;
    m->modSeq = selected.modSeq;

    // All are here: it can be told. Else the server's number stays
    if (!m->more)
    {
        const auto &now { m_index[name] };
        m->unseen = uint32_t(std::count_if(now.begin(), now.end(), [](const Message &x){ return !x.has(Flag::Seen); }));
    }

    saveBoxes();

    if (!missing.empty())
        log(name + ": " + Count(missing.size(), "new message", "new messages"));

    if (!arrived.empty())
    {
        std::sort(arrived.begin(), arrived.end(), [](const Message &a, const Message &b){ return a.ref.uid < b.ref.uid; });
        m_onEvent({ Event::NewMail, m_account.id, std::move(arrived), {}, {} });
    }

    return true;
}

bool Worker::fetchWanted() noexcept
{
    while (!m_wanted.empty())
    {
        const Ref ref { now(m_wanted.front()) };
        m_wanted.erase(m_wanted.begin());
        const Message *m { find(ref) };

        if (!m || m->loaded || m_pop)
            continue;

        std::string source;
        SetSyncing(m_account.id, true);

        if (!select(ref.box) || !m_imap.fetchMessage(ref.uid, source))
        {
            if (lost())
            {
                m_wanted.push_back(ref); // Once it's back
                return false;
            }

            m_dirty.insert(ref.box);
            continue;
        }

        if (Message *x { find(ref) })
        {
            download(*x, source);
            saveIndex(ref.box);
        }
    }

    return true;
}

bool Worker::prefetch() noexcept
{
    const std::vector<Mailbox> boxes { m_boxes };

    for (const Mailbox &m : boxes)
    {
        std::vector<Ref> refs;
        const auto &list { m_index[m.name] };
        const size_t max { PrefetchOf(m) };

        for (size_t i = list.size(); i-- > 0 && list.size() - i <= max; )
            if (!list[i].loaded && list[i].size <= PrefetchMax)
                refs.push_back(list[i].ref);

        int done { 0 };

        for (const Ref &ref : refs)
        {
            if (!service())
                return false;

            // Something more important to do
            if (m_full || !m_dirty.empty())
                break;

            const Message *x { find(ref) };
            std::string source;

            if (!x || x->loaded)
                continue;

            if (!select(ref.box) || !m_imap.fetchMessage(ref.uid, source))
            {
                if (lost())
                    return false;
                continue;
            }

            if (Message *y { find(ref) })
            {
                download(*y, source);

                if (++done % 20 == 0)
                    saveIndex(m.name);
            }
        }

        if (done % 20 != 0)
            saveIndex(m.name);
    }

    return true;
}

/* --------------------------------------------- POP --------------------------------------------- */

bool Worker::syncPOP() noexcept
{
    SVPOP3 pop;
    pop.setCancelFlag(&m_quit);
    std::vector<SVPOP3::Message> messages;
    const auto failed { [&]{
        if (!m_quit)
        {
            m_files.setProblem(pop.error().message);
            log(pop.error().message);
        }
        return false;
    } };

    if (!pop.connect(m_account.mail.incoming, m_password) || !pop.list(messages))
        return failed();

    // Seen before, even if they were deleted here meanwhile
    std::set<std::string> there, seen;
    std::error_code ec;
    const fs::path seenPath { m_files.dir() / "seen" }, eraseDir { m_files.dir() / "erase" };
    const bool first { !fs::exists(seenPath, ec) };

    for (const std::string &line : CZStringUtils::Split(ReadFile(seenPath), '\n'))
        if (!line.empty())
            seen.insert(Unescape(line));

    for (const auto &m : messages)
        there.insert(m.uid);

    std::vector<Message> arrived;
    const auto save { [&]{
        std::string text;

        for (const std::string &uid : seen)
            if (there.contains(uid))
                text += Escape(uid) + "\n";

        count("Inbox");
        saveIndex("Inbox");
        saveBoxes();
        WriteFile(seenPath, text);
    } };

    // The oldest first: they're numbered as they come
    size_t done { 0 };

    for (const auto &in : messages)
    {
        if (m_quit)
            break;

        if (fs::exists(eraseDir / EncodeFile(in.uid), ec))
        {
            pop.erase(in.number);
            continue;
        }

        if (seen.contains(in.uid))
            continue;

        std::string source;

        if (!pop.fetch(in.number, source))
        {
            save();
            return failed();
        }

        Mailbox *inbox { box("Inbox") };
        const uint32_t uid { inbox->uidNext++ };
        place("Inbox", uid, source, 0);

        if (Message *m { find({ "Inbox", uid }) })
        {
            m->uidl = in.uid;
            arrived.push_back(*m);
        }

        seen.insert(in.uid);

        if (++done % 20 == 0)
            save();
    }

    if (done || first)
        save();

    // The ones erased are so once it's said goodbye
    if (pop.disconnect() && !m_quit)
        fs::remove_all(eraseDir, ec);

    m_files.setProblem("");

    if (!arrived.empty())
    {
        log(Count(arrived.size(), "new message", "new messages"));

        // Not every one there was when the account was added
        if (!first)
            m_onEvent({ Event::NewMail, m_account.id, std::move(arrived), {}, {} });
    }

    return true;
}

}

#include <Model/Store.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <algorithm>
#include <chrono>
#include <numeric>
#include <sstream>

using namespace CZ;
namespace fs = std::filesystem;

namespace ML
{

Store::Account *Store::account(const std::string &id) noexcept
{
    for (Account &a : accounts)
        if (a.id == id)
            return &a;

    return nullptr;
}

const Store::Account *Store::account(const std::string &id) const noexcept
{
    return const_cast<Store*>(this)->account(id);
}

const Mailbox *Store::mailbox(const std::string &id, const std::string &name) const noexcept
{
    if (const Account *a { account(id) })
        for (const Mailbox &m : a->mailboxes)
            if (m.name == name)
                return &m;

    return nullptr;
}

const Mailbox *Store::mailbox(const std::string &id, Role role) const noexcept
{
    if (const Account *a { account(id) })
        for (const Mailbox &m : a->mailboxes)
            if (m.role == role)
                return &m;

    return nullptr;
}

const Mailbox *Store::archive(const std::string &id) const noexcept
{
    const Mailbox *m { mailbox(id, Role::Archive) };
    return m ? m : mailbox(id, Role::All);
}

void Store::Apply(Account &account, const Change &c, const Files &files) noexcept
{
    const auto find { [&account](const Ref &ref) -> std::pair<std::vector<Message>*, size_t> {
        for (auto &[box, list] : account.messages)
            for (size_t i = 0; i < list.size(); i++)
                if (list[i].ref == ref)
                    return { &list, i };
        return { nullptr, 0 };
    } };
    const auto mailbox { [&account](const std::string &name) -> Mailbox* {
        for (Mailbox &m : account.mailboxes)
            if (m.name == name)
                return &m;
        return nullptr;
    } };
    const auto unread { [&mailbox](const Message &m, int by){
        if (Mailbox *box { mailbox(m.box) }; box && !m.has(Flag::Seen))
            box->unseen = uint32_t(std::max(0, int(box->unseen) + by));
    } };
    const auto erase { [&](const Ref &ref){
        if (const auto [list, i] { find(ref) }; list)
        {
            unread((*list)[i], -1);
            list->erase(list->begin() + long(i));
        }
    } };

    switch (c.kind)
    {
    case Change::Kind::Flags:
        for (const Ref &ref : c.messages)
            if (const auto [list, i] { find(ref) }; list)
            {
                Message &m { (*list)[i] };
                unread(m, -1);
                m.flags = c.add ? m.flags | c.flags : m.flags & ~c.flags;
                unread(m, 1);
            }
        break;

    case Change::Kind::Move:
        for (const Ref &ref : c.messages)
            if (const auto [list, i] { find(ref) }; list && list != &account.messages[c.box])
            {
                Message m { std::move((*list)[i]) };
                list->erase(list->begin() + long(i));
                unread(m, -1);
                m.box = c.box;
                unread(m, 1);
                account.messages[c.box].push_back(std::move(m));
            }
        break;

    case Change::Kind::Erase:
        for (const Ref &ref : c.messages)
            erase(ref);
        break;

    case Change::Kind::Save:
    case Change::Kind::Send:
    {
        const std::string source { ReadFile(files.messagePath({ "@" + c.id, 1 })) };

        // Done meanwhile
        if (source.empty())
            break;

        for (const Ref &ref : c.messages)
            erase(ref);

        Message m;
        m.account = account.id;
        m.ref = { "@" + c.id, 1 };
        m.box = c.kind == Change::Kind::Send ? "@outbox" : c.box;
        m.flags = Flag::Seen | c.flags;
        m.loaded = true;
        m.size = uint32_t(source.size());
        m.read(source);
        m.attachments = source.find("\r\nContent-Disposition: attachment") != std::string::npos;

        if (c.kind == Change::Kind::Send && !mailbox("@outbox"))
        {
            Mailbox &box { account.mailboxes.emplace_back() };
            box.name = "@outbox";
            box.title = "Outbox";
            box.role = Role::Outbox;
        }

        account.messages[m.box].push_back(std::move(m));
        break;
    }

    case Change::Kind::Create:
    {
        const Mailbox *parent { c.box.empty() ? nullptr : mailbox(c.box) };
        const char separator { parent ? parent->separator : account.mailboxes.empty() ? '/' : account.mailboxes.front().separator };
        Mailbox box;
        box.name = (parent ? parent->name + separator : "") + c.name;
        box.title = c.name;
        box.parent = parent ? parent->name : "";
        box.separator = separator;
        box.selectable = false; // Not yet

        if (!mailbox(box.name))
            account.mailboxes.push_back(std::move(box));
        break;
    }

    case Change::Kind::Rename:
        if (Mailbox *box { mailbox(c.box) })
            box->title = c.name;
        break;

    case Change::Kind::Delete:
        std::erase_if(account.mailboxes, [&c](const Mailbox &m){ return m.name == c.box; });
        account.messages.erase(c.box);
        break;
    }
}

void Store::load(const std::vector<std::string> &ids) noexcept
{
    std::error_code ec;
    accounts.clear();
    std::erase_if(m_cache, [&ids](const auto &c){ return std::find(ids.begin(), ids.end(), c.first) == ids.end(); });

    for (const std::string &id : ids)
    {
        const Files files { id };
        Account &a { accounts.emplace_back() };
        a.id = id;

        // Before what the task did with them: one done meanwhile is applied over itself, not lost
        a.changes = files.changes();
        a.mailboxes = files.mailboxes();
        a.problem = files.problem();
        auto &cache { m_cache[id] };
        std::erase_if(cache, [&a](const auto &c){ return std::none_of(a.mailboxes.begin(), a.mailboxes.end(), [&c](const Mailbox &m){ return m.name == c.first; }); });

        for (const Mailbox &m : a.mailboxes)
        {
            const auto time { fs::last_write_time(files.indexPath(m.name), ec) };

            if (ec)
                continue;

            if (Cached &c { cache[m.name] }; c.time != time || c.recent)
            {
                // Just written: if it's written again right away its time may be the same (clocks
                // tick every few ms), so it's read again the next time
                c.recent = fs::file_time_type::clock::now() - time < std::chrono::milliseconds(100);
                c.messages = files.index(m.name);
                c.time = time;
            }

            a.messages[m.name] = cache[m.name].messages;
        }

        // Messages are told by where they were when the change was made
        std::vector<std::pair<Ref, Ref>> moved { files.moved() };
        const auto now { [&moved](Ref ref){
            for (const auto &[from, to] : moved)
                if (from == ref)
                    ref = to;
            return ref;
        } };

        for (Change &c : a.changes)
        {
            Change current { c };

            for (Ref &ref : current.messages)
                ref = now(ref);

            Apply(a, current, files);
        }
    }

    link();
}

void Store::link() noexcept
{
    m_byKey.clear();
    m_threads.clear();
    m_inThread.clear();
    m_people.clear();

    // Messages that mention the same ones are a conversation
    std::vector<size_t> parent;
    const auto root { [&parent](size_t i){
        while (parent[i] != i)
            i = parent[i] = parent[parent[i]];
        return i;
    } };
    const auto node { [&](const std::string &id){
        const auto [it, added] { m_threads.try_emplace(id, parent.size()) };

        if (added)
            parent.push_back(parent.size());

        return root(it->second);
    } };

    for (Account &a : accounts)
    {
        const Files files { a.id };

        for (auto &[box, list] : a.messages)
            for (const Message &m : list)
            {
                m_byKey[m.key()] = &m;

                if (!m.id.empty())
                {
                    const size_t n { node(m.id) };

                    for (const std::string &id : m.references)
                        parent[node(id)] = root(n);
                }

                const auto mailbox { std::find_if(a.mailboxes.begin(), a.mailboxes.end(), [&box](const Mailbox &b){ return b.name == box; }) };
                const bool sent { mailbox != a.mailboxes.end() && mailbox->role == Role::Sent }, junk { mailbox != a.mailboxes.end() && mailbox->role == Role::Junk };
                const auto person { [this](const Address &p, int weight){
                    if (p.email.find('@') == std::string::npos)
                        return;

                    auto &[address, count] { m_people[CZStringUtils::Lower(p.email)] };
                    count += weight;

                    if (address.email.empty() || (address.name.empty() && !p.name.empty()))
                        address = p;
                } };

                if (junk)
                    continue;

                if (sent)
                    for (const auto *to : { &m.to, &m.cc })
                        for (const Address &p : *to)
                            person(p, 10);
                else if (!StartsWithNoCase(m.from.email, "no-reply") && !StartsWithNoCase(m.from.email, "noreply"))
                    person(m.from, 1);
            }

        // By their names before too, the last ones first (some moved more than once)
        const auto moved { files.moved() };

        for (auto it = moved.rbegin(); it != moved.rend(); it++)
            if (const auto now { m_byKey.find(a.id + "/" + EncodeFile(it->second.box) + "/" + std::to_string(it->second.uid)) }; now != m_byKey.end())
                m_byKey.try_emplace(a.id + "/" + EncodeFile(it->first.box) + "/" + std::to_string(it->first.uid), now->second);
    }

    for (auto &[id, n] : m_threads)
        n = root(n);

    for (const Account &a : accounts)
        for (const auto &[box, list] : a.messages)
            for (const Message &m : list)
                if (!m.id.empty())
                    m_inThread[m_threads[m.id]].push_back(&m);
}

const Message *Store::message(const std::string &key) const noexcept
{
    const auto it { m_byKey.find(key) };
    return it == m_byKey.end() ? nullptr : it->second;
}

size_t Store::conversationOf(const Message &m) const noexcept
{
    const auto it { m.id.empty() ? m_threads.end() : m_threads.find(m.id) };
    return it != m_threads.end() ? it->second : std::hash<std::string>()(m.key()) | (size_t(1) << 63);
}

std::vector<const Message*> Store::conversation(const std::string &key) const noexcept
{
    const Message *m { message(key) };

    if (!m)
        return {};

    const auto it { m_inThread.find(conversationOf(*m)) };

    if (it == m_inThread.end())
        return { m };

    std::vector<const Message*> out { m };

    for (const Message *o : it->second)
    {
        if (o == m)
            continue;

        // The same one in two mailboxes (Gmail's, or sent to oneself)
        if (o->id == m->id)
            continue;

        const Mailbox *box { mailbox(o->account, o->box) };
        const Mailbox *own { mailbox(m->account, m->box) };

        // Thrown away, unless it's the one seen that is
        if (box && box != own && (box->role == Role::Trash || box->role == Role::Junk || box->role == Role::Drafts))
            continue;

        if (std::none_of(out.begin(), out.end(), [o](const Message *x){ return x->id == o->id; }))
            out.push_back(o);
    }

    std::sort(out.begin(), out.end(), [](const Message *a, const Message *b){ return a->date != b->date ? a->date < b->date : a->key() < b->key(); });
    return out;
}

size_t Store::unread(const std::string &id, const Mailbox &mailbox) const noexcept
{
    const Account *a { account(id) };

    if (!a)
        return 0;

    const auto it { a->messages.find(mailbox.name) };
    const size_t here { it == a->messages.end() ? 0 : size_t(std::count_if(it->second.begin(), it->second.end(), [](const Message &m){ return !m.has(Flag::Seen); })) };
    return mailbox.more ? std::max<size_t>(here, mailbox.unseen) : here;
}

std::vector<Address> Store::people(const std::string &typed, size_t max) const noexcept
{
    const std::string query { CZStringUtils::Fold(CZStringUtils::Trim(typed)) };
    std::vector<std::pair<int, Address>> found;

    if (query.empty())
        return {};

    for (const auto &[email, person] : m_people)
    {
        const std::string name { CZStringUtils::Fold(person.first.name) };

        if (email.starts_with(query) || name.starts_with(query) || name.find(" " + query) != std::string::npos)
            found.emplace_back(person.second, person.first);
    }

    std::stable_sort(found.begin(), found.end(), [](const auto &a, const auto &b){ return a.first > b.first; });
    std::vector<Address> out;

    for (size_t i = 0; i < found.size() && i < max; i++)
        out.push_back(std::move(found[i].second));

    return out;
}

std::vector<std::string> SearchWords(const std::string &typed) noexcept
{
    std::vector<std::string> out;
    std::istringstream in { CZStringUtils::Fold(typed) };

    for (std::string word; in >> word; )
        out.push_back(word);

    return out;
}

bool Matches(const Message &m, const std::vector<std::string> &words) noexcept
{
    if (words.empty())
        return true;

    std::string all { m.from.name + "\n" + m.from.email + "\n" + m.subject + "\n" + m.preview };

    for (const auto *list : { &m.to, &m.cc })
        for (const Address &a : *list)
            all += "\n" + a.name + "\n" + a.email;

    all = CZStringUtils::Fold(all);
    return std::all_of(words.begin(), words.end(), [&all](const std::string &w){ return all.find(w) != std::string::npos; });
}

}

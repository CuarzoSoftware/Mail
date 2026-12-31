#include <Model/Files.h>
#include <CZ/Core/Utils/CZPaths.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <unistd.h>

using namespace CZ;
namespace fs = std::filesystem;

namespace ML
{

/* ------------------------------------------- Message ------------------------------------------- */

void Message::read(std::string_view source) noexcept
{
    Mail mail { Mail::Parse(source) };
    from = mail.from.email.empty() ? mail.sender : mail.from;
    to = std::move(mail.to);
    cc = std::move(mail.cc);
    subject = std::move(mail.subject);
    id = std::move(mail.id);
    references = std::move(mail.references);

    if (mail.date)
        date = mail.date;

    if (std::string text { Preview(mail.text) }; !text.empty() || preview.empty())
        preview = std::move(text);
}

static std::string AddressesField(const std::vector<Address> &list) noexcept
{
    std::string out;

    for (size_t i = 0; i < list.size() && i < 50; i++)
        out += (out.empty() ? "" : "\n") + list[i].name + "\n" + list[i].email;

    return Escape(out);
}

static std::vector<Address> ParseAddressesField(const std::string &field) noexcept
{
    std::vector<Address> out;

    if (field.empty())
        return out;

    const auto parts { CZStringUtils::Split(Unescape(field), '\n') };

    for (size_t i = 0; i + 1 < parts.size(); i += 2)
        out.push_back({ parts[i], parts[i + 1] });

    return out;
}

/* -------------------------------------------- Files -------------------------------------------- */

fs::path Files::Dir() noexcept
{
    return CZPaths::Data() / "cz-mail";
}

fs::path Files::AccountsDir() noexcept { return Dir() / "accounts"; }

Files::Files(const std::string &account) noexcept : m_account(account), m_dir(AccountsDir() / EncodeFile(account)) {}

std::string Files::signaturePicture() const noexcept
{
    return ReadFile(m_dir / "signature");
}

bool Files::setSignaturePicture(const std::string &data) const noexcept
{
    std::error_code ec;

    if (!data.empty())
        return WriteFile(m_dir / "signature", data);

    fs::remove(m_dir / "signature", ec);
    return !ec;
}

std::vector<Mailbox> Files::mailboxes() const noexcept
{
    std::vector<Mailbox> out;
    std::istringstream in { ReadFile(m_dir / "mailboxes") };

    for (std::string line; std::getline(in, line); )
    {
        const auto f { CZStringUtils::Split(line, '\t') };

        if (f.size() < 13)
            continue;

        const auto number { [&f](size_t i){ return strtoull(f[i].c_str(), nullptr, 10); } };
        Mailbox m;
        m.name = Unescape(f[0]);
        m.title = Unescape(f[1]);
        m.parent = Unescape(f[2]);
        m.role = Role(number(3));
        m.selectable = f[4] == "1";
        m.separator = char(number(5));
        m.uidValidity = uint32_t(number(6));
        m.uidNext = uint32_t(number(7));
        m.total = uint32_t(number(8));
        m.unseen = uint32_t(number(9));
        m.modSeq = number(10);
        m.limit = uint32_t(number(11));
        m.more = f[12] == "1";
        out.push_back(std::move(m));
    }

    return out;
}

bool Files::saveMailboxes(const std::vector<Mailbox> &mailboxes) const noexcept
{
    std::string out;

    for (const Mailbox &m : mailboxes)
    {
        out += Escape(m.name) + "\t" + Escape(m.title) + "\t" + Escape(m.parent);

        for (const uint64_t n : { uint64_t(m.role), uint64_t(m.selectable), uint64_t(uint8_t(m.separator)), uint64_t(m.uidValidity), uint64_t(m.uidNext),
                                  uint64_t(m.total), uint64_t(m.unseen), m.modSeq, uint64_t(m.limit), uint64_t(m.more) })
            out += "\t" + std::to_string(n);

        out += "\n";
    }

    const fs::path path { m_dir / "mailboxes" };
    return ReadFile(path) == out || WriteFile(path, out);
}

fs::path Files::indexPath(const std::string &box) const noexcept
{
    return m_dir / "index" / EncodeFile(box);
}

std::vector<Message> Files::index(const std::string &box) const noexcept
{
    std::vector<Message> out;
    const std::string text { ReadFile(indexPath(box)) };

    for (size_t i = 0; i < text.size(); )
    {
        const size_t end { std::min(text.find('\n', i), text.size()) };
        const auto f { CZStringUtils::Split(std::string_view(text).substr(i, end - i), '\t') };
        i = end + 1;

        if (f.size() < 15)
            continue;

        Message m;
        m.account = m_account;
        m.box = box;
        m.ref = { box, uint32_t(strtoul(f[0].c_str(), nullptr, 10)) };
        m.flags = uint32_t(strtoul(f[1].c_str(), nullptr, 10));
        m.size = uint32_t(strtoul(f[2].c_str(), nullptr, 10));
        m.date = strtoll(f[3].c_str(), nullptr, 10);
        m.attachments = f[4] == "1";
        m.loaded = f[5] == "1";
        m.from = { Unescape(f[6]), Unescape(f[7]) };
        m.to = ParseAddressesField(f[8]);
        m.cc = ParseAddressesField(f[9]);
        m.subject = Unescape(f[10]);
        m.id = Unescape(f[11]);
        m.preview = Unescape(f[12]);

        if (!f[13].empty())
            m.references = CZStringUtils::Split(Unescape(f[13]), ' ');

        m.uidl = Unescape(f[14]);

        if (m.ref.uid)
            out.push_back(std::move(m));
    }

    return out;
}

bool Files::saveIndex(const std::string &box, const std::vector<Message> &messages) const noexcept
{
    std::string out;

    for (const Message &m : messages)
    {
        std::string references;

        for (const std::string &id : m.references)
            references += (references.empty() ? "" : " ") + id;

        out += std::to_string(m.ref.uid) + "\t" + std::to_string(m.flags) + "\t" + std::to_string(m.size) + "\t" + std::to_string(m.date) + "\t" +
               (m.attachments ? "1" : "0") + "\t" + (m.loaded ? "1" : "0") + "\t" + Escape(m.from.name) + "\t" + Escape(m.from.email) + "\t" +
               AddressesField(m.to) + "\t" + AddressesField(m.cc) + "\t" + Escape(m.subject) + "\t" + Escape(m.id) + "\t" + Escape(m.preview) + "\t" +
               Escape(references) + "\t" + Escape(m.uidl) + "\n";
    }

    return WriteFile(indexPath(box), out);
}

fs::path Files::messagePath(const Ref &ref) const noexcept
{
    if (ref.box.starts_with('@'))
        return changesDir() / (ref.box.substr(1) + ".eml");

    return m_dir / "messages" / EncodeFile(ref.box) / std::to_string(ref.uid);
}

std::vector<std::pair<Ref, Ref>> Files::moved() const noexcept
{
    std::vector<std::pair<Ref, Ref>> out;
    std::istringstream in { ReadFile(m_dir / "moved") };

    for (std::string line; std::getline(in, line); )
        if (const auto f { CZStringUtils::Split(line, '\t') }; f.size() >= 4)
            out.push_back({ { Unescape(f[0]), uint32_t(strtoul(f[1].c_str(), nullptr, 10)) }, { Unescape(f[2]), uint32_t(strtoul(f[3].c_str(), nullptr, 10)) } });

    return out;
}

bool Files::saveMoved(const std::vector<std::pair<Ref, Ref>> &moved) const noexcept
{
    std::string out;

    for (size_t i = moved.size() > 2000 ? moved.size() - 2000 : 0; i < moved.size(); i++)
        out += Escape(moved[i].first.box) + "\t" + std::to_string(moved[i].first.uid) + "\t" + Escape(moved[i].second.box) + "\t" + std::to_string(moved[i].second.uid) + "\n";

    return WriteFile(m_dir / "moved", out);
}

/* ------------------------------------------- Changes ------------------------------------------- */

static constexpr const char *KindNames[] { "flags", "move", "erase", "save", "send", "create", "rename", "delete" };

static Change ParseChange(const std::string &id, const std::string &text) noexcept
{
    Change c;
    c.id = id;
    std::istringstream in { text };

    for (std::string line; std::getline(in, line); )
    {
        const auto eq { line.find('=') };

        if (eq == std::string::npos)
            continue;

        const std::string key { line.substr(0, eq) }, value { Unescape(std::string_view(line).substr(eq + 1)) };
        const auto ref { [&value]{
            const auto space { value.find(' ') };
            return space == std::string::npos ? Ref {} : Ref { value.substr(space + 1), uint32_t(strtoul(value.c_str(), nullptr, 10)) };
        } };

        if (key == "kind")
        {
            for (size_t i = 0; i < std::size(KindNames); i++)
                if (value == KindNames[i])
                    c.kind = Change::Kind(i);
        }
        else if (key == "message")      c.messages.push_back(ref());
        else if (key == "box")          c.box = value;
        else if (key == "name")         c.name = value;
        else if (key == "flags")        c.flags = uint32_t(strtoul(value.c_str(), nullptr, 10));
        else if (key == "add")          c.add = value == "1";
        else if (key == "after")        c.after = strtoll(value.c_str(), nullptr, 10);
        else if (key == "tries")        c.tries = int(strtol(value.c_str(), nullptr, 10));
        else if (key == "error")        c.error = value;
        else if (key == "answers")      c.answers = ref();
        else if (key == "answer-flag")  c.answerFlag = uint32_t(strtoul(value.c_str(), nullptr, 10));
    }

    return c;
}

std::vector<Change> Files::changes() const noexcept
{
    std::vector<Change> out;
    std::error_code ec;

    for (fs::directory_iterator it { changesDir(), ec }, end; !ec && it != end; it.increment(ec))
    {
        std::string name { it->path().filename().string() };

        // "x.taken": being done
        if (name.starts_with('.') || name.ends_with(".eml"))
            continue;

        const std::string text { ReadFile(it->path()) };

        if (name.ends_with(".taken"))
            name.resize(name.size() - 6);

        if (!text.empty())
            out.push_back(ParseChange(name, text));
    }

    std::sort(out.begin(), out.end(), [](const Change &a, const Change &b){ return a.id < b.id; });
    return out;
}

std::optional<Change> Files::change(const std::string &id) const noexcept
{
    const std::string text { ReadFile(changesDir() / id) };
    return text.empty() ? std::nullopt : std::optional(ParseChange(id, text));
}

bool Files::saveChange(const Change &c) const noexcept
{
    const auto ref { [](const Ref &r){ return std::to_string(r.uid) + " " + Escape(r.box); } };
    std::string out { std::string("kind=") + KindNames[size_t(c.kind)] + "\n" };

    for (const Ref &r : c.messages)
        out += "message=" + ref(r) + "\n";

    out += "box=" + Escape(c.box) + "\nname=" + Escape(c.name) + "\nflags=" + std::to_string(c.flags) + "\nadd=" + (c.add ? "1" : "0") + "\nafter=" + std::to_string(c.after) + "\n";

    if (c.tries > 0)
        out += "tries=" + std::to_string(c.tries) + "\n";

    if (!c.error.empty())
        out += "error=" + Escape(c.error) + "\n";

    if (c.answers.uid)
        out += "answers=" + ref(c.answers) + "\nanswer-flag=" + std::to_string(c.answerFlag) + "\n";

    return WriteFile(changesDir() / c.id, out);
}

bool Files::removeChange(const std::string &id) const noexcept
{
    std::error_code ec;
    const bool taken { fs::remove(changesDir() / (id + ".taken"), ec) };
    const bool there { fs::remove(changesDir() / id, ec) };

    if (taken || there)
        fs::remove(changesDir() / (id + ".eml"), ec);

    return taken || there;
}

bool Files::takeChange(const std::string &id) const noexcept
{
    return ::rename((changesDir() / id).c_str(), (changesDir() / (id + ".taken")).c_str()) == 0;
}

void Files::returnChanges() const noexcept
{
    std::error_code ec;
    std::vector<fs::path> taken;

    for (fs::directory_iterator it { changesDir(), ec }, end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".taken")
            taken.push_back(it->path());

    for (const fs::path &path : taken)
        ::rename(path.c_str(), fs::path(path).replace_extension().c_str());
}

std::string NewChangeId() noexcept
{
    static std::atomic<unsigned> serial { 0 };
    const auto ms { std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count() };
    char text[64];
    snprintf(text, sizeof(text), "%015lld-%04u-%d", static_cast<long long>(ms), serial++ % 10000, int(getpid()));
    return text;
}

/* ------------------------------------------- Requests ------------------------------------------- */

void Files::request(const std::vector<std::string> &words) const noexcept
{
    std::string name, text;

    for (const std::string &word : words)
    {
        name += (name.empty() ? "" : " ") + EncodeFile(word);
        text += Escape(word) + "\n";
    }

    // The same one twice is one
    WriteFile(requestsDir() / name, text);
}

std::vector<std::vector<std::string>> Files::takeRequests() const noexcept
{
    std::vector<std::vector<std::string>> out;
    std::vector<fs::path> files;
    std::error_code ec;

    for (fs::directory_iterator it { requestsDir(), ec }, end; !ec && it != end; it.increment(ec))
        if (!it->path().filename().string().starts_with('.'))
            files.push_back(it->path());

    for (const fs::path &path : files)
    {
        std::vector<std::string> words;

        for (const std::string &word : CZStringUtils::Split(ReadFile(path), '\n'))
            if (!word.empty())
                words.push_back(Unescape(word));

        fs::remove(path, ec);

        if (!words.empty())
            out.push_back(std::move(words));
    }

    return out;
}

std::string Files::problem() const noexcept
{
    return CZStringUtils::Trim(ReadFile(m_dir / "state"));
}

void Files::setProblem(const std::string &text) const noexcept
{
    if (text != problem())
        WriteFile(m_dir / "state", text + "\n");
}

void Files::addNotice(const std::string &text) const noexcept
{
    WriteFile(m_dir / "notices", ReadFile(m_dir / "notices") + Escape(text) + "\n");
}

std::vector<std::string> Files::takeNotices() const noexcept
{
    std::vector<std::string> out;
    std::error_code ec;

    for (const std::string &line : CZStringUtils::Split(ReadFile(m_dir / "notices"), '\n'))
        if (!line.empty())
            out.push_back(Unescape(line));

    if (!out.empty())
        fs::remove(m_dir / "notices", ec);

    return out;
}

/* ------------------------------------------- Syncing ------------------------------------------- */

fs::path SyncingDir() noexcept
{
    const fs::path runtime { CZPaths::Runtime() };
    return runtime.empty() ? runtime : runtime / "cz-mail";
}

void SetSyncing(const std::string &account, bool syncing) noexcept
{
    const fs::path dir { SyncingDir() };
    std::error_code ec;

    if (dir.empty())
        return;

    const fs::path path { dir / EncodeFile(account) };

    if (syncing)
        WriteFile(path, std::to_string(getpid()));
    else
        fs::remove(path, ec);
}

std::vector<std::string> SyncingAccounts() noexcept
{
    std::vector<std::string> out;
    std::error_code ec;

    for (fs::directory_iterator it { SyncingDir(), ec }, end; !ec && it != end; it.increment(ec))
    {
        const std::string name { it->path().filename().string() };

        // The task may be gone without telling
        if (!name.starts_with('.') && fs::exists("/proc/" + CZStringUtils::Trim(ReadFile(it->path())), ec))
            out.push_back(DecodeFile(name));
    }

    return out;
}

/* ------------------------------------------- Settings ------------------------------------------- */

Settings Settings::Load() noexcept
{
    Settings s;
    std::istringstream in { ReadFile(Files::Dir() / "settings.conf") };

    for (std::string line; std::getline(in, line); )
    {
        const auto eq { line.find('=') };

        if (eq == std::string::npos)
            continue;

        const std::string key { line.substr(0, eq) }, value { Unescape(std::string_view(line).substr(eq + 1)) };

        if (key == "load-remote")       s.loadRemote = value == "true";
        else if (key == "remote-asked") s.remoteAsked = value == "true";
        else if (key == "undo-seconds") s.undoSeconds = std::clamp(atoi(value.c_str()), 0, 60);
        else if (key == "notify")       s.notify = value == "true";
        else if (key == "signature")    s.signature = value;
        else if (key == "account")      s.account = value;
        else if (key == "format-bar")   s.formatBar = value == "true";
        else if (key == "organize")     s.organize = value == "true";
        else if (key == "pictures")     s.pictures = PictureQuality(std::clamp(atoi(value.c_str()), 0, 3));
        else if (key == "collapsed")    s.collapsed.push_back(value);
    }

    return s;
}

bool Settings::save() const noexcept
{
    const auto text { [](bool b){ return b ? "true" : "false"; } };
    std::string out { std::string("# Cuarzo Mail\nload-remote=") + text(loadRemote) + "\nremote-asked=" + text(remoteAsked) + "\nundo-seconds=" + std::to_string(undoSeconds) + "\nnotify=" + text(notify) +
                      "\nsignature=" + Escape(signature) + "\naccount=" + Escape(account) + "\nformat-bar=" + text(formatBar) + "\norganize=" + text(organize) + "\npictures=" + std::to_string(int(pictures)) + "\n" };

    for (const std::string &key : collapsed)
        out += "collapsed=" + Escape(key) + "\n";

    return WriteFile(Files::Dir() / "settings.conf", out);
}

}

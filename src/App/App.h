#ifndef ML_APP_H
#define ML_APP_H

#include <Model/Store.h>
#include <CZ/Core/CZSignal.h>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace CZ::HNClientAPI { class HNClient; }

namespace ML
{

class MailWindow;

/// The app: the accounts' mail (kept up to date by the task, see Model/Files.h), and its window.
namespace App
{
    struct Shown : Store { Settings settings; };

    /// What's shown.
    Shown &Data() noexcept;

    void Load() noexcept;

    /// Frees the windows and what follows the files, before the app (MApp) is.
    void Unload() noexcept;

    /* Internet accounts */

    /// Asks the user to let Mail use them, if there's any with Mail on (once: see SVAccounts).
    void AskForAccounts() noexcept;

    /// There are accounts with Mail on, and it may use them.
    bool HasAccounts() noexcept;
    bool Denied() noexcept;

    std::string AccountName(const std::string &account) noexcept;

    /// Who messages of @p account are from.
    Address Sender(const std::string &account) noexcept;

    /// The one new messages are from (empty: there's none).
    std::string DefaultAccount() noexcept;

    bool Syncing(const std::string &account) noexcept;
    CZ::CZSignal<> &OnSyncingChanged() noexcept;

    /// Something couldn't be done: told to the user (a title and the details).
    CZ::CZSignal<const std::string &, const std::string &> &OnProblem() noexcept;

    /// Asks the task to look for new mail, older messages of a mailbox, what it has, or a message whole.
    void Refresh() noexcept;
    void AskMore(const std::string &account, const std::string &box) noexcept;
    void AskOpen(const std::string &account, const std::string &box) noexcept;
    void AskMessage(const Message &message) noexcept;

    /* Changes: saved for the task to do them, and shown at once (OnChanged()) */

    /// Adds or removes @p flags. Undoable if it has a @p name ("Flag").
    void SetFlags(const std::vector<std::string> &keys, uint32_t flags, bool add, const std::string &name = {}) noexcept;

    /// Moves them to the mailbox each one's account has for @p where.
    void Move(const std::vector<std::string> &keys, const std::function<const Mailbox*(const Message &message)> &where, const std::string &name) noexcept;

    /// For good (the ones waiting to be sent aren't).
    void Erase(const std::vector<std::string> &keys) noexcept;

    /// Writes @p source (if any) and @p change. Its id, empty if it couldn't be.
    std::string Do(const std::string &account, Change change, const std::string &source = {}) noexcept;

    /// The message waiting to be sent @p key won't be. False: it's been sent already.
    bool TakeBack(const std::string &key) noexcept;

    bool CanUndo() noexcept;
    std::string UndoName() noexcept;
    void Undo() noexcept;

    void EditSettings(const std::function<void(Settings &settings)> &change) noexcept;

    /// The mail changed: views show it again.
    CZ::CZSignal<> &OnChanged() noexcept;

    /* Others */

    void Open(const std::string &uri) noexcept;
    void Copy(const std::string &text) noexcept;

    /// Opens a file of a message with its app (a copy of it). False: it's one that could do harm.
    bool OpenFile(const Attachment &file) noexcept;

    /// The window (made on first use).
    MailWindow &Window() noexcept;

    /// Quits once no window is left.
    void WindowClosed() noexcept;

    /// The menu bar's connection (Heaven), nullptr: no menu bar.
    std::shared_ptr<CZ::HNClientAPI::HNClient> Heaven() noexcept;

    /// Shows what the app is (the bar's "About" item).
    void About(const std::string &activationToken = {}) noexcept;

    /// Owns `org.cuarzo.Mail` on the session bus, so launching it again shows this one (see main()).
    void InitBus() noexcept;

    /// What another launch can ask for: Open (a message file, or nothing), Show (Message::key()), Compose (a mailto: link, or nothing).
    enum class Request { Open, Show, Compose };

    /// Asks the instance already running to do it. False: none runs.
    bool AskRunning(Request request, const std::string &what = {}) noexcept;
    void Do(Request request, const std::string &what) noexcept;
}

}

#endif // ML_APP_H

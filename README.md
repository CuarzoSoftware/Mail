# Mail

Mail for the [Cuarzo](https://github.com/CuarzoSoftware/Cuarzo) desktop, modeled after macOS
Ventura's Mail. Made with Kay and Marco. Its [Taskd](https://github.com/CuarzoSoftware/Taskd) task
gets new messages, tells about them and sends yours, even while it's closed.

## What it does

- **Accounts** (IMAP or POP), added in System Settings › Internet Accounts: usually the address and
  the password are enough, as their servers are found. Each has its mailboxes in the sidebar, and
  the favorites (All Inboxes, Flagged, Drafts, Sent) join the ones of all the accounts.
- **Conversations**: a message is shown with its answers, also the ones in Sent. They can be turned off.
- **Messages** as text or HTML, drawn by WebKit as a browser would (their scripts never run), with their pictures (also the attached ones) and attachments. The pictures of the web aren't
  loaded unless asked (they tell the sender that the message was read), or always if chosen in the
  settings.
- **Styles** in what's written: fonts, sizes, colors, bold, italic…, alignment, lists, indentation and
  pictures in the text (attached, dropped or pasted). Sent as HTML and as plain text; only as the latter
  if it has no styles.
- **Writing**: new messages, replies and forwards, with the addresses completed, several From
  addresses, attachments (dropped too), a signature (with an image for each account) and drafts, kept in the server. Sending can be undone
  for some seconds.
- **Image quality**: the pictures added to a message can be sent smaller. The draft keeps them as they are.
- **Organizing**: flags, unread, archive, junk, trash, and dragging messages to other mailboxes, also of
  other accounts. Mailboxes can be added, renamed and deleted. All but deleting for good can be undone (Ctrl + Z).
- **Search** (Ctrl + F), and showing only the unread ones.
- **Notifications** of new messages, to be shown, marked as read or deleted from them.

Its menus are in the global menu bar (Heaven), with Mail's shortcuts (⌘ is Ctrl): Ctrl + N for a new
message, Ctrl + R to reply, Ctrl + Shift + R to reply to all, Ctrl + Shift + F to forward,
Ctrl + Shift + D to send, Ctrl + Shift + U for unread, Ctrl + Shift + L for the flag.

## Internet accounts

The first time there's a mail account, Mail asks to use the accounts (System Settings shows the
question, and can change the answer later). Once allowed, the task `cz-mail-task.so`, run by
`cz-taskd`, keeps each account up to date.

Mail itself never uses the mail servers: it reads what the task keeps, and leaves its changes there to be
done. So everything downloaded can be seen and changed offline, and what's sent waits in the Outbox. Things
to know:

- Google, iCloud, Yahoo and others need an app password (made in their web page) instead of the
  account's one. Accounts that only allow signing in with a web page (Outlook.com) aren't supported.
- POP accounts only have an inbox in the server: their other mailboxes are in this computer.
  Their messages are left in the server until they're erased from the Trash.
- Search looks at what's in this computer.

## Files

In `$XDG_DATA_HOME/cz-mail/` (`src/Model/Files.h` tells all of it):

- `settings.conf`: the settings.
- `accounts/<account>/`: its mailboxes, the messages (as they were sent) and the changes to do.

The code: `src/Model/Mime.h` (reading and writing messages), `src/Model/Rich.h` (text with
styles, from and to HTML), `src/Model/Store.h` (what's shown: the
server's, with the changes over it), `src/Task/Worker.h` (an account's thread), `src/App/BodyView.h`
(the text of a message, a web page).

## Building

Mail is built with the Cuarzo tree (`subprojects/cz-mail`, option `with_mail`, which also builds
Taskd). The app can be left out (option `app`: the task alone).

It shows the messages with Kay's web view (`cz-kay-webview`), which needs the WebKit of
[cz-webkit](https://github.com/CuarzoSoftware/WebKit), built before.

```bash
$ cz-mail
$ cz-mail mailto:someone@example.org    # Writes to someone
$ cz-mail message.eml                   # Shows a message of a file
$ cz-mail --compose                     # A new message
```

Only one instance runs: launching it again shows the window of the one running.

For tests, `MAIL_COMMANDS` runs commands (by id, see `MailWindow::addCommands()`) a second apart, and
`meson test` checks the messages and what's kept of them (`tests/model-tests.cpp`).

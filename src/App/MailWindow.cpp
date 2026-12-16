#include <App/MailWindow.h>
#include <App/App.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKScene.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/AK/Nodes/AKCoreTextEditor.h>
#include <CZ/AK/Nodes/AKFormRow.h>
#include <CZ/AK/Nodes/AKFormSection.h>
#include <CZ/AK/Nodes/AKSwitch.h>
#include <CZ/Heaven/Client/HNAction.h>
#include <CZ/Heaven/Client/HNClient.h>
#include <CZ/Heaven/Client/HNDivider.h>
#include <CZ/Heaven/Client/HNMenu.h>
#include <CZ/Heaven/Client/HNToggle.h>
#include <CZ/Heaven/Client/HNTopbar.h>
#include <CZ/Marco/Nodes/MMenuAction.h>
#include <CZ/Marco/Nodes/MPopUpButton.h>
#include <CZ/Core/Events/CZKeyboardKeyEvent.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/Core/Events/CZWindowStateEvent.h>
#include <CZ/Core/Utils/CZProcess.h>
#include <linux/input-event-codes.h>
#include <algorithm>
#include <unordered_map>

using namespace CZ;
using namespace CZ::HNClientAPI;
namespace fs = std::filesystem;

namespace ML
{

static constexpr float HeaderHeight { 52.f };

// Of the three columns. With less room than they have, the list and then the sidebar shrink
static constexpr float SidebarWidth { 210.f }, SidebarMin { 150.f }, SidebarMax { 340.f };
static constexpr float ColumnWidth { 310.f }, ColumnMin { 220.f }, ColumnMax { 520.f };
static constexpr float ViewerMin { 470.f };
static constexpr size_t MaxSeparate { 8 }; // Opened at once

// What a shortcut's last part is ("N", "1", "←"...)
static uint32_t KeyOf(const std::string &key) noexcept
{
    static const uint32_t letters[] { KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M,
                                      KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z };

    if (key.size() == 1)
    {
        const char c { key[0] };

        if (c >= 'A' && c <= 'Z')
            return letters[c - 'A'];

        if (c >= '1' && c <= '9')
            return KEY_1 + uint32_t(c - '1');

        if (c == '0')
            return KEY_0;
    }

    static const std::pair<const char*, uint32_t> named[] {
        { "⌫", KEY_BACKSPACE }, { "+", KEY_EQUAL }, { "-", KEY_MINUS }, { "[", KEY_LEFTBRACE }, { "]", KEY_RIGHTBRACE }, { "\\", KEY_BACKSLASH }, { ",", KEY_COMMA }, { "←", KEY_LEFT }, { "→", KEY_RIGHT }, { "↑", KEY_UP }, { "↓", KEY_DOWN }, { "Esc", KEY_ESC } };

    for (const auto &[name, code] : named)
        if (key == name)
            return code;

    return 0;
}

static const char *IconOf(Role role) noexcept
{
    switch (role)
    {
    case Role::Inbox:   return "inbox";
    case Role::Drafts:  return "description";
    case Role::Sent:    return "send";
    case Role::Junk:    return "report";
    case Role::Trash:   return "delete";
    case Role::Archive: return "archive";
    case Role::All:     return "all_inbox";
    case Role::Flagged: return "flag";
    case Role::Outbox:  return "outbox";
    default:            return "folder";
    }
}

MailWindow::Place MailWindow::Place::From(const std::string &key) noexcept
{
    if (key.starts_with('@'))
        return { Role(std::clamp(atoi(key.c_str() + 1), 0, int(Role::Outbox))), {}, {} };

    const size_t slash { std::min(key.find('/'), key.size()) };
    return { Role::None, key.substr(0, slash), key.substr(std::min(slash + 1, key.size())) };
}

/* ------------------------------------------- Window ------------------------------------------- */

MailWindow::MailWindow() noexcept
{
    setTitle("Mail");
    setColor(CZAdaptiveColor(0)); // Transparent: the sidebar shows the background blur
    layout().setFlexDirection(YGFlexDirectionRow);
    layout().setWidth(1120.f);
    layout().setHeight(700.f);
    setMinSize(SkISize::Make(int(SidebarMin + ColumnMin + ViewerMin) + 1, 400));

    buildLayout();

    App::OnChanged().subscribe(this, [this]{ reload(); });
    App::OnSyncingChanged().subscribe(this, [this]{
        for (auto &[account, spinner] : m_spinners)
        {
            const bool syncing { App::Syncing(account) };
            spinner->setVisible(syncing);
            syncing ? spinner->start() : spinner->stop();
        }
        updateStatus();
    });
    App::OnProblem().subscribe(this, [this](const std::string &title, const std::string &text){
        later([=, this]{ tell(title, text); });
    });

    // The menu bar's: shown while it's the active window
    onStatesChanged.subscribe(this, [this](const auto &){
        if (states().has(CZWinActivated) && m_topbar)
            if (auto heaven { App::Heaven() })
            {
                updateMenuBar();
                heaven->setActiveTopbar(m_topbar.get());
                heaven->commit();
            }
    });

    // While it can be taken back
    m_undoTimer.setCallback([this](CZTimer*){
        m_sentChange.clear();
        m_undoBox.setVisible(false);
        updateMenuBar();
    });

    // Near its end: older ones
    m_moreTimer.setCallback([this](CZTimer*){
        if (!m_list.contentHidden(CZEdgeBottom) || -m_list.offsetY() + float(m_list.worldRect().height()) > float(m_list.itemCount()) * MessageList::RowHeight - 600.f)
            for (const auto &[account, box] : boxesOf(m_place))
                if (box->more && !App::Syncing(account->id))
                    App::AskMore(account->id, box->name);
    });

    addCommands();
    buildMenuBar();
    reload();
    setKeyboardFocus(true);
}

MailWindow::~MailWindow() noexcept
{
    // What's being written isn't lost
    for (auto &composer : m_composers)
    {
        composer->onClosed = {};

        if (composer->edited())
            composer->save();
    }

    m_composers.clear();
    m_windows.clear();
    m_spinners.clear();
    m_counts.clear();
    m_sectionButtons.clear();
    m_tools.clear();
    m_gaps.clear();
}

void MailWindow::buildLayout() noexcept
{
    sidebar.setWidthRange(SidebarMin, SidebarMax);
    sidebar.setWidth(SidebarWidth);
    sidebar.layout().setFlexShrink(1.f);
    sidebar.header.layout().setHeight(HeaderHeight);
    sidebar.header.layout().setPadding(YGEdgeLeft, 16.f);
    sidebar.content.layout().setFlex(1.f);
    m_mailboxes.layout().setFlex(1.f);
    m_mailboxes.onSelectionChanged.subscribe(this, [this](AKSidebarItem *item){
        if (item && !m_reloading)
            later([this, key { item->id }]{
                setKeyboardFocus(true);
                go(Place::From(key));
            });
    });

    m_undoBox.setVisible(false);
    m_undoBox.layout().setFlexShrink(0.f);
    m_undoBox.layout().setPadding(YGEdgeAll, 10.f);
    m_undoBox.layout().setJustifyContent(YGJustifyCenter);
    m_undoSend.onClick.subscribe(this, [this](const CZPointerButtonEvent &){ later([this]{ undoSend(); }); });

    m_main.layout().setFlex(1.f);
    m_main.layout().setMinWidth(ColumnMin + 1.f + ViewerMin);
    m_main.layout().setHeightPercent(100.f);
    m_main.layout().setFlexDirection(YGFlexDirectionRow);
    m_main.setColor(AKTheme::WindowBackground);
    m_main.enableChildrenClipping(false); // The sidebar's shadow is drawn just outside its left edge
    m_sidebarShadow.enableDiminishOpacityOnInactive(true);

    /* The list */

    const SkRegion empty;
    m_column.layout().setWidth(ColumnWidth);
    m_column.layout().setMinWidth(ColumnMin);
    m_column.layout().setFlexShrink(1.f);
    m_column.layout().setHeightPercent(100.f);
    m_header.layout().setHeight(HeaderHeight);
    m_header.layout().setFlexShrink(0.f);
    m_header.layout().setAlignItems(YGAlignCenter);
    m_header.layout().setPadding(YGEdgeLeft, 16.f);
    m_header.layout().setPadding(YGEdgeRight, 12.f);
    m_header.layout().setGap(YGGutterColumn, 12.f);
    m_header.userCaps.add(UCWindowMove);
    m_buttonsBox.setVisible(false);
    m_titles.setInputRegion(&empty);
    m_titles.layout().setFlex(1.f);
    m_titles.layout().setFlexShrink(1.f);
    m_titles.layout().setGap(YGGutterRow, 1.f);
    m_title.setInputRegion(&empty);
    m_title.setFontSize(14.f);
    m_title.setFontStyle({ SkFontStyle::kBold_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant });
    m_title.setTruncates(true);
    m_title.layout().setMaxWidthPercent(100.f);
    m_status.setInputRegion(&empty);
    m_status.setFontSize(11.f);
    m_status.setTextColor(AKTheme::SecondaryLabel);
    m_status.setTruncates(true);
    m_filter.onClick.subscribe(this, [this](const CZPointerButtonEvent &){ command("only-unread"); });

    m_listBox.layout().setFlex(1.f);
    m_list.layout().setFlex(1.f);
    m_list.onSelectionChanged.subscribe(this, [this]{
        m_inViewer = false;
        later([this]{ updateViewer(); });
    });
    m_list.onOpen = [this](const std::string &id){
        later([this, id]{
            const Message *m { App::Data().message(id) };
            const Mailbox *box { m ? App::Data().mailbox(m->account, m->box) : nullptr };
            box && (box->role == Role::Drafts || box->role == Role::Outbox) ? editDraft(id) : openSeparately(id);
        });
    };
    m_list.onContextMenu = [this](const std::string &id, const CZPointerButtonEvent &e){ showMessageMenu(id, e); };
    m_list.onOffsetChanged.subscribe(this, [this]{ m_moreTimer.start(200); });
    m_empty.setInputRegion(&empty);
    m_empty.setFontSize(14.f);
    m_empty.setTextColor(AKTheme::TertiaryLabel);
    m_empty.setWraps(true);
    m_empty.setTextStyle(m_empty.textStyle());
    m_empty.layout().setPositionType(YGPositionTypeAbsolute);
    m_empty.layout().setPosition(YGEdgeHorizontal, 24.f);
    m_empty.layout().setPosition(YGEdgeTop, 40.f);

    m_line.setColor(AKTheme::Separator);
    m_line.layout().setWidth(1.f);
    m_line.layout().setFlexShrink(0.f);
    m_line.layout().setHeightPercent(100.f);

    /* The conversation */

    m_right.layout().setFlex(1.f);
    m_right.layout().setMinWidth(ViewerMin);
    m_right.layout().setHeightPercent(100.f);
    m_toolbar.layout().setHeight(HeaderHeight);
    m_toolbar.layout().setFlexShrink(0.f);
    m_toolbar.layout().setAlignItems(YGAlignCenter);
    m_toolbar.layout().setPadding(YGEdgeHorizontal, 12.f);
    m_toolbar.layout().setGap(YGGutterColumn, 2.f);
    m_toolbar.userCaps.add(UCWindowMove);

    for (const auto &[icon, id] : { std::pair { "mail_outline", "get-mail" }, { "edit", "new-message" }, { "", "" }, { "archive", "archive" }, { "delete", "trash" },
                                    { "report", "junk" }, { "", "" }, { "reply", "reply" }, { "reply_all", "reply-all" }, { "forward", "forward" }, { "", "" },
                                    { "flag", "flag" }, { "drive_file_move", "move" } })
    {
        if (!*id)
        {
            auto &gap { m_gaps.emplace_back(std::make_unique<AKContainer>(YGFlexDirectionRow, false, &m_toolbar)) };
            gap->layout().setFlexGrow(1.f);
            gap->layout().setMaxWidth(26.f);
            gap->layout().setMinWidth(4.f);
            gap->userCaps.add(UCWindowMove);
            continue;
        }

        auto &tool { m_tools[id] = std::make_unique<AKToolbarButton>(icon, &m_toolbar) };
        tool->onClick.subscribe(this, [this, id = std::string(id)](const CZPointerButtonEvent &e){
            if (id == "move")
                showMenu(e, [this](MMenu &menu){
                    const auto keys { m_list.selectedKeys() };
                    const Message *m { keys.empty() ? nullptr : App::Data().message(keys.front()) };
                    if (m)
                        fillMoveMenu(menu, m->account, [this, keys](const std::string &place){ moveTo(keys, place); });
                });
            else
                command(id);
        });
    }

    m_tools["move"]->setMenuIndicator(true);
    auto &space { m_gaps.emplace_back(std::make_unique<AKContainer>(YGFlexDirectionRow, false, &m_toolbar)) };
    space->layout().setFlexGrow(100.f);
    space->userCaps.add(UCWindowMove);
    m_search.setParent(&m_toolbar);
    m_search.layout().setWidth(200.f);
    m_search.layout().setMinWidth(90.f);
    m_search.layout().setFlexShrink(1.f);
    m_search.onTextChanged.subscribe(this, [this](const std::string &){
        reloadList();
        m_list.setOffsetY(0);
    });
    m_toolbarLine.setColor(AKTheme::Separator);
    m_toolbarLine.layout().setHeight(1.f);
    m_toolbarLine.layout().setFlexShrink(0.f);
    m_viewer.layout().setFlex(1.f);
    setViewer(m_viewer, *this);

    m_columnHandle.setRange(ColumnMin, ColumnMax);
    m_columnHandle.onResized.subscribe(this, [this](SkScalar width){ m_column.layout().setWidth(width); });

    /* Dragging messages to a mailbox */

    m_drag.setInputRegion(&empty);
    m_drag.layout().setPositionType(YGPositionTypeAbsolute);
    m_drag.layout().setHeight(18.f);
    m_drag.layout().setPadding(YGEdgeHorizontal, 8.f);
    m_drag.layout().setAlignItems(YGAlignCenter);
    m_drag.setBackgroundColor(AKTheme::ControlAccent.resolve(colorScheme()));
    m_drag.setVisible(false);
    m_dragText.setFontSize(11.f);
    m_dragText.setTextColor(AKTheme::White);

    m_list.onDrag = [this](SkPoint pos){
        if (!m_drag.visible())
        {
            const auto keys { m_list.selectedKeys() };
            const Message *m { keys.empty() ? nullptr : App::Data().message(keys.front()) };
            m_dragText.setText(keys.size() == 1 && m ? Cut(m->subject.empty() ? "(No Subject)" : m->subject, 40) : Count(keys.size(), "message", "messages"));
            m_drag.setVisible(true);
        }

        m_drag.layout().setPosition(YGEdgeLeft, pos.x() - float(worldRect().x()) + 12.f);
        m_drag.layout().setPosition(YGEdgeTop, pos.y() - float(worldRect().y()) + 8.f);
        m_dropKey.clear();

        for (AKSidebarItem *item : m_mailboxes.items())
        {
            const Place place { Place::From(item->id) };
            const Mailbox *box { App::Data().mailbox(place.account, place.box) };
            const bool over { m_sidebarShown && box && box->selectable && box->role != Role::Outbox && item->worldRect().contains(int(pos.x()), int(pos.y())) };
            item->setDropTarget(over);

            if (over)
                m_dropKey = item->id;
        }
    };
    m_list.onDragEnd = [this](bool done){
        m_drag.setVisible(false);

        for (AKSidebarItem *item : m_mailboxes.items())
            item->setDropTarget(false);

        if (const std::string key { std::exchange(m_dropKey, {}) }; done && !key.empty())
            later([this, key, keys { m_list.selectedKeys() }]{ moveTo(keys, key); });
    };
}

void MailWindow::setViewer(MessageViewer &viewer, BaseWindow &window) noexcept
{
    ViewerActions &a { viewer.actions };
    const bool own { &window == this };
    a.command = [this, &window](const std::string &command, const std::string &key){
        later([this, command, key, &window]{ act(command, { key }, window); });
    };
    a.remote = [this, &window](std::function<void()> load){ later([this, load, &window]{ askRemote(window, load); }); };
    a.link = [this, &window](const std::string &url){ later([this, url, &window]{ openLink(url, window); }); };
    a.open = [this, &window](const Attachment &file){ later([this, file, &window]{ openAttachment(file, window); }); };
    a.save = [this, &window](const std::vector<Attachment> &files){ later([this, files, &window]{ saveFiles(files, window); }); };
    a.person = [this, &window](const Address &person, const CZPointerButtonEvent &e){
        window.showMenu(e, [this, person](MMenu &menu){
            menu.addAction(person.email, {}, false);
            menu.addDivider();
            menu.addAction("Copy Address", [person]{ App::Copy(person.email); });
            menu.addAction("New Message", [this, person]{ later([this, person]{
                Letter d { Letter::New(m_place.account) };
                d.mail.to = { person };
                openComposer(std::move(d));
            }); });
            menu.addAction("Search for Messages", [this, person]{ later([this, person]{ m_search.setText(person.email); reloadList(); }); });
        });
    };
    a.file = [this, &window](const Attachment &file, const std::shared_ptr<const Mail> &mail, const CZPointerButtonEvent &e){
        window.showMenu(e, [this, file, mail, &window](MMenu &menu){
            menu.addAction("Open", [this, file, &window]{ later([this, file, &window]{ openAttachment(file, window); }); });
            menu.addAction("Save As…", [this, file, &window]{ later([this, file, &window]{ saveFiles({ file }, window); }); });
            std::vector<Attachment> all;

            for (const Attachment &a : mail->attachments)
                if (!a.shown)
                    all.push_back(a);

            if (all.size() > 1)
                menu.addAction("Save All…", [this, all, &window]{ later([this, all, &window]{ saveFiles(all, window); }); });
        });
    };
    a.text = [this, &window, &viewer](const std::string &key, const std::string &link, const CZPointerButtonEvent &e){
        window.showMenu(e, [this, key, link, &window, &viewer](MMenu &menu){
            if (!link.empty())
            {
                const bool mail { StartsWithNoCase(link, "mailto:") };
                menu.addAction(mail ? "New Message" : "Open Link", [this, link, &window]{ later([this, link, &window]{ openLink(link, window); }); });
                menu.addAction(mail ? "Copy Address" : "Copy Link", [link, mail]{ App::Copy(mail ? link.substr(7, link.find('?') - 7) : link); });
                menu.addDivider();
            }

            menu.addAction("Copy", [&viewer]{ App::Copy(viewer.selectedText()); }, viewer.hasSelection());
            menu.addAction("Select All", [&viewer, key]{
                if (MessageCard *card { viewer.card(key) })
                    card->body.selectAll();
            });

            if (key.empty())
                return;

            menu.addDivider();

            for (const auto &[title, command] : { std::pair { "Reply", "reply" }, { "Reply All", "reply-all" }, { "Forward", "forward" } })
                menu.addAction(title, [this, key, command = std::string(command), &window]{ later([this, command, key, &window]{ act(command, { key }, window); }); });
        });
    };
    a.seen = [this](const std::vector<std::string> &keys){
        m_kept.insert(keys.begin(), keys.end());
        App::SetFlags(keys, Flag::Seen, true);
    };
    a.wanted = [this](const std::string &key){
        if (const Message *m { App::Data().message(key) }; m && m_wanted.insert(key).second)
            App::AskMessage(*m);
    };
    a.pressed = [this, own]{
        if (own)
        {
            m_inViewer = true;
            setKeyboardFocus(true);
        }
    };
}

void MailWindow::present() noexcept
{
    if (!mapped())
        setMapped(true);

    activate();
}

bool MailWindow::hasWindows() const noexcept
{
    return !m_composers.empty() || !m_windows.empty();
}

/* ---------------------------------------- What's shown ---------------------------------------- */

void MailWindow::setSidebarShown(bool shown) noexcept
{
    m_sidebarShown = shown;
    sidebar.setVisible(shown);
    m_sidebarShadow.setVisible(shown);
    m_buttonsBox.setVisible(!shown);
}

std::vector<std::pair<const Store::Account*, const Mailbox*>> MailWindow::boxesOf(const Place &place) const noexcept
{
    std::vector<std::pair<const Store::Account*, const Mailbox*>> out;

    for (const Store::Account &a : App::Data().accounts)
        for (const Mailbox &m : a.mailboxes)
            if (place.account.empty() ? m.role == place.role : a.id == place.account && m.name == place.box)
                out.emplace_back(&a, &m);

    return out;
}

std::vector<const Message*> MailWindow::messagesOf(const Place &place) const noexcept
{
    std::vector<const Message*> out;

    // The flagged ones, wherever they are
    if (place.account.empty() && place.role == Role::Flagged)
    {
        std::set<std::string> ids;

        for (const Store::Account &a : App::Data().accounts)
            for (const Mailbox &box : a.mailboxes)
                if (const auto it { a.messages.find(box.name) }; it != a.messages.end() && box.role != Role::Trash && box.role != Role::Junk)
                    for (const Message &m : it->second)
                        if (m.has(Flag::Flagged) && (m.id.empty() || ids.insert(a.id + m.id).second)) // Gmail has them twice
                            out.push_back(&m);
        return out;
    }

    for (const auto &[account, box] : boxesOf(place))
        if (const auto it { account->messages.find(box->name) }; it != account->messages.end())
            for (const Message &m : it->second)
                out.push_back(&m);

    return out;
}

Role MailWindow::roleOf(const Place &place) const noexcept
{
    const Mailbox *box { App::Data().mailbox(place.account, place.box) };
    return place.account.empty() ? place.role : box ? box->role : Role::None;
}

std::string MailWindow::titleOf(const Place &place) const noexcept
{
    const bool several { App::Data().accounts.size() > 1 };

    if (place.account.empty())
        switch (place.role)
        {
        case Role::Inbox:   return several ? "All Inboxes" : "Inbox";
        case Role::Flagged: return "Flagged";
        case Role::Drafts:  return several ? "All Drafts" : "Drafts";
        case Role::Sent:    return several ? "All Sent" : "Sent";
        case Role::Outbox:  return "Outbox";
        default:            return "Mail";
        }

    const Mailbox *box { App::Data().mailbox(place.account, place.box) };
    return !box ? "Mail" : box->title + (several ? " – " + App::AccountName(place.account) : "");
}

void MailWindow::reload() noexcept
{
    reloadSidebar();
    reloadList();

    for (size_t i = 0; i < m_windows.size(); i++)
        if (!m_windows[i]->reload())
            later([w { m_windows[i].get() }]{ w->setMapped(false); });

    updateViewer();
    updateMenuBar();
}

void MailWindow::reloadSidebar() noexcept
{
    const App::Shown &data { App::Data() };
    struct Row { std::string key, title; const char *icon; int level; size_t count; bool selectable; };
    struct Section { std::string title, account; std::vector<Row> rows; bool collapsed; std::string problem; };
    std::vector<Section> sections;

    if (!data.accounts.empty())
    {
        Section s { "Favorites", "", {}, false, "" };

        for (const Role role : { Role::Inbox, Role::Flagged, Role::Drafts, Role::Sent, Role::Outbox })
        {
            const Place place { role, {}, {} };
            size_t count { 0 };

            if (role == Role::Inbox)
                for (const auto &[account, box] : boxesOf(place))
                    count += data.unread(account->id, *box);
            else if (role != Role::Sent)
                count = messagesOf(place).size();

            if (role != Role::Outbox || count)
                s.rows.push_back({ place.key(), titleOf(place), IconOf(role), 0, count, true });
        }

        sections.push_back(std::move(s));
    }

    for (const Store::Account &a : data.accounts)
    {
        const auto &collapsed { data.settings.collapsed };
        Section s { App::AccountName(a.id), a.id, {}, std::find(collapsed.begin(), collapsed.end(), a.id) != collapsed.end(), a.problem };

        // The known ones first, then the others, each with the ones inside
        const std::function<void(const std::string&, int)> addIn { [&](const std::string &parent, int level){
            std::vector<const Mailbox*> here;

            for (const Mailbox &m : a.mailboxes)
                if (m.parent == parent && m.role == Role::None && m.name != parent)
                    here.push_back(&m);

            std::sort(here.begin(), here.end(), [](const Mailbox *x, const Mailbox *y){ return Fold(x->title) < Fold(y->title); });

            for (const Mailbox *m : here)
            {
                s.rows.push_back({ Place { Role::None, a.id, m->name }.key(), m->title, IconOf(Role::None), level, data.unread(a.id, *m), m->selectable });

                if (level < 8)
                    addIn(m->name, level + 1);
            }
        } };

        for (const Role role : { Role::Inbox, Role::Drafts, Role::Sent, Role::Junk, Role::Trash, Role::Archive, Role::All })
            for (const Mailbox &m : a.mailboxes)
                if (m.role == role)
                {
                    const auto it { a.messages.find(m.name) };
                    const size_t count { role == Role::Drafts ? (it == a.messages.end() ? 0 : it->second.size()) :
                        role == Role::Trash || role == Role::Sent || role == Role::All ? 0 : data.unread(a.id, m) };
                    s.rows.push_back({ Place { Role::None, a.id, m.name }.key(), m.title, IconOf(role), 0, count, true });

                    // INBOX.Work: as if they were at the top
                    addIn(m.name, 0);
                }

        addIn("", 0);
        sections.push_back(std::move(s));
    }

    m_reloading = true;

    // Made again only if it changed
    std::string now;
    bool there { false };

    for (const Section &s : sections)
    {
        now += s.title + '\1' + s.account + (s.collapsed ? "\3" : "") + s.problem + '\2';

        for (const Row &r : s.rows)
        {
            now += r.key + '\1' + r.title + (r.selectable ? "" : "\3") + '\2';
            there |= r.key == m_place.key();
        }
    }

    if (!there)
        m_place = { Role::Inbox, {}, {} };

    if (now != m_sidebarWas)
    {
        m_sidebarWas = now;
        m_spinners.clear();
        m_counts.clear();
        m_sectionButtons.clear();
        m_mailboxes.clear();

        for (const Section &s : sections)
        {
            AKSidebarSection &section { m_mailboxes.addSection(s.title) };

            for (const Row &r : s.rows)
            {
                if (s.collapsed)
                    break;

                AKSidebarItem &item { section.addItem(r.title, r.icon, CZAdaptiveColor(0), r.key) };
                item.setIconColor(r.selectable ? AKTheme::SystemBlue : AKTheme::SecondaryLabel);
                item.setEmphasizesSelection(false);
                item.label.layout().setFlexGrow(1.f);
                item.layout().setPadding(YGEdgeLeft, 6.f + float(r.level) * 14.f);
                item.onContextMenu.subscribe(this, [this, key { r.key }](const CZPointerButtonEvent &e){ showMailboxMenu(key, e); });
                const SkRegion empty;
                auto &count { m_counts[r.key] = std::make_unique<AKText>("", &item) };
                count->setInputRegion(&empty);
                count->setFontSize(12.f);
                count->setTextColor(AKTheme::SecondaryLabel);
                count->layout().setFlexShrink(0.f);
            }

            if (s.account.empty())
                continue;

            const auto corner { [&section](AKNode &node, float right, float top){
                node.setParent(&section);
                node.layout().setPositionType(YGPositionTypeAbsolute);
                node.layout().setPosition(YGEdgeRight, right);
                node.layout().setPosition(YGEdgeTop, top);
            } };
            auto &chevron { m_sectionButtons.emplace_back(std::make_unique<AKIconButton>(s.collapsed ? "chevron_right" : "expand_more", 18)) };
            chevron->setIconColor(AKTheme::SecondaryLabel);
            corner(*chevron, 2.f, 4.f);
            chevron->onClick.subscribe(this, [this, id { s.account }](const CZPointerButtonEvent &){
                later([id]{
                    App::EditSettings([&id](Settings &settings){
                        if (!std::erase(settings.collapsed, id))
                            settings.collapsed.push_back(id);
                    });
                });
            });

            if (!s.problem.empty())
            {
                auto &warning { m_sectionButtons.emplace_back(std::make_unique<AKIconButton>("error", 18)) };
                warning->setIconColor(AKTheme::SystemOrange);
                corner(*warning, 38.f, 4.f);
                warning->onClick.subscribe(this, [this, problem { s.problem }, name { s.title }](const CZPointerButtonEvent &){
                    later([=, this]{ tell("“" + name + "” couldn’t be updated.", problem); });
                });
            }

            auto &spinner { m_spinners[s.account] = std::make_unique<AKActivityIndicator>(12) };
            corner(*spinner, 22.f, 7.f);
            spinner->setVisible(App::Syncing(s.account));

            if (App::Syncing(s.account))
                spinner->start();
        }
    }

    for (const Section &s : sections)
        for (const Row &r : s.rows)
            if (const auto it { m_counts.find(r.key) }; it != m_counts.end())
            {
                it->second->setText(r.count ? std::to_string(r.count) : "");
                it->second->setVisible(r.count > 0);
            }

    if (AKSidebarItem *item { m_mailboxes.item(m_place.key()) }; item != m_mailboxes.selectedItem())
        m_mailboxes.setSelectedItem(item);

    m_reloading = false;
}

void MailWindow::reloadList() noexcept
{
    const App::Shown &data { App::Data() };
    const auto words { SearchWords(m_search.text()) };
    const Role role { roleOf(m_place) };
    const Time now { Now() };

    // Who they're to, in the ones the user wrote
    const bool own { role == Role::Sent || role == Role::Drafts || role == Role::Outbox };
    const bool together { data.settings.organize && !own };
    std::vector<const Message*> messages { messagesOf(m_place) };
    std::erase_if(messages, [&](const Message *m){
        return !Matches(*m, words) || (m_onlyUnread && m->has(Flag::Seen) && !m_kept.contains(m->key())); });
    std::sort(messages.begin(), messages.end(), [](const Message *a, const Message *b){ return a->date != b->date ? a->date > b->date : a->key() < b->key(); });

    std::vector<MessageList::Item> items;
    std::unordered_map<std::string, size_t> byConversation;

    for (const Message *m : messages)
    {
        if (together)
        {
            const auto [it, added] { byConversation.try_emplace(m->account + std::to_string(data.conversationOf(*m)), items.size()) };

            if (!added)
            {
                MessageList::Item &item { items[it->second] };
                item.keys.push_back(m->key());
                item.unread |= !m->has(Flag::Seen);
                item.flagged |= m->has(Flag::Flagged);
                item.attachments |= m->attachments;
                continue;
            }
        }

        MessageList::Item &item { items.emplace_back() };
        item.id = m->key();
        item.keys = { item.id };
        item.who = m->from.shown();

        if (own)
        {
            item.who.clear();

            for (const Address &a : m->to)
                item.who += (item.who.empty() ? "" : ", ") + a.shown();

            if (item.who.empty())
                item.who = "(No Recipients)";
        }
        else if (item.who.empty())
            item.who = "(No Sender)";

        item.date = ShortDate(m->date, now);
        item.subject = m->subject.empty() ? "(No Subject)" : m->subject;
        item.preview = m->preview;
        item.unread = !m->has(Flag::Seen);
        item.flagged = m->has(Flag::Flagged);
        item.attachments = m->attachments;
        item.answered = m->has(Flag::Answered);
        item.forwarded = m->has(Flag::Forwarded);

        if (m->box == "@outbox")
            for (const Change &c : data.account(m->account)->changes)
                item.failed |= "@" + c.id == m->ref.box && !c.error.empty();
    }

    if (together)
        for (MessageList::Item &item : items)
            item.count = std::max(item.keys.size(), data.conversation(item.id).size());

    m_list.setItems(std::move(items));
    updateStatus();
    m_moreTimer.start(500);
}

void MailWindow::updateStatus() noexcept
{
    const App::Shown &data { App::Data() };
    const bool searching { !Trim(m_search.text()).empty() };
    m_title.setText(searching ? "Searching “" + titleOf(m_place) + "”" : titleOf(m_place));
    size_t total { 0 }, unread { 0 };

    for (const auto &[account, box] : boxesOf(m_place))
    {
        const auto it { account->messages.find(box->name) };
        const size_t here { it == account->messages.end() ? 0 : it->second.size() };
        total += box->more ? std::max<size_t>(here, box->total) : here;
        unread += data.unread(account->id, *box);
    }

    if (m_place.account.empty() && m_place.role == Role::Flagged)
        total = messagesOf(m_place).size();

    const Role role { roleOf(m_place) };
    std::string status { Count(total, "message", "messages") };

    if (searching)
        status = Count(m_list.items().size(), "found", "found");
    else if (m_onlyUnread)
        status = "Filter: unread";
    else if (unread && role != Role::Sent && role != Role::Drafts && role != Role::Outbox)
        status += ", " + std::to_string(unread) + " unread";

    m_status.setText(data.accounts.empty() ? "" : status);
    m_filter.setChecked(m_onlyUnread);

    // Why there's nothing
    std::string empty;

    if (m_list.items().empty())
    {
        if (data.accounts.empty())
            empty = App::Denied() ? "Mail can’t use your accounts. You can let it in System Settings › Internet Accounts." :
                    "Add a mail account in System Settings › Internet Accounts.";
        else if (searching)
            empty = "No messages found.";
        else
        {
            const auto boxes { boxesOf(m_place) };
            const bool syncing { std::any_of(boxes.begin(), boxes.end(), [](const auto &b){ return App::Syncing(b.first->id); }) };
            empty = syncing && !total ? "Looking for messages…" : m_onlyUnread ? "No unread messages." : "No messages.";
        }
    }

    m_empty.setText(empty);
    m_empty.setVisible(!empty.empty());
}

void MailWindow::updateViewer() noexcept
{
    const App::Shown &data { App::Data() };
    const auto ids { m_list.selection() };
    std::vector<const Message*> messages;
    std::string focus;

    if (ids.size() == 1)
    {
        const MessageList::Item *item { m_list.item(ids.front()) };
        const Role role { roleOf(m_place) };
        const bool own { role == Role::Drafts || role == Role::Outbox || role == Role::Sent };

        if (data.settings.organize && !own)
            messages = data.conversation(ids.front());
        else if (const Message *m { data.message(ids.front()) })
            messages = { m };

        // The first one that wasn't read, or the last one
        focus = ids.front();

        for (auto it = messages.rbegin(); item && it != messages.rend(); it++)
            if (!(*it)->has(Flag::Seen))
                focus = (*it)->key();
    }

    m_viewer.setAddAccount(data.accounts.empty());
    m_viewer.show(messages, focus, data.accounts.empty() ? "" : ids.size() > 1 ? Count(ids.size(), "Message", "Messages") + " Selected" : "No Message Selected");
    updateTools();
    updateMenuBar();
}

void MailWindow::updateTools() noexcept
{
    for (auto &[id, tool] : m_tools)
        if (const auto it { m_commands.find(id) }; it != m_commands.end())
            tool->setEnabled(!it->second.enabled || it->second.enabled());

    const auto keys { m_list.selectedKeys() };
    bool flagged { false };

    for (const std::string &key : keys)
        if (const Message *m { App::Data().message(key) })
            flagged |= m->has(Flag::Flagged);

    if (const auto it { m_tools.find("flag") }; it != m_tools.end())
        it->second->setIconColor(flagged ? std::optional(AKTheme::SystemOrange) : std::nullopt);

    if (const auto it { m_tools.find("junk") }; it != m_tools.end())
        it->second->setIconName(roleOf(m_place) == Role::Junk ? "inbox" : "report");
}

void MailWindow::go(const Place &place) noexcept
{
    if (place == m_place)
        return;

    m_place = place;
    m_kept.clear();
    reloadSidebar();
    m_list.select({});
    reloadList();
    m_list.setOffsetY(0);
    updateViewer();

    for (const auto &[account, box] : boxesOf(place))
        if (box->selectable)
            App::AskOpen(account->id, box->name);
}

void MailWindow::reveal(const std::string &key) noexcept
{
    if (key == "outbox")
        return go({ Role::Outbox, {}, {} });

    const Message *m { App::Data().message(key) };

    if (!m)
        return;

    const Mailbox *box { App::Data().mailbox(m->account, m->box) };
    const std::string now { m->key() };
    m_search.clear();
    m_onlyUnread = false;
    go(box && box->role == Role::Inbox ? Place { Role::Inbox, {}, {} } : Place { Role::None, m->account, m->box });
    reloadList();
    m_list.select({ m_list.itemOf(now) });
    updateViewer();
}

/* ------------------------------------------ Messages ------------------------------------------ */

void MailWindow::selectNext() noexcept
{
    const std::string next { m_list.afterSelection() };
    m_list.select(next.empty() ? std::vector<std::string>() : std::vector<std::string> { next }, false);
}

void MailWindow::act(const std::string &command, std::vector<std::string> keys, BaseWindow &window) noexcept
{
    const App::Shown &data { App::Data() };
    const bool selected { keys.empty() };
    const MessageViewer *viewer { &m_viewer };

    for (const auto &w : m_windows)
        if (w.get() == &window)
            viewer = &w->viewer;

    if (selected)
        keys = m_list.selectedKeys();

    std::erase_if(keys, [&data](const std::string &key){ return !data.message(key); });

    if (keys.empty())
        return;

    const Message &first { *data.message(keys.front()) };
    const Mailbox *box { data.mailbox(first.account, first.box) };
    const Role role { box ? box->role : Role::None };

    // Of a conversation, the last one is answered
    if (command == "reply" || command == "reply-all" || command == "forward")
    {
        std::string key { keys.front() };

        if (selected && !m_viewer.cards().empty())
            key = m_viewer.cards().back()->key();

        return answer(command == "reply" ? Letter::Answer::Reply : command == "reply-all" ? Letter::Answer::ReplyAll : Letter::Answer::Forward, key, window, viewer);
    }

    const auto all { [&](Flag flag){ return std::all_of(keys.begin(), keys.end(), [&](const std::string &k){ return data.message(k)->has(flag); }); } };

    if (command == "read")
    {
        const bool seen { all(Flag::Seen) };
        m_kept.insert(keys.begin(), keys.end());

        // Not read again right away for being in view
        if (seen && selected)
            m_list.select({});

        return App::SetFlags(seen ? std::vector<std::string> { keys.front() } : keys, Flag::Seen, !seen, seen ? "Mark as Unread" : "Mark as Read");
    }

    if (command == "flag")
    {
        const bool any { std::any_of(keys.begin(), keys.end(), [&](const std::string &k){ return data.message(k)->has(Flag::Flagged); }) };
        return App::SetFlags(any ? keys : std::vector<std::string> { keys.front() }, Flag::Flagged, !any, any ? "Unflag" : "Flag");
    }

    if (command == "edit-draft")
        return editDraft(keys.front());

    if (command == "send-again")
    {
        const Files files { first.account };

        if (auto c { files.change(first.ref.box.substr(1)) })
        {
            c->error.clear();
            c->after = 0;
            files.saveChange(*c);
            App::Refresh();
        }
        return;
    }

    if (command == "trash")
    {
        // The ones that were thrown already, or wait to be sent: for good
        if (role == Role::Trash || role == Role::Outbox || !data.mailbox(first.account, Role::Trash))
            return window.ask("Are you sure you want to delete " + std::string(keys.size() == 1 ? "this message" : "these " + std::to_string(keys.size()) + " messages") + " permanently?",
                role == Role::Outbox ? "It hasn’t been sent." : "You can’t undo this.", { "Cancel", "Delete" }, [this, keys, selected](size_t button){
                    if (button != 1)
                        return;
                    if (selected)
                        selectNext();
                    App::Erase(keys);
                });

        if (selected)
            selectNext();

        return App::Move(keys, [&data](const Message &m){ return data.mailbox(m.account, Role::Trash); }, "Delete Message");
    }

    if (command == "archive")
    {
        if (!data.archive(first.account))
        {
            // The first time
            Change c;
            c.kind = Change::Kind::Create;
            c.name = "Archive";
            App::Do(first.account, std::move(c));
            return window.tell("The Archive mailbox is being created.", "Try again in a moment.");
        }

        if (selected)
            selectNext();

        return App::Move(keys, [&data](const Message &m){ return data.archive(m.account); }, "Archive Message");
    }

    if (command == "junk")
    {
        const bool back { role == Role::Junk };

        if (selected)
            selectNext();

        App::SetFlags(keys, Flag::Junk, !back);
        App::SetFlags(keys, Flag::NotJunk, back);
        return App::Move(keys, [&data, back](const Message &m){ return data.mailbox(m.account, back ? Role::Inbox : Role::Junk); }, back ? "Move to Inbox" : "Move to Junk");
    }
}

void MailWindow::answer(Letter::Answer how, const std::string &key, BaseWindow &window, const MessageViewer *viewer) noexcept
{
    const Message *m { App::Data().message(key) };

    if (!m)
        return;

    const MessageCard *card { viewer ? viewer->card(m->key()) : nullptr };
    std::shared_ptr<const Mail> mail { card ? card->mail() : nullptr };

    if (!mail && m->loaded)
        mail = std::make_shared<Mail>(Mail::Parse(ReadFile(Files(m->account).messagePath(m->ref))));

    if (!mail)
        return window.tell("The message hasn’t been downloaded yet.", "Try again in a moment.");

    // Only what's selected, if something is
    openComposer(Letter::Answering(*m, *mail, how, card && how != Letter::Answer::Forward ? card->body.selectedText() : ""));
}

void MailWindow::moveTo(const std::vector<std::string> &keys, const std::string &key) noexcept
{
    const App::Shown &data { App::Data() };
    const Place place { Place::From(key) };
    const Mailbox *to { data.mailbox(place.account, place.box) };

    if (!to || keys.empty())
        return;

    // Messages only go from an account to another one by being saved there
    std::vector<std::string> same, others;

    for (const std::string &k : keys)
        if (const Message *m { data.message(k) })
            (m->account == place.account ? same : others).push_back(k);

    if (std::any_of(others.begin(), others.end(), [&data](const std::string &k){ return !data.message(k)->loaded; }))
        return tell("The messages can’t be moved to another account yet.", "They haven’t been downloaded. Open them first.");

    const auto selected { m_list.selectedKeys() };

    if (std::any_of(keys.begin(), keys.end(), [&selected](const std::string &k){ return std::find(selected.begin(), selected.end(), k) != selected.end(); }))
        selectNext();

    const std::string box { to->name };

    for (const std::string &k : others)
    {
        const Message m { *data.message(k) };
        const std::string source { ReadFile(Files(m.account).messagePath(m.ref)) };

        if (source.empty())
            continue;

        Change save;
        save.kind = Change::Kind::Save;
        save.box = box;
        save.flags = m.flags;

        if (App::Do(place.account, std::move(save), source).empty())
            continue;

        // Not erased here: in this account's Trash, in case the other one doesn't take it
        App::Move({ k }, [&data](const Message &m){ return data.mailbox(m.account, Role::Trash); }, "");
    }

    if (!same.empty())
        App::Move(same, [&data, box](const Message &m){ return data.mailbox(m.account, box); }, "Move Message");
}

void MailWindow::openSeparately(const std::string &key) noexcept
{
    const Message *m { App::Data().message(key) };

    if (!m)
        return;

    for (const auto &w : m_windows)
        if (w->key() == m->key())
        {
            w->activate();
            return;
        }

    auto &window { m_windows.emplace_back(std::make_unique<MessageWindow>(m->key())) };
    MessageWindow *w { window.get() };
    setViewer(w->viewer, *w);
    w->onCommand = [this, w](const std::string &command){ later([this, w, command]{ act(command, { w->key() }, *w); }); };
    w->onMappedChanged.subscribe(this, [this, w]{
        if (!w->mapped())
            later([this, w]{
                std::erase_if(m_windows, [w](const auto &x){ return x.get() == w; });
                App::WindowClosed();
            });
    });
    w->reload();
    w->setMapped(true);
}

void MailWindow::openFile(const std::string &path) noexcept
{
    const std::string source { ReadFile(StartsWithNoCase(path, "file:") ? MFileChooser::UriToPath(path) : path) };

    if (Mail::Header(source, "From").empty() && Mail::Header(source, "Date").empty())
    {
        present();
        return tell("“" + fs::path(path).filename().string() + "” couldn’t be opened.", "It isn’t a message.");
    }

    auto &window { m_windows.emplace_back(std::make_unique<MessageWindow>("", std::make_shared<Mail>(Mail::Parse(source)))) };
    MessageWindow *w { window.get() };
    setViewer(w->viewer, *w);
    w->onMappedChanged.subscribe(this, [this, w]{
        if (!w->mapped())
            later([this, w]{
                std::erase_if(m_windows, [w](const auto &x){ return x.get() == w; });
                App::WindowClosed();
            });
    });
    w->setMapped(true);
}

void MailWindow::openLink(const std::string &url, BaseWindow &window) noexcept
{
    if (StartsWithNoCase(url, "mailto:"))
        return openComposer(Letter::FromLink(url));

    // Nothing else: a message could open anything in the computer
    if (StartsWithNoCase(url, "https://") || StartsWithNoCase(url, "http://"))
        return App::Open(url);

    if (!url.starts_with('#'))
        window.tell("This link can’t be opened.", url);
}

void MailWindow::openAttachment(const Attachment &file, BaseWindow &window) noexcept
{
    if (!App::OpenFile(file))
        window.tell("“" + file.name + "” can’t be opened from Mail.", "It’s a program, or something that could run as one. If you trust who sent it, save it first.");
}

void MailWindow::saveFiles(const std::vector<Attachment> &files, BaseWindow &window) noexcept
{
    if (files.empty())
        return;

    MFileChooser::Options options;
    const auto done { [&window](const std::string &failed){
        if (!failed.empty())
            window.tell("“" + failed + "” couldn’t be saved.", "Check that there’s space and that you can write there.");
    } };

    if (files.size() == 1)
    {
        options.title = "Save Attachment";
        options.name = SafeName(files.front().name);
        m_chooser.save(&window, options, [file { files.front() }, done](const std::vector<fs::path> &to, size_t){
            if (!to.empty())
                done(WriteFile(to.front(), file.data) ? "" : file.name);
        });
        return;
    }

    options.title = "Save Attachments";
    options.acceptLabel = "Save";
    options.directory = true;
    m_chooser.open(&window, options, [files, done](const std::vector<fs::path> &to, size_t){
        if (to.empty())
            return;

        std::error_code ec;
        std::string failed;

        for (const Attachment &file : files)
        {
            // Never over another one
            const fs::path name { SafeName(file.name) };
            fs::path path { to.front() / name };

            for (int n = 2; fs::exists(path, ec); n++)
                path = to.front() / (name.stem().string() + " " + std::to_string(n) + name.extension().string());

            if (!WriteFile(path, file.data))
                failed = file.name;
        }

        done(failed);
    });
}

void MailWindow::saveMessage(const std::string &key) noexcept
{
    const Message *m { App::Data().message(key) };

    if (!m || !m->loaded)
        return;

    MFileChooser::Options options;
    options.title = "Save Message";
    options.name = SafeName(m->subject.empty() ? "Message" : m->subject) + ".eml";
    m_chooser.save(this, options, [this, source { ReadFile(Files(m->account).messagePath(m->ref)) }](const std::vector<fs::path> &to, size_t){
        if (!to.empty() && !WriteFile(to.front(), source))
            tell("The message couldn’t be saved.", "Check that there’s space and that you can write there.");
    });
}

/* ------------------------------------------- Writing ------------------------------------------- */

void MailWindow::compose(const std::string &link) noexcept
{
    openComposer(link.empty() ? Letter::New(m_place.account) : Letter::FromLink(link));
}

void MailWindow::openComposer(Letter draft) noexcept
{
    if (draft.account.empty())
    {
        present();
        return ask("There’s no account to send messages from.", "Add one in System Settings › Internet Accounts.", { "Cancel", "Open Settings" }, [](size_t button){
            if (button == 1)
                CZProcess::SpawnDetached({ "cz-settings", "accounts" });
        });
    }

    auto &composer { m_composers.emplace_back(std::make_unique<ComposeWindow>(std::move(draft))) };
    ComposeWindow *c { composer.get() };
    c->onClosed = [this, c]{
        later([this, c]{
            std::erase_if(m_composers, [c](const auto &x){ return x.get() == c; });
            App::WindowClosed();
        });
    };
    c->onSent = [this](const std::string &account, const std::string &change){
        const int seconds { App::Data().settings.undoSeconds };

        if (seconds <= 0)
            return;

        m_sentAccount = account;
        m_sentChange = change;
        m_undoBox.setVisible(true);
        m_undoTimer.start(UInt64(seconds) * 1000);
        updateMenuBar();
    };
    c->setMapped(true);
}

void MailWindow::undoSend() noexcept
{
    if (m_sentChange.empty())
        return;

    const std::string change { std::exchange(m_sentChange, {}) };
    m_undoBox.setVisible(false);
    m_undoTimer.stop();
    editDraft(m_sentAccount + "/" + EncodeFile("@" + change) + "/1");
}

void MailWindow::editDraft(const std::string &key) noexcept
{
    const Message *found { App::Data().message(key) };

    if (!found)
        return tell("It’s too late.", "The message has been sent already.");

    const Message m { *found };

    if (!m.loaded)
        return tell("The message hasn’t been downloaded yet.", "Try again in a moment.");

    Letter draft { Letter::Saved(m, Mail::Parse(ReadFile(Files(m.account).messagePath(m.ref)))) };

    // Not sent anymore: what it answered and the draft it came from are the same still
    if (m.box == "@outbox")
    {
        const auto change { Files(m.account).change(m.ref.box.substr(1)) };

        if (!change || !App::TakeBack(key))
            return tell("It’s too late.", "The message has been sent already.");

        draft.answers = change->answers;
        draft.answerFlag = change->answerFlag;
        draft.saved = change->messages.empty() ? Ref {} : change->messages.front();
        const std::string account { draft.account };
        openComposer(std::move(draft));

        // Only here now: kept if it's closed
        if (!m_composers.empty())
            m_composers.back()->save();
        return;
    }

    openComposer(std::move(draft));
}

ComposeWindow *MailWindow::activeComposer() const noexcept
{
    for (const auto &c : m_composers)
        if (c->states().has(CZWinActivated))
            return c.get();

    return nullptr;
}

/* ------------------------------------------ Mailboxes ------------------------------------------ */

void MailWindow::nameMailbox(const Place &place, bool rename) noexcept
{
    const Mailbox *box { App::Data().mailbox(place.account, place.box) };

    if (rename && !box)
        return;

    const std::string account { place.account.empty() ? App::DefaultAccount() : place.account };
    const std::string parent { box && box->role == Role::None ? box->title : "" };
    auto d { std::make_unique<MDialog>(rename ? "Rename Mailbox" : "New Mailbox",
        rename ? "" : parent.empty() ? "It’s created in “" + App::AccountName(account) + "”." : "It’s created inside of “" + parent + "”.") };
    d->setIcon("folder", AKTheme::SystemBlue);
    auto &input { d->own(std::make_unique<AKTextInput>("Name", &d->content)) };
    input.setText(rename ? box->title : "");
    const std::string name { box ? box->name : "" };
    d->addButton("Cancel", MDialog::Role::Cancel);
    auto &button { d->addButton(rename ? "Rename" : "Create", MDialog::Role::Default, [this, &input, rename, account, name, parent]{
        const std::string text { Trim(input.text()) };

        if (text.empty())
            return false;

        later([=, this]{
            for (const Store::Account &a : App::Data().accounts)
                if (a.id == account && text.find(a.mailboxes.empty() ? '/' : a.mailboxes.front().separator) != std::string::npos)
                    return tell("The name can’t have “" + std::string(1, a.mailboxes.front().separator) + "”.", "");

            Change c;
            c.kind = rename ? Change::Kind::Rename : Change::Kind::Create;
            c.box = rename || !parent.empty() ? name : "";
            c.name = text;
            App::Do(account, std::move(c));
        });
        return true;
    }) };
    button.setEnabled(rename);
    input.onTextChanged.subscribe(d.get(), [&button](const std::string &text){ button.setEnabled(!Trim(text).empty()); });
    MDialog *shown { d.get() };
    input.onSubmit.subscribe(d.get(), [shown](const std::string &){ shown->accept(); });
    dialog(std::move(d));
    input.focus();
    input.editor.selectAll();
}

void MailWindow::deleteMailbox(const Place &place) noexcept
{
    const Mailbox *box { App::Data().mailbox(place.account, place.box) };

    if (!box || box->role != Role::None)
        return;

    ask("Are you sure you want to delete the mailbox “" + box->title + "”?", "The messages in it are deleted too, here and in the server. You can’t undo this.", { "Cancel", "Delete" },
        [place](size_t button){
            if (button != 1)
                return;
            Change c;
            c.kind = Change::Kind::Delete;
            c.box = place.box;
            App::Do(place.account, std::move(c));
        });
}

/// The first time, whether to load them always from now on.
void MailWindow::askRemote(BaseWindow &window, std::function<void()> load) noexcept
{
    if (App::Data().settings.remoteAsked || App::Data().settings.loadRemote)
        return load();

    window.ask("Do you want to always load remote content?",
        "Mail can load the pictures of the web in every message without asking. They can tell the senders when you read their messages, and where from.\n\n"
        "You can change this at any time in Mail › Settings. Messages in Junk never load them by themselves.",
        { "Cancel", "Always Load", "Only This Time" }, [load](size_t button){
            if (button == 0)
                return;

            load();
            App::EditSettings([button](Settings &s){
                s.loadRemote = button == 1;
                s.remoteAsked = true;
            });
        });
}

/// Around a text: clicked anywhere in it, the text is edited.
class TextBox final : public AKRoundSolidColor
{
public:
    using AKRoundSolidColor::AKRoundSolidColor;
    AKCoreTextEditor *editor { nullptr };

protected:
    void pointerButtonEvent(const CZPointerButtonEvent &e) override
    {
        AKRoundSolidColor::pointerButtonEvent(e);

        if (e.pressed && editor && !editor->editing())
        {
            editor->setKeyboardFocus(true);
            editor->setCaret(editor->text().size());
        }
    }
};

void MailWindow::openSettings() noexcept
{
    auto dialog { std::make_unique<MDialog>("Settings") };
    MDialog *d { dialog.get() };
    d->content.layout().setMinWidth(440.f);
    d->content.layout().setGap(YGGutterRow, 10.f);
    const Settings settings { App::Data().settings };
    auto &section { d->own(std::make_unique<AKFormSection>("", &d->content)) };

    const auto choice { [&](const std::string &title, const std::vector<std::string> &items, size_t selected, std::function<void(size_t)> chosen){
        auto &r { d->own(std::make_unique<AKFormRow>(title, &section.card)) };
        auto &button { d->own(std::make_unique<MPopUpButton>(items, &r.trailing)) };
        button.setSelectedIndex(selected);
        button.onSelected.subscribe(d, [this, chosen](size_t index){ later([chosen, index]{ chosen(index); }); });
    } };
    const auto toggle { [&](const std::string &title, const std::string &subtitle, bool on, std::function<void(bool)> chosen){
        auto &r { d->own(std::make_unique<AKFormRow>(title, &section.card)) };
        r.setSubtitle(subtitle);
        auto &s { d->own(std::make_unique<AKSwitch>(on, &r.trailing)) };
        s.onToggled.subscribe(d, [this, chosen](bool on){ later([chosen, on]{ chosen(on); }); });
    } };

    if (App::Data().accounts.size() > 1)
    {
        std::vector<std::string> names, ids;
        size_t selected { 0 };

        for (const Store::Account &a : App::Data().accounts)
        {
            if (a.id == App::DefaultAccount())
                selected = ids.size();

            ids.push_back(a.id);
            names.push_back(App::AccountName(a.id));
        }

        choice("Send New Messages From", names, selected, [ids](size_t i){ App::EditSettings([&](Settings &s){ s.account = ids[i]; }); });
    }

    static constexpr int seconds[] { 0, 10, 20, 30 };
    const size_t delay { size_t(std::find(std::begin(seconds), std::end(seconds), settings.undoSeconds) - std::begin(seconds)) };
    choice("Undo Send Delay", { "Off", "10 Seconds", "20 Seconds", "30 Seconds" }, delay < 4 ? delay : 1, [](size_t i){ App::EditSettings([i](Settings &s){ s.undoSeconds = seconds[i]; }); });
    toggle("New Message Notifications", "", settings.notify, [](bool on){ App::EditSettings([on](Settings &s){ s.notify = on; }); });
    toggle("Organize by Conversation", "", settings.organize, [](bool on){ App::EditSettings([on](Settings &s){ s.organize = on; }); });
    toggle("Load Remote Content", "Always loads the pictures of the web. They can tell the sender when you read a message.", settings.loadRemote,
        [](bool on){ App::EditSettings([on](Settings &s){ s.loadRemote = on; s.remoteAsked = true; }); });
    section.updateSeparators();

    /* The signature */

    auto &title { d->own(std::make_unique<AKText>("Signature", &d->content)) };
    title.setFontSize(13.f);
    auto &box { d->own(std::make_unique<TextBox>(AKTheme::TextBackground.resolve(colorScheme()), CZBorderRadius::Make(6), &d->content)) };
    box.setStrokeWidth(1);
    box.setStrokeColor(AKTheme::Separator.resolve(colorScheme()));
    box.layout().setHeight(84.f);
    box.setCursor(CZCursorShape::Text);
    auto &scroll { d->own(std::make_unique<AKScroll>(&box)) };
    scroll.layout().setFlex(1.f);
    auto &editor { d->own(std::make_unique<AKCoreTextEditor>("", &scroll)) };
    editor.setFontSize(13.f);
    editor.setTextColor(AKTheme::Label);
    editor.setEditable(true);
    editor.setMultiline(true);
    editor.setFocusArea(&box);
    box.editor = &editor;
    editor.setWrapWidth(424.f);
    editor.layout().setMargin(YGEdgeAll, 7.f);
    editor.setText(settings.signature);
    const auto keep { [&editor]{
        if (const std::string text { Trim(editor.text()) }; text != App::Data().settings.signature)
            App::EditSettings([&text](Settings &s){ s.signature = text; });
        return true;
    } };

    d->addButton("Internet Accounts…", MDialog::Role::Normal, [keep]{
        CZProcess::SpawnDetached({ "cz-settings", "accounts" });
        return keep();
    });
    d->addButton("Done", MDialog::Role::Default, keep);
    this->dialog(std::move(dialog));
}

/* -------------------------------------------- Menus -------------------------------------------- */

void MailWindow::fillMoveMenu(MMenu &menu, const std::string &account, std::function<void(const std::string&)> chosen) noexcept
{
    const auto fill { [this, chosen](MMenu &menu, const Store::Account &a){
        for (const Mailbox &m : a.mailboxes)
            if (m.selectable && m.role != Role::Outbox && m.role != Role::Flagged)
            {
                // Inside of others: told by their whole name
                const Mailbox *parent { App::Data().mailbox(a.id, m.parent) };
                menu.addAction(parent && parent->role == Role::None ? parent->title + " › " + m.title : m.title,
                    [this, chosen, key { Place { Role::None, a.id, m.name }.key() }]{ later([chosen, key]{ chosen(key); }); });
            }
    } };

    if (const Store::Account *a { App::Data().account(account) })
        fill(menu, *a);

    if (App::Data().accounts.size() < 2)
        return;

    menu.addDivider();

    for (const Store::Account &a : App::Data().accounts)
        if (a.id != account)
            fill(menu.addMenu(App::AccountName(a.id)), a);
}

void MailWindow::showMailboxMenu(const std::string &key, const CZPointerButtonEvent &e) noexcept
{
    showMenu(e, [this, key](MMenu &menu){
        const Place place { Place::From(key) };
        const Mailbox *box { App::Data().mailbox(place.account, place.box) };
        const auto item { [this](MMenu &menu, const std::string &title, std::function<void()> run, bool enabled = true){
            menu.addAction(title, [this, run]{ later(run); }, enabled);
        } };
        std::vector<std::string> unread;

        for (const Message *m : messagesOf(place))
            if (!m->has(Flag::Seen))
                unread.push_back(m->key());

        item(menu, "Get New Mail", []{ App::Refresh(); });
        item(menu, "Mark All Messages as Read", [unread]{ App::SetFlags(unread, Flag::Seen, true, "Mark as Read"); }, !unread.empty());

        if (!box || box->role == Role::Outbox)
            return;

        menu.addDivider();
        item(menu, "New Mailbox…", [this, place]{ nameMailbox(place, false); });
        item(menu, "Rename Mailbox…", [this, place]{ nameMailbox(place, true); }, box->role == Role::None);
        item(menu, "Delete Mailbox…", [this, place]{ deleteMailbox(place); }, box->role == Role::None);

        if (box->role == Role::Trash || box->role == Role::Junk)
        {
            menu.addDivider();
            item(menu, box->role == Role::Trash ? "Erase Deleted Items…" : "Erase Junk Mail…", [this, role { box->role }]{ command(role == Role::Trash ? "empty-trash" : "empty-junk"); });
        }
    });
}

void MailWindow::showMessageMenu(const std::string &id, const CZPointerButtonEvent &e) noexcept
{
    if (id.empty())
        return;

    showMenu(e, [this](MMenu &menu){
        const auto keys { m_list.selectedKeys() };
        const Message *m { keys.empty() ? nullptr : App::Data().message(keys.front()) };
        const Mailbox *box { m ? App::Data().mailbox(m->account, m->box) : nullptr };

        if (!m)
            return;

        const auto item { [this, &menu](const std::string &id, const std::string &title = {}){
            const Command &c { m_commands[id] };
            menu.addAction(title.empty() ? c.title : title, [this, id]{ later([this, id]{ command(id); }); }, !c.enabled || c.enabled());
        } };

        if (box && (box->role == Role::Drafts || box->role == Role::Outbox))
        {
            menu.addAction("Edit", [this, key { m->key() }]{ later([this, key]{ editDraft(key); }); });
            item("trash");
            return;
        }

        const auto any { [&keys](Flag flag, bool has){
            return std::any_of(keys.begin(), keys.end(), [=](const std::string &k){ const Message *m { App::Data().message(k) }; return m && m->has(flag) == has; }); } };
        item("open");
        menu.addDivider();
        item("reply");
        item("reply-all");
        item("forward");
        menu.addDivider();
        item("read", any(Flag::Seen, false) ? "Mark as Read" : "Mark as Unread");
        item("flag", any(Flag::Flagged, true) ? "Unflag" : "Flag");
        item("junk", box && box->role == Role::Junk ? "Move to Inbox (Not Junk)" : "Move to Junk");
        menu.addDivider();
        item("trash");
        item("archive");
        fillMoveMenu(menu.addMenu("Move to"), m->account, [this, keys](const std::string &place){ moveTo(keys, place); });
    });
}

/* ------------------------------------------ Commands ------------------------------------------ */

void MailWindow::addCommands() noexcept
{
    const auto some { [this]{ return !m_list.selection().empty(); } };
    const auto one { [this]{ return m_list.selection().size() == 1; } };
    const auto received { [=, this]{ return some() && roleOf(m_place) != Role::Drafts && roleOf(m_place) != Role::Outbox; } };
    const auto writing { [this]{ return activeComposer() != nullptr; } };
    const auto mailbox { [this]{
        const Mailbox *box { App::Data().mailbox(m_place.account, m_place.box) };
        return box && box->role == Role::None;
    } };
    const auto has { []{ return !App::Data().accounts.empty(); } };
    const auto message { [this](const std::string &id){ return [this, id]{ later([this, id]{ act(id, {}, *this); }); }; } };

    add("new-message", "New Message", "⌃N", [this]{ later([this]{ compose(""); }); });
    add("open-file", "Open…", "⌃⇧O", [this]{
        MFileChooser::Options options;
        options.title = "Open Message";
        options.filters = { { "Messages", { "*.eml" }, { "message/rfc822" } } };
        m_chooser.open(this, options, [this](const std::vector<fs::path> &files, size_t){
            if (!files.empty())
                later([this, path { files.front().string() }]{ openFile(path); });
        });
    });
    add("save-as", "Save As…", "⌃⇧S", [this]{ later([this]{ saveMessage(m_list.selection().front()); }); }, one);
    add("save-attachments", "Save Attachments…", "", [this]{ later([this]{
        std::vector<Attachment> files;

        for (const auto &card : m_viewer.cards())
            if (card->mail())
                for (const Attachment &a : card->mail()->attachments)
                    if (!a.shown)
                        files.push_back(a);

        saveFiles(files, *this); }); }, [this]{
            return std::any_of(m_viewer.cards().begin(), m_viewer.cards().end(), [](const auto &c){ return c->message().attachments; }); });
    add("close", "Close", "⌃W", [this]{
        if (ComposeWindow *c { activeComposer() })
            later([c]{ c->finish(); });
        else
            setMapped(false);
    });
    // Not in the menus: the bar has its own, in the menu with the app's name (see App::Heaven())
    add("settings", "Settings…", "⌃,", [this]{ later([this]{ openSettings(); }); });
    add("about", "About Mail…", "", [this]{ later([]{ App::About(); }); });

    add("undo", "Undo", "⌃Z", [this]{ later([]{ App::Undo(); }); }, []{ return App::CanUndo(); });
    add("undo-send", "Undo Send", "⌃⇧Z", [this]{ later([this]{ undoSend(); }); }, [this]{ return !m_sentChange.empty(); });
    add("copy", "Copy", "⌃C", [this]{ App::Copy(m_viewer.selectedText()); }, [this]{ return m_viewer.hasSelection(); });
    add("select-all", "Select All", "⌃A", [this]{ m_inViewer ? m_viewer.selectAll() : m_list.selectAll(); });
    add("trash", "Delete", "⌫", message("trash"), some);
    add("find", "Mailbox Search", "⌃F", [this]{ m_search.editor.setKeyboardFocus(true); m_search.editor.selectAll(); });
    add("attach", "Attach Files…", "⌃⇧A", [this]{
        if (ComposeWindow *c { activeComposer() })
            c->chooseFiles(); }, writing);

    add("sidebar", "Show Sidebar", "⌃⌥S", [this]{ setSidebarShown(!m_sidebarShown); }, {}, [this]{ return m_sidebarShown; });
    add("organize", "Organize by Conversation", "", [this]{ later([]{ App::EditSettings([](Settings &s){ s.organize = !s.organize; }); }); }, {},
        []{ return App::Data().settings.organize; });
    add("only-unread", "Only Unread Messages", "⌃L", [this]{
        m_onlyUnread = !m_onlyUnread;
        m_kept.clear();

        for (const std::string &key : m_list.selectedKeys())
            m_kept.insert(key);

        reloadList();
    }, {}, [this]{ return m_onlyUnread; });
    add("remote", "Load Remote Content", "", [this]{
        later([this]{ askRemote(*this, [this]{
            for (const auto &card : m_viewer.cards())
                card->loadRemote();
        }); }); }, [this]{
            return std::any_of(m_viewer.cards().begin(), m_viewer.cards().end(), [](const auto &c){ return c->body.blocked(); }); });

    add("get-mail", "Get All New Mail", "⌃⇧N", []{ App::Refresh(); }, has);
    add("older", "Get Older Messages", "", [this]{
        for (const auto &[account, box] : boxesOf(m_place))
            if (box->more)
                App::AskMore(account->id, box->name); }, [this]{
            const auto boxes { boxesOf(m_place) };
            return std::any_of(boxes.begin(), boxes.end(), [](const auto &b){ return b.second->more; }); });
    add("new-mailbox", "New Mailbox…", "", [this]{ later([this]{ nameMailbox(m_place, false); }); }, has);
    add("rename-mailbox", "Rename Mailbox…", "", [this]{ later([this]{ nameMailbox(m_place, true); }); }, mailbox);
    add("delete-mailbox", "Delete Mailbox…", "", [this]{ later([this]{ deleteMailbox(m_place); }); }, mailbox);

    for (const auto &[id, title, role, question] : { std::tuple { "empty-trash", "Erase Deleted Items…", Role::Trash, "Are you sure you want to erase the deleted messages permanently?" },
                                                     { "empty-junk", "Erase Junk Mail…", Role::Junk, "Are you sure you want to erase the junk messages permanently?" } })
        add(id, title, "", [this, role = role, question = std::string(question)]{ later([this, role, question]{
            // Only of the account being seen, if one is
            std::vector<std::string> keys;

            for (const auto &[account, box] : boxesOf({ role, {}, {} }))
                if (m_place.account.empty() || m_place.account == account->id)
                    if (const auto it { account->messages.find(box->name) }; it != account->messages.end())
                        for (const Message &m : it->second)
                            keys.push_back(m.key());

            if (keys.empty())
                return tell("There’s nothing to erase.", "");

            ask(question, Count(keys.size(), "message is", "messages are") + " erased" + (m_place.account.empty() ? "" : " from “" + App::AccountName(m_place.account) + "”") + ". You can’t undo this.",
                { "Cancel", "Erase" }, [keys](size_t button){
                    if (button == 1)
                        App::Erase(keys);
                });
            }); }, has);

    for (const auto &[id, title, shortcut, role] : { std::tuple { "go-inbox", "Go to Inbox", "⌃1", Role::Inbox }, { "go-flagged", "Go to Flagged", "⌃2", Role::Flagged },
                                                     { "go-drafts", "Go to Drafts", "⌃3", Role::Drafts }, { "go-sent", "Go to Sent", "⌃4", Role::Sent } })
        add(id, title, shortcut, [this, role = role]{ later([this, role]{ go({ role, {}, {} }); }); }, has);

    add("send", "Send", "⌃⇧D", [this]{
        if (ComposeWindow *c { activeComposer() })
            later([c]{ c->send(); }); }, writing);
    add("save-draft", "Save as Draft", "⌃S", [this]{
        if (ComposeWindow *c { activeComposer() })
            c->save(); }, writing);

    for (const auto &[id, title, shortcut] : std::initializer_list<std::tuple<const char*, const char*, const char*>> {
             { "bold", "Bold", "⌃B" }, { "italic", "Italic", "⌃I" }, { "underline", "Underline", "⌃U" }, { "strike", "Strikethrough", "" }, { "bigger", "Bigger", "⌃+" }, { "smaller", "Smaller", "⌃-" },
             { "left", "Align Left", "" }, { "center", "Center", "" }, { "right", "Align Right", "" }, { "justify", "Justify", "" },
             { "bullets", "Bulleted List", "" }, { "numbers", "Numbered List", "" }, { "indent", "Increase Indentation", "⌃]" }, { "outdent", "Decrease Indentation", "⌃[" },
             { "quote", "Increase Quote Level", "" }, { "unquote", "Decrease Quote Level", "" }, { "plain", "Remove Style", "⌃⇧T" } })
        add(std::string("format-") + id, title, shortcut, [this, id = std::string(id)]{
            if (ComposeWindow *c { activeComposer() })
                later([c, id]{ c->format(id); }); }, writing);

    add("format-bar", "Show Format Bar", "", [this]{ later([]{ App::EditSettings([](Settings &s){ s.formatBar = !s.formatBar; }); }); }, {},
        []{ return App::Data().settings.formatBar; });
    add("reply", "Reply", "⌃R", message("reply"), [=]{ return one() && received(); });
    add("reply-all", "Reply All", "⌃⇧R", message("reply-all"), [=]{ return one() && received(); });
    add("forward", "Forward", "⌃⇧F", message("forward"), [=]{ return one() && received(); });
    add("read", "Mark as Unread", "⌃⇧U", message("read"), some);
    add("flag", "Flag", "⌃⇧L", message("flag"), received);
    add("junk", "Move to Junk", "⌃⇧J", message("junk"), received);
    add("archive", "Archive", "⌃⌥A", message("archive"), [=, this]{ return received() && roleOf(m_place) != Role::Archive; });
    add("move", "Move to", "", {}, received);
    add("open", "Open in New Window", "⌃O", [this]{ later([this]{
        size_t n { 0 };

        for (const std::string &id : m_list.selection())
            if (n++ < MaxSeparate)
                m_list.onOpen(id); }); }, some);
    add("source", "Raw Source", "⌃⌥U", [this]{ later([this]{
        const Message *m { App::Data().message(m_list.selection().front()) };

        if (!m || !m->loaded)
            return;

        Attachment a;
        a.name = "Raw Source.txt";
        a.data = ReadFile(Files(m->account).messagePath(m->ref));
        App::OpenFile(a); }); }, one);

    add("minimize", "Minimize", "⌃M", [this]{ setMinimized(); });
    add("zoom-window", "Zoom", "", [this]{ setMaximized(!maximized()); });
    add("help", "Mail Help", "", [this]{ later([this]{
        tell("Mail", "Read, write and keep your mail. The Internet accounts with Mail turned on in System Settings are shown here and kept up to date, even while Mail is closed."); }); });
}

void MailWindow::add(const std::string &id, const std::string &title, const std::string &shortcut, std::function<void()> run,
                         std::function<bool()> enabled, std::function<bool()> checked) noexcept
{
    Command c;
    c.title = title;
    c.shortcut = shortcut;
    c.run = std::move(run);
    c.enabled = std::move(enabled);
    c.checked = std::move(checked);

    // "⌃⇧Z": modifiers, then the key
    std::string rest { shortcut };
    const auto strip { [&rest](const std::string &prefix){
        if (rest.starts_with(prefix) && rest.size() > prefix.size())
        {
            rest.erase(0, prefix.size());
            return true;
        }
        return false;
    } };

    for (bool any { true }; any; )
    {
        any = false;
        if (strip("⌃")) { c.ctrl = true; any = true; }
        if (strip("⇧")) { c.shift = true; any = true; }
        if (strip("⌥")) { c.alt = true; any = true; }
    }

    c.key = shortcut.empty() ? 0 : KeyOf(rest);
    m_commands[id] = std::move(c);
    m_commandOrder.push_back(id);
}

void MailWindow::command(const std::string &id) noexcept
{
    const auto it { m_commands.find(id) };

    if (it == m_commands.end() || !it->second.run || (it->second.enabled && !it->second.enabled()))
        return;

    it->second.run();
    updateMenuBar();
}

void MailWindow::buildMenuBar() noexcept
{
    auto heaven { App::Heaven() };

    if (!heaven)
        return;

    m_topbar = HNTopbar::Make();

    if (!m_topbar)
        return;

    const std::vector<std::pair<std::string, std::vector<std::string>>> menus {
        { "File", { "new-message", "-", "open-file", "save-as", "save-attachments", "-", "close" } },
        { "Edit", { "undo", "undo-send", "-", "copy", "select-all", "trash", "-", "find", "attach" } },
        { "View", { "sidebar", "-", "organize", "only-unread", "-", "remote" } },
        { "Mailbox", { "get-mail", "older", "-", "new-mailbox", "rename-mailbox", "delete-mailbox", "-", "empty-trash", "empty-junk", "-", "go-inbox", "go-flagged", "go-drafts", "go-sent" } },
        { "Message", { "send", "save-draft", "-", "reply", "reply-all", "forward", "-", "read", "flag", "junk", "archive", "-", "open", "source" } },
        { "Format", { "format-bar", "-", "format-bold", "format-italic", "format-underline", "format-strike", "-", "format-bigger", "format-smaller", "-", "format-left", "format-center", "format-right", "format-justify", "-",
                      "format-bullets", "format-numbers", "format-indent", "format-outdent", "-", "format-quote", "format-unquote", "-", "format-plain" } },
        { "Window", { "minimize", "zoom-window" } },
        { "Help", { "help" } } };

    for (const auto &[menuTitle, ids] : menus)
    {
        auto menu { HNMenu::Make(menuTitle, "", true, m_topbar.get()) };

        if (!menu)
            continue;

        m_menuObjects.emplace_back(menu);
        menu->onAboutToShow.subscribe(this, [this](HNMenu*){ updateMenuBar(); });

        for (const auto &id : ids)
        {
            if (id == "-")
            {
                m_menuObjects.emplace_back(HNDivider::Make("", menu.get()));
                continue;
            }

            const Command &c { m_commands[id] };

            if (c.checked)
            {
                if (auto toggle { HNToggle::Make(c.title, "", c.shortcut, c.checked(), true, menu.get()) })
                {
                    toggle->onClicked.subscribe(this, [this, id](HNObject*){ command(id); });
                    m_menuToggles.emplace_back(id, toggle);
                }
                continue;
            }

            if (auto action { HNAction::Make(c.title, "", c.shortcut, true, menu.get()) })
            {
                action->onClicked.subscribe(this, [this, id](HNObject*){ command(id); });
                m_menuActions.emplace_back(id, action);
            }
        }
    }
}

void MailWindow::updateMenuBar() noexcept
{
    auto heaven { App::Heaven() };

    if (!heaven || !m_topbar)
        return;

    const auto keys { m_list.selectedKeys() };
    const auto any { [&keys](Flag flag, bool has){
        return std::any_of(keys.begin(), keys.end(), [=](const std::string &k){ const Message *m { App::Data().message(k) }; return m && m->has(flag) == has; }); } };
    const auto unread { [&any]{ return any(Flag::Seen, false); } };
    const auto flagged { [&any]{ return any(Flag::Flagged, true); } };

    for (auto &[id, action] : m_menuActions)
    {
        const Command &c { m_commands[id] };
        action->setEnabled(!c.enabled || c.enabled());

        if (id == "undo")
            action->setTitle(App::UndoName());
        else if (id == "read")
            action->setTitle(unread() ? "Mark as Read" : "Mark as Unread");
        else if (id == "flag")
            action->setTitle(flagged() ? "Unflag" : "Flag");
        else if (id == "junk")
            action->setTitle(roleOf(m_place) == Role::Junk ? "Move to Inbox (Not Junk)" : "Move to Junk");
    }

    for (auto &[id, toggle] : m_menuToggles)
        toggle->setChecked(m_commands[id].checked());

    heaven->commit();
}

bool MailWindow::shortcut(const CZKeyboardKeyEvent &e) noexcept
{
    const uint32_t code { e.code == KEY_DELETE ? uint32_t(KEY_BACKSPACE) : e.code };
    const bool typing { dynamic_cast<AKCoreTextEditor*>(scene().keyboardFocus()) != nullptr };
    const auto [ctrl, shift, alt] { HeldKeys() };

    // Out of the search
    if (typing && (code == KEY_ESC || code == KEY_DOWN) && !ctrl)
    {
        if (code == KEY_ESC)
            m_search.clear();

        setKeyboardFocus(true);

        if (code == KEY_DOWN)
            m_list.move(1, false);
        return true;
    }

    // Typing in a field: those keys are its own
    if (typing && (!ctrl || code == KEY_A || code == KEY_C || code == KEY_X || code == KEY_V || code == KEY_Z || code == KEY_BACKSPACE))
        return false;

    for (const auto &id : m_commandOrder)
        if (const Command &c { m_commands[id] }; c.key != 0 && c.key == code && c.ctrl == ctrl && c.shift == shift && c.alt == alt)
        {
            command(id);
            return true;
        }

    if (ctrl || alt || typing)
        return false;

    if (code == KEY_UP || code == KEY_DOWN)
        m_list.move(code == KEY_UP ? -1 : 1, shift);
    else if (code == KEY_ENTER || code == KEY_KPENTER)
        command("open");
    else if (code == KEY_SPACE)
    {
        // Through the message, then to the next one
        if (!shift && m_viewer.atEnd())
            m_list.move(1, false);
        else
            m_viewer.scrollBy((shift ? -0.85f : 0.85f) * float(m_viewer.worldRect().height()));
    }
    else if (code == KEY_PAGEDOWN || code == KEY_PAGEUP)
        m_viewer.scrollBy((code == KEY_PAGEUP ? -0.85f : 0.85f) * float(m_viewer.worldRect().height()));
    else
        return false;

    return true;
}

void MailWindow::keyboardKeyEvent(const CZKeyboardKeyEvent &e)
{
    BaseWindow::keyboardKeyEvent(e);

    if (e.isPressed)
        shortcut(e);
}

}

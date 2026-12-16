#include <App/MessageWindow.h>
#include <App/App.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/Events/CZKeyboardKeyEvent.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <linux/input-event-codes.h>

#include <CZ/Core/CZKeymap.h>
#include <CZ/Core/CZCore.h>

using namespace CZ;

namespace ML
{

MessageWindow::MessageWindow(const std::string &key, std::shared_ptr<const Mail> file) noexcept : m_key(key)
{
    layout().setFlexDirection(YGFlexDirectionColumn);
    layout().setWidth(700.f);
    layout().setHeight(600.f);
    setMinSize(SkISize::Make(420, 300));

    m_main.layout().setFlex(1.f);
    m_main.layout().setWidthPercent(100.f);
    m_main.layout().setFlexDirection(YGFlexDirectionColumn);
    m_main.setColor(AKTheme::WindowBackground);
    viewer.setParent(&m_main);
    m_bar.layout().setHeight(44.f);
    m_bar.layout().setFlexShrink(0.f);
    m_bar.layout().setAlignItems(YGAlignCenter);
    m_bar.layout().setPadding(YGEdgeHorizontal, 12.f);
    m_bar.layout().setGap(YGGutterColumn, 8.f);
    m_bar.userCaps.add(UCWindowMove);
    m_space.layout().setFlex(1.f);
    m_space.layout().setFlexShrink(1.f);
    m_space.userCaps.add(UCWindowMove);
    m_title.setPassive();
    m_title.setFontSize(13.f);
    m_title.setFontStyle({ SkFontStyle::kSemiBold_Weight, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant });
    m_title.setTruncates(true);
    m_title.layout().setFlexShrink(1.f);
    viewer.layout().setFlex(1.f);

    if (!file)
        for (const auto &[icon, command] : { std::pair { "archive", "archive" }, { "delete", "trash" }, { "reply", "reply" }, { "reply_all", "reply-all" }, { "forward", "forward" } })
        {
            auto &b { m_tools.emplace_back(std::make_unique<AKToolbarButton>(icon, &m_bar)) };
            b->onClick.subscribe(this, [this, command = std::string(command)](const CZPointerButtonEvent &){
                if (onCommand)
                    onCommand(command);
            });
        }

    if (file)
    {
        viewer.showFile(file);
        setTitle(file->subject.empty() ? "(No Subject)" : file->subject);
        m_title.setText(title());
    }

    setKeyboardFocus(true);
}

bool MessageWindow::reload() noexcept
{
    if (m_key.empty())
        return true;

    const Message *m { App::Data().message(m_key) };

    if (!m)
        return false;

    m_key = m->key();
    setTitle(m->subject.empty() ? "(No Subject)" : m->subject);
    m_title.setText(title());
    viewer.show({ m }, m_key, "");
    return true;
}

void MessageWindow::keyboardKeyEvent(const CZKeyboardKeyEvent &e)
{
    BaseWindow::keyboardKeyEvent(e);

    if (!e.isPressed)
        return;

    auto keymap { CZCore::Get()->keymap() };
    const bool ctrl { keymap && keymap->ctrl() }, shift { keymap && keymap->shift() }, alt { keymap && keymap->alt() };

    if (!ctrl)
        return;

    if (e.code == KEY_W)
        later([this]{ setMapped(false); });
    else if (e.code == KEY_C)
        viewer.hasSelection() ? App::Copy(viewer.selectedText()) : void();
    else if (e.code == KEY_A && !shift)
        viewer.selectAll();
    else if (e.code == KEY_M)
        setMinimized();
    else if (onCommand && !m_key.empty())
    {
        if (e.code == KEY_R)
            onCommand(shift ? "reply-all" : "reply");
        else if (e.code == KEY_F && shift)
            onCommand("forward");
        else if (e.code == KEY_BACKSPACE)
            onCommand("trash");
    }
}

}

#include <App/BaseWindow.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKScene.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/CZCore.h>
#include <CZ/Core/CZKeymap.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <xkbcommon/xkbcommon-names.h>
#include <xkbcommon/xkbcommon.h>

using namespace CZ;

namespace ML
{

BaseWindow::BaseWindow() noexcept
{
    setKeyboardFocusable(true);
    m_laterTimer.setCallback([this](CZTimer*){
        for (auto &fn : std::exchange(m_later, {}))
            fn();
    });
    onMappedChanged.subscribe(this, [this]{
        if (mapped() && !scene().keyboardFocus())
            setKeyboardFocus(true);
    });
}

BaseWindow::~BaseWindow() noexcept
{
    m_dialog.reset();
}

void BaseWindow::later(std::function<void()> fn) noexcept
{
    m_later.emplace_back(std::move(fn));
    m_laterTimer.start(0); // Also from one of them (the timer is running then)
}

void BaseWindow::showMenu(const CZPointerButtonEvent &e, std::function<void(MMenu&)> fill) noexcept
{
    std::shared_ptr<CZInputEvent> press { std::static_pointer_cast<CZInputEvent>(e.copy()) };
    later([this, press, fill = std::move(fill), p { AKApp::Get()->pointer().pos() }]{
        m_menu.setMapped(false);
        m_menu.clear();
        fill(m_menu);
        m_menu.setParent(this);
        m_menu.layout().setWidthAuto();
        m_menu.layout().setHeightAuto();
        m_menu.setAnchorRect(SkIRect::MakeXYWH(int(p.x()) - worldRect().x(), int(p.y()) - worldRect().y(), 1, 1));
        m_menu.setAnchor(MPopup::Anchor::BottomRight);
        m_menu.setGravity(MPopup::Gravity::BottomRight);
        m_menu.setConstraintAdjustment(MPopup::SlideX | MPopup::SlideY | MPopup::FlipX | MPopup::FlipY | MPopup::ResizeY);
        m_menu.setOffset(0, 0);
        m_menu.setGrab(press.get());
        m_menu.setMapped(true);
    });
}

void BaseWindow::tell(const std::string &title, const std::string &message) noexcept
{
    auto d { std::make_unique<MDialog>(title, message) };
    d->setIcon("mail", AKTheme::SystemBlue);
    d->addButton("OK", MDialog::Role::Default);
    dialog(std::move(d));
}

void BaseWindow::ask(const std::string &title, const std::string &message, const std::vector<std::string> &buttons,
                     std::function<void(size_t)> then) noexcept
{
    auto d { std::make_unique<MDialog>(title, message) };
    d->setIcon("mail", AKTheme::SystemBlue);

    for (size_t i = 0; i < buttons.size(); i++)
    {
        const MDialog::Role role { i == 0 ? MDialog::Role::Cancel : i + 1 == buttons.size() ? MDialog::Role::Default : MDialog::Role::Normal };
        d->addButton(buttons[i], role, [this, then, i]{
            later([then, i]{ then(i); });
            return true;
        });
    }

    dialog(std::move(d));
}

void BaseWindow::dialog(std::unique_ptr<MDialog> d) noexcept
{
    if (m_dialog)
        m_dialog->setMapped(false);

    m_dialog = std::move(d);
    m_dialog->open(*this);
}

void BaseWindow::pointerButtonEvent(const CZPointerButtonEvent &e)
{
    MToplevel::pointerButtonEvent(e);

    // A click out of a field leaves the keyboard to no one: then the shortcuts wouldn't come
    if (e.pressed && !scene().keyboardFocus())
        setKeyboardFocus(true);
}

BaseWindow::Held BaseWindow::HeldKeys() noexcept
{
    auto keymap { CZCore::Get()->keymap() };
    const auto held { [&keymap](const char *mod){
        return keymap && xkb_state_mod_name_is_active(keymap->state(), mod, XKB_STATE_MODS_DEPRESSED) > 0;
    } };
    return { held(XKB_MOD_NAME_CTRL), held(XKB_MOD_NAME_SHIFT), held(XKB_MOD_NAME_ALT) };
}

}

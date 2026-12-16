#ifndef ML_BASEWINDOW_H
#define ML_BASEWINDOW_H

#include <Model/Files.h>
#include <CZ/Marco/Roles/MDialog.h>
#include <CZ/Marco/Roles/MMenu.h>
#include <CZ/Marco/Roles/MToplevel.h>
#include <CZ/Core/CZTimer.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ML
{

/// What Mail's windows share: their menus and questions.
class BaseWindow : public CZ::MToplevel
{
public:
    // Mail's, not the window's
    using Role = ML::Role;
    using Change = ML::Change;

    BaseWindow() noexcept;
    ~BaseWindow() noexcept;

    void ask(const std::string &title, const std::string &message, const std::vector<std::string> &buttons,
             std::function<void(size_t button)> then) noexcept;
    void tell(const std::string &title, const std::string &message) noexcept;
    void dialog(std::unique_ptr<CZ::MDialog> dialog) noexcept;

    /// From the event loop.
    void later(std::function<void()> fn) noexcept;

    /// Fills the menu and shows it at the pointer, once the press @p e reached the window (it closes its popups on press).
    void showMenu(const CZ::CZPointerButtonEvent &e, std::function<void(CZ::MMenu &menu)> fill) noexcept;

protected:
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;

    struct Held { bool ctrl, shift, alt; };
    static Held HeldKeys() noexcept;

private:
    CZ::MMenu m_menu;
    std::unique_ptr<CZ::MDialog> m_dialog;
    CZ::CZTimer m_laterTimer;
    std::vector<std::function<void()>> m_later;
};

}

#endif // ML_BASEWINDOW_H

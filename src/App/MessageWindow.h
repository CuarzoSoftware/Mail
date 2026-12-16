#ifndef ML_MESSAGEWINDOW_H
#define ML_MESSAGEWINDOW_H

#include <App/BaseWindow.h>
#include <App/MessageViewer.h>
#include <CZ/AK/Nodes/AKSolidColor.h>
#include <CZ/AK/Nodes/AKToolbarButton.h>
#include <CZ/AK/Nodes/AKWindowButtonGroup.h>

namespace ML
{

/// A message in its own window: one of a mailbox, or a file.
class MessageWindow final : public BaseWindow
{
public:
    explicit MessageWindow(const std::string &key, std::shared_ptr<const Mail> file = nullptr) noexcept;

    /// False: it's gone.
    bool reload() noexcept;

    const std::string &key() const noexcept { return m_key; }
    MessageViewer viewer;
    std::function<void(const std::string &command)> onCommand;

protected:
    void keyboardKeyEvent(const CZ::CZKeyboardKeyEvent &e) override;

private:
    std::string m_key;
    CZ::AKSolidColor m_main { 0, this };
    CZ::AKContainer m_bar { YGFlexDirectionRow, false, &m_main };
    CZ::AKWindowButtonGroup m_buttons { &m_bar };
    CZ::AKContainer m_space { YGFlexDirectionRow, false, &m_bar };
    CZ::AKText m_title { "", &m_space };
    std::vector<std::unique_ptr<CZ::AKToolbarButton>> m_tools;
};

}

#endif // ML_MESSAGEWINDOW_H

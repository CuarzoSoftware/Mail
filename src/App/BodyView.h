#ifndef ML_BODYVIEW_H
#define ML_BODYVIEW_H

#include <Model/Mime.h>
#include <CZ/AK/Nodes/AKContainer.h>
#include <CZ/AK/Nodes/AKRoundSolidColor.h>
#include <CZ/Core/CZTimer.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <functional>
#include <memory>
#include <string>

namespace ML
{

/**
 * The text of a message, as tall as it is: it can be selected and copied, and its links opened.
 *
 * It's a web page (see AKWebView) made to be safe to look at: its scripts don't run, nothing is asked of
 * the web unless it's told to, and it never goes to another page. It isn't scrolled by itself, it's in something
 * that is.
 *
 * The page is laid out by another process, so its height comes a bit later (see ready() and onResized), and so does
 * what's selected in it.
 */
class BodyView final : public CZ::AKContainer
{
public:
    BodyView(CZ::AKNode *parent = nullptr) noexcept;
    ~BodyView() noexcept;

    /// The web process and the session of all of them, before the app ends.
    static void Unload() noexcept;

    /// The message of a page of WebKit's (see AttachedPicture()).
    static std::shared_ptr<const Mail> MailOf(void *page) noexcept;

    /// @p remote: with the pictures of the web.
    void setMail(std::shared_ptr<const Mail> mail, bool remote) noexcept;
    bool empty() const noexcept { return !m_mail; }

    /// Its height is known (or it isn't expected anymore).
    bool ready() const noexcept { return !m_mail || m_ready; }

    /// There are pictures of the web it doesn't show. Told by onBlocked.
    bool blocked() const noexcept { return m_blocked; }
    bool remote() const noexcept { return m_remote; }

    /// Its height follows.
    void setWidth(float width) noexcept;

    /// What's in view, from its top.
    void showRange(float top, float bottom) noexcept;

    bool hasSelection() const noexcept { return !m_selection.empty(); }
    const std::string &selectedText() const noexcept { return m_selection; }
    void selectAll() noexcept;
    void clearSelection() noexcept;

    std::function<void(const std::string &url)> onLink;
    std::function<void(float y)> onAnchor;  ///< A link to a part of the message, at that height
    std::function<void()> onPressed;        ///< The keyboard goes to it
    std::function<void()> onResized;
    std::function<void()> onBlocked;
    std::function<void(const std::string &link, const CZ::CZPointerButtonEvent &e)> onContextMenu;

protected:
    void colorSchemeEvent(const CZ::CZColorSchemeEvent &e) override;

private:
    class Page;
    friend class Page;

    static constexpr float PaperPadding { 10.f };

    /// The tallest page, in pixels: GPUs don't draw much taller ones. Longer messages are scrolled inside of it.
    static constexpr int MaxPixels { 16000 };

    void load() noexcept;
    void place() noexcept;
    void setReady() noexcept;
    void measured(float width, float height, float viewport) noexcept;
    void crashed() noexcept;
    float padding() const noexcept { return m_paper ? PaperPadding : 0.f; }

    std::shared_ptr<const Mail> m_mail;
    CZ::AKRoundSolidColor m_back { SK_ColorWHITE, CZ::CZBorderRadius::Make(6), this }; // The paper
    std::unique_ptr<Page> m_page;
    CZ::CZTimer m_patience, m_again;
    std::string m_selection;
    bool m_remote { false }, m_blocked { false }, m_ready { false };
    bool m_paper { false };     // In the dark: over white, it chose its colors
    int m_crashes { 0 };
    float m_width { 0.f }, m_height { 0.f }, m_top { 0.f }, m_bottom { 0.f };
};

}

#endif // ML_BODYVIEW_H

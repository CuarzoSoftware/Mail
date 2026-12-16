#ifndef ML_BODYVIEW_H
#define ML_BODYVIEW_H

#include <App/HtmlDocument.h>
#include <CZ/AK/Nodes/AKCanvas.h>
#include <CZ/AK/Nodes/AKContainer.h>
#include <CZ/Core/CZTimer.h>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace ML
{

/**
 * The text of a message, as tall as it is: it can be selected and copied, and its links opened.
 *
 * It's painted in tiles, only the ones in view (see showRange()): messages can be very long.
 */
class BodyView final : public CZ::AKContainer
{
public:
    BodyView(CZ::AKNode *parent = nullptr) noexcept;
    ~BodyView() noexcept;

    void setMail(std::shared_ptr<const Mail> mail, bool remote) noexcept;
    bool empty() const noexcept { return !m_mail; }

    /// There are pictures of the web it doesn't show.
    bool blocked() const noexcept { return m_document && m_document->blocked(); }
    bool remote() const noexcept { return m_remote; }

    /// Its height follows.
    void setWidth(float width) noexcept;

    /// What's in view, in surface coordinates.
    void showRange(float top, float bottom) noexcept;

    bool hasSelection() const noexcept { return m_document && m_document->hasSelection(); }
    std::string selectedText() const noexcept { return m_document ? m_document->selectedText() : std::string(); }
    void selectAll() noexcept;
    void clearSelection() noexcept;

    std::function<void(const std::string &url)> onLink;
    std::function<void()> onPressed;    ///< The keyboard goes to it
    std::function<void()> onResized;
    std::function<void(const std::string &link, const CZ::CZPointerButtonEvent &e)> onContextMenu;

protected:
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;
    void pointerMoveEvent(const CZ::CZPointerMoveEvent &e) override;
    void colorSchemeEvent(const CZ::CZColorSchemeEvent &e) override;

private:
    static constexpr int TileHeight { 400 };
    static constexpr float PaperPadding { 10.f };

    class Tile final : public CZ::AKCanvas
    {
    public:
        Tile(BodyView &body, int index) noexcept;
    protected:
        void draw(SkCanvas &canvas, const SkSize &size) override;
    private:
        BodyView &m_body;
        int m_index;
    };

    void make() noexcept;
    void relayout() noexcept;
    void redraw() noexcept;
    float padding() const noexcept { return m_document && m_document->paper() && m_dark ? PaperPadding : 0.f; }
    SkPoint pos() const noexcept;

    std::shared_ptr<const Mail> m_mail;
    std::unique_ptr<HtmlDocument> m_document;
    std::map<int, std::unique_ptr<Tile>> m_tiles;
    CZ::CZTimer m_pictures; // Several come at once
    bool m_remote { false }, m_dark { false };
    float m_width { 0.f }, m_height { 0.f }, m_top { 0.f }, m_bottom { 0.f };

    bool m_selecting { false }, m_moved { false };
    SkPoint m_press {};
    HtmlDocument::Position m_anchor;
    CZ::UInt64 m_lastMs { 0 };
    int m_clicks { 0 };
};

}

#endif // ML_BODYVIEW_H

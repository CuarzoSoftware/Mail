#ifndef ML_MESSAGELIST_H
#define ML_MESSAGELIST_H

#include <App/Still.h>
#include <Model/Store.h>
#include <CZ/AK/Nodes/AKCanvas.h>
#include <CZ/AK/Nodes/AKListView.h>
#include <CZ/Core/CZSignal.h>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace ML
{

/**
 * The messages of a mailbox, or its conversations, the last ones first: who, when, what and how it
 * starts, as macOS's Mail.
 *
 * Several can be selected (Ctrl, Shift), and dragged to a mailbox.
 */
class MessageList final : public Still<CZ::AKListView>
{
public:
    MessageList(CZ::AKNode *parent = nullptr) noexcept;

    static constexpr float RowHeight { 78.f };

    struct Item
    {
        std::string id;                 ///< Message::key() of the last one
        std::vector<std::string> keys;  ///< All of them (in this mailbox), the last one first
        size_t count { 1 };             ///< In the conversation, wherever they are
        std::string who, date, subject, preview;
        bool unread { false }, flagged { false }, attachments { false }, answered { false }, forwarded { false }, failed { false };
        bool operator==(const Item &) const noexcept = default;
    };

    /// Shows @p items (the ones selected that are still there stay so).
    void setItems(std::vector<Item> items) noexcept;
    const std::vector<Item> &items() const noexcept { return m_items; }
    const Item *item(const std::string &id) const noexcept;

    /// In the order they're shown.
    std::vector<std::string> selection() const noexcept;
    std::vector<std::string> selectedKeys() const noexcept;     ///< Their messages
    void select(const std::vector<std::string> &ids, bool reveal = true) noexcept;
    void selectAll() noexcept;

    /// The one that has the message @p key (empty: none).
    std::string itemOf(const std::string &key) const noexcept;

    /// The one to select once the ones selected go.
    std::string afterSelection() const noexcept;

    /// Moves the selection (@p extend: adds to it).
    void move(int by, bool extend) noexcept;

    CZ::CZSignal<> onSelectionChanged;

    std::function<void(const std::string &id)> onOpen;                                          ///< Double-clicked
    std::function<void(const std::string &id, const CZ::CZPointerButtonEvent &e)> onContextMenu;   ///< Empty: none under the pointer
    std::function<void(SkPoint pos)> onDrag;        ///< Of the selected ones, while it moves (surface coordinates)
    std::function<void(bool done)> onDragEnd;

protected:
    void pointerButtonEvent(const CZ::CZPointerButtonEvent &e) override;
    void pointerMoveEvent(const CZ::CZPointerMoveEvent &e) override;
    void windowStateEvent(const CZ::CZWindowStateEvent &e) override;

private:
    class Row final : public CZ::AKCanvas
    {
    public:
        Row(MessageList &list) noexcept;
        void show(size_t index) noexcept { m_index = index; redraw(); }
    protected:
        void draw(SkCanvas &canvas, const SkSize &size) override;
    private:
        MessageList &m_list;
        size_t m_index { 0 };
    };

    static constexpr size_t None { SIZE_MAX };
    size_t indexOf(const std::string &id) const noexcept;
    size_t underPointer() const noexcept;
    void changed(const std::set<std::string> &before) noexcept;

    std::vector<Item> m_items;
    std::set<std::string> m_selected;
    std::string m_anchor, m_cursor;     // Where a selection of several starts, and ends
    std::string m_pressed;              // Selected already: only it once released (it may be dragged)
    SkPoint m_pressPos {};
    bool m_canDrag { false }, m_dragging { false };
    std::string m_lastClick;
    CZ::UInt64 m_lastClickMs { 0 };
};

}

#endif // ML_MESSAGELIST_H

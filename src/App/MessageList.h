#ifndef ML_MESSAGELIST_H
#define ML_MESSAGELIST_H

#include <Model/Store.h>
#include <CZ/AK/Nodes/AKCanvas.h>
#include <CZ/AK/Nodes/AKSelectableList.h>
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
class MessageList final : public CZ::AKSelectableList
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

    std::vector<std::string> selectedKeys() const noexcept;     ///< Their messages

    /// The one that has the message @p key (empty: none).
    std::string itemOf(const std::string &key) const noexcept;

    /// The one to select once the ones selected go.
    std::string afterSelection() const noexcept;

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

    std::vector<Item> m_items;
};

}

#endif // ML_MESSAGELIST_H

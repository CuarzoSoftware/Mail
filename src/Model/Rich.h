#ifndef ML_RICH_H
#define ML_RICH_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ML
{

/// A text with styles, as it's written: what the editor has, between messages in HTML and plain text.
struct Rich
{
    struct Style
    {
        bool bold { false }, italic { false }, underline { false }, strike { false };
        std::string family;         ///< Empty: whatever the reader has
        float size { 0.f };         ///< In px, 0: the reader's
        uint32_t color { 0 };       ///< ARGB, 0: the reader's
        std::string link;
        std::string picture;        ///< The Content-ID of the one that goes here (the run has no text)
        int width { 0 };            ///< Of the picture, in px (0: as it is)
        bool operator==(const Style &) const noexcept = default;
    };

    struct Run
    {
        std::string text;
        Style style;
        bool operator==(const Run &) const noexcept = default;
    };

    enum class Align : uint8_t { Left, Center, Right, Justify };
    enum class List : uint8_t { None, Bullets, Numbers };

    struct Line
    {
        Align align { Align::Left };
        List list { List::None };
        uint8_t indent { 0 }, quote { 0 };
        std::vector<Run> runs {};

        void add(std::string_view text, const Style &style) noexcept;
        void add(std::string_view text) noexcept;
        bool empty() const noexcept { return runs.empty(); }
        bool operator==(const Line &) const noexcept = default;
    };

    std::vector<Line> lines;

    /// "> " lines are quotes.
    static Rich FromText(std::string_view text) noexcept;

    /// What can be edited of @p html: its text, styles, lists, quotes and the pictures that came with it.
    static Rich FromHtml(std::string_view html) noexcept;

    std::string text() const noexcept;
    std::string html() const noexcept;

    /// All of it is said by its text: no need of HTML.
    bool plain() const noexcept;

    /// The Content-ID of its pictures.
    std::vector<std::string> pictures() const noexcept;

    void add(Rich other) noexcept;
    bool operator==(const Rich &) const noexcept = default;
};

}

#endif // ML_RICH_H

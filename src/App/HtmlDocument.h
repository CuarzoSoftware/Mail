#ifndef ML_HTMLDOCUMENT_H
#define ML_HTMLDOCUMENT_H

#include <App/Loader.h>
#include <Model/Mime.h>
#include <litehtml.h>
#include <CZ/skia/core/SkCanvas.h>
#include <CZ/skia/core/SkFont.h>
#include <CZ/skia/core/SkImage.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ML
{

/**
 * The text of a message laid out and drawn (litehtml, with Skia), and what's selected in it.
 *
 * Pictures of the web aren't downloaded unless it's told so: they tell the sender the message was read.
 */
class HtmlDocument final : public litehtml::document_container
{
public:
    struct Look
    {
        SkColor text, link, secondary, selection;
        bool dark { false };
        bool operator==(const Look &) const noexcept = default;
    };

    HtmlDocument(std::shared_ptr<const Mail> mail, const Look &look, bool remote) noexcept;
    ~HtmlDocument() noexcept;

    /// It has its own colors: it's drawn over white.
    bool paper() const noexcept { return m_paper; }

    /// There are pictures of the web it doesn't show.
    bool blocked() const noexcept { return m_blocked; }

    /// Lays it out for @p width. Returns its height.
    float layout(float width) noexcept;
    float height() const noexcept { return m_height; }
    void draw(SkCanvas &canvas, const SkRect &clip) noexcept;

    /// A picture came: it has to be laid out again.
    std::function<void()> onPicture;

    /// The link at @p pos, empty if none.
    std::string linkAt(SkPoint pos) noexcept;

    /* Selection */

    struct Position
    {
        size_t run { 0 }, offset { 0 };
        auto operator<=>(const Position &) const noexcept = default;
    };

    Position positionAt(SkPoint pos) const noexcept;
    bool overText(SkPoint pos) const noexcept;
    void select(Position a, Position b) noexcept;
    void selectWord(Position at) noexcept;
    void selectLine(Position at) noexcept;
    void selectAll() noexcept;
    void clearSelection() noexcept { m_from = m_to = {}; }
    bool hasSelection() const noexcept { return m_from != m_to; }
    std::string selectedText() const noexcept;

private:
    struct FontItem { SkFont font; int ascent, descent, height; bool underline, strike, overline; std::unordered_map<std::string, int> widths; };
    struct Run { std::string text; SkRect rect; FontItem *font; };

    void record() noexcept;
    sk_sp<SkImage> picture(const std::string &url) noexcept;
    float offsetX(const Run &run, size_t offset) const noexcept;

    /* litehtml */

    litehtml::uint_ptr create_font(const char *faceName, int size, int weight, litehtml::font_style italic, unsigned int decoration, litehtml::font_metrics *fm) override;
    void delete_font(litehtml::uint_ptr font) override;
    int text_width(const char *text, litehtml::uint_ptr font) override;
    void draw_text(litehtml::uint_ptr hdc, const char *text, litehtml::uint_ptr font, litehtml::web_color color, const litehtml::position &pos) override;
    int pt_to_px(int pt) const override;
    int get_default_font_size() const override { return 13; }
    const char *get_default_font_name() const override { return "Inter"; }
    void draw_list_marker(litehtml::uint_ptr hdc, const litehtml::list_marker &marker) override;
    void load_image(const char *src, const char *baseurl, bool redraw_on_ready) override;
    void get_image_size(const char *src, const char *baseurl, litehtml::size &sz) override;
    void draw_background(litehtml::uint_ptr hdc, const std::vector<litehtml::background_paint> &bg) override;
    void draw_borders(litehtml::uint_ptr hdc, const litehtml::borders &borders, const litehtml::position &pos, bool root) override;
    void set_caption(const char *) override {}
    void set_base_url(const char *) override {}
    void link(const std::shared_ptr<litehtml::document> &, const litehtml::element::ptr &) override {}
    void on_anchor_click(const char *url, const litehtml::element::ptr &) override { m_clicked = url ? url : ""; }
    void set_cursor(const char *) override {}
    void transform_text(litehtml::string &text, litehtml::text_transform tt) override;
    void import_css(litehtml::string &, const litehtml::string &, litehtml::string &) override {}
    void set_clip(const litehtml::position &pos, const litehtml::border_radiuses &radius) override;
    void del_clip() override;
    void get_client_rect(litehtml::position &client) const override;
    litehtml::element::ptr create_element(const char *, const litehtml::string_map &, const std::shared_ptr<litehtml::document> &) override { return nullptr; }
    void get_media_features(litehtml::media_features &media) const override;
    void get_language(litehtml::string &language, litehtml::string &culture) const override;
    void split_text(const char *text, const std::function<void(const char*)> &word, const std::function<void(const char*)> &space) override;

    std::shared_ptr<const Mail> m_mail;
    Look m_look;
    bool m_remote { false }, m_paper { false }, m_blocked { false };
    std::shared_ptr<litehtml::document> m_document;
    std::map<std::string, sk_sp<SkImage>> m_pictures; // nullptr: not here (yet)
    std::shared_ptr<int> m_alive { std::make_shared<int>(0) };
    float m_width { 600.f }, m_height { 0.f }, m_scale { 1.f };
    SkCanvas *m_canvas {};
    bool m_recording { false };
    size_t m_drawn { 0 };
    std::vector<Run> m_runs;    // In the order they're read
    Position m_from, m_to;
    std::string m_clicked;
};

}

#endif // ML_HTMLDOCUMENT_H

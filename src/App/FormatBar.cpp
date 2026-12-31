#include <App/App.h>
#include <App/FormatBar.h>
#include <CZ/Marco/Roles/MColorPanel.h>
#include <CZ/AK/Nodes/AKButton.h>
#include <Model/Text.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKTheme.h>
#include <CZ/Core/Events/CZPointerButtonEvent.h>
#include <CZ/skia/core/SkFontMgr.h>
#include <CZ/skia/core/SkString.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <algorithm>
#include <cmath>

using namespace CZ;

namespace ML
{

static constexpr int DefaultSize { 13 };

/// The fonts to choose from: the ones most computers have (others may not be in the reader's), and the ones in this one.
static const std::vector<std::string> &Fonts() noexcept
{
    static const std::vector<std::string> fonts { []{
        std::vector<std::string> out { "Arial,sans-serif", "Comic Sans MS,sans-serif", "Courier New,monospace", "Georgia,serif", "Helvetica,sans-serif", "Tahoma,sans-serif",
                                       "Times New Roman,serif", "Trebuchet MS,sans-serif", "Verdana,sans-serif" };
        const auto has { [&out](const std::string &name){ return std::any_of(out.begin(), out.end(), [&name](const std::string &f){ return f.substr(0, f.find(',')) == name; }); } };

        if (const auto manager { AKApp::Get()->fontManager() })
            for (int i = 0; i < manager->countFamilies(); i++)
            {
                SkString name;
                manager->getFamilyName(i, &name);
                const std::string family { name.c_str() };

                // Not the ones for a script each, nor of symbols
                if (family.empty() || family[0] == '.' || family.find(',') != std::string::npos || family.starts_with("Noto ") || family.starts_with("Droid ") || has(family) ||
                    family.find("Symbol") != std::string::npos || family.find("Icons") != std::string::npos || family.find("Emoji") != std::string::npos || family.find("Dingbats") != std::string::npos)
                    continue;

                out.push_back(family);
            }

        // "X Light" when there's "X": the weights are the buttons'
        const std::vector<std::string> all { out };
        std::erase_if(out, [&all](const std::string &f){
            for (const char *weight : { " Thin", " Extra Light", " ExtraLight", " Light", " Medium", " SemiBold", " Semi Bold", " Demi", " Bold", " Extra Bold", " ExtraBold", " Black", " Heavy", " Condensed" })
                if (f.ends_with(weight) && std::find(all.begin(), all.end(), f.substr(0, f.size() - std::string_view(weight).size())) != all.end())
                    return true;
            return false;
        });

        std::sort(out.begin(), out.end(), [](const std::string &a, const std::string &b){ return CZStringUtils::Fold(a) < CZStringUtils::Fold(b); });
        out.insert(out.begin(), "");
        return out;
    }() };
    return fonts;
}

void FormatBar::Format(LetterEditor &editor, const std::string &what) noexcept
{
    const auto line { [&editor](auto change){ editor.applyLineStyle(change); } };
    const auto list { [&](AKLineStyle::List kind){
        const bool on { editor.currentLineStyle().list != kind };
        line([kind, on](AKLineStyle &l){ l.list = on ? kind : AKLineStyle::List::None; });
    } };
    const auto size { [&editor](int by){
        editor.applyStyle([by](AKCharStyle &s){ s.size = std::clamp((s.size > 0.f ? s.size : float(DefaultSize)) + float(by), 6.f, 200.f); }); } };

    if (what == "bold")             editor.toggleStyle(&AKCharStyle::bold);
    else if (what == "italic")      editor.toggleStyle(&AKCharStyle::italic);
    else if (what == "underline")   editor.toggleStyle(&AKCharStyle::underline);
    else if (what == "strike")      editor.toggleStyle(&AKCharStyle::strikethrough);
    else if (what == "bigger")      size(1);
    else if (what == "smaller")     size(-1);
    else if (what == "left")        line([](AKLineStyle &l){ l.align = AKLineStyle::Align::Left; });
    else if (what == "center")      line([](AKLineStyle &l){ l.align = AKLineStyle::Align::Center; });
    else if (what == "right")       line([](AKLineStyle &l){ l.align = AKLineStyle::Align::Right; });
    else if (what == "justify")     line([](AKLineStyle &l){ l.align = AKLineStyle::Align::Justify; });
    else if (what == "bullets")     list(AKLineStyle::List::Bullets);
    else if (what == "numbers")     list(AKLineStyle::List::Numbers);
    else if (what == "indent")      line([](AKLineStyle &l){ l.indent++; });
    else if (what == "outdent")     line([](AKLineStyle &l){ if (l.indent > 0) l.indent--; else l.list = AKLineStyle::List::None; });
    else if (what == "quote")       line([](AKLineStyle &l){ l.quote++; });
    else if (what == "unquote")     line([](AKLineStyle &l){ if (l.quote > 0) l.quote--; });
    else if (what == "plain")
    {
        // What's selected, as the rest (links and pictures stay)
        editor.applyStyle([](AKCharStyle &s){
            AKCharStyle plain;
            plain.link = std::move(s.link);
            plain.picture = std::move(s.picture);
            s = std::move(plain);
        });
    }
}

FormatBar::FormatBar(LetterEditor &editor, AKNode *parent) noexcept : AKContainer(YGFlexDirectionRow, false, parent), m_editor(editor)
{
    layout().setHeight(36.f);
    layout().setFlexShrink(0.f);
    layout().setAlignItems(YGAlignCenter);
    layout().setPadding(YGEdgeHorizontal, 12.f);
    layout().setGap(YGGutterColumn, 2.f);
    layout().setOverflow(YGOverflowHidden);

    for (AKSolidColor *l : { &m_line1, &m_line2, &m_line3 })
    {
        l->setColor(AKTheme::Separator);
        l->layout().setWidth(1.f);
        l->layout().setHeight(18.f);
        l->layout().setFlexShrink(0.f);
        l->layout().setMargin(YGEdgeHorizontal, 5.f);
    }

    m_bottom.setColor(AKTheme::Separator);
    m_bottom.layout().setPositionType(YGPositionTypeAbsolute);
    m_bottom.layout().setPosition(YGEdgeHorizontal, 0.f);
    m_bottom.layout().setPosition(YGEdgeBottom, 0.f);
    m_bottom.layout().setHeight(1.f);

    m_font.layout().setWidth(130.f);
    m_font.layout().setFlexShrink(1.f);
    m_font.layout().setMargin(YGEdgeRight, 4.f);
    m_size.layout().setWidth(52.f);
    m_size.layout().setFlexShrink(0.f);
    m_size.layout().setMargin(YGEdgeRight, 4.f);
    m_font.onSelected.subscribe(this, [this](size_t i){
        if (i < m_fonts.size())
            m_editor.applyStyle([family { m_fonts[i] }](AKCharStyle &s){ s.family = family; });
    });
    m_size.onSelected.subscribe(this, [this](size_t i){
        if (i < m_sizes.size())
            m_editor.applyStyle([size { m_sizes[i] }](AKCharStyle &s){ s.size = size == DefaultSize ? 0.f : float(size); });
    });

    for (const auto &[button, what] : { std::pair { &m_bold, "bold" }, { &m_italic, "italic" }, { &m_underline, "underline" }, { &m_strike, "strike" }, { &m_left, "left" }, { &m_center, "center" },
                                        { &m_right, "right" }, { &m_bullets, "bullets" }, { &m_numbers, "numbers" }, { &m_less, "outdent" }, { &m_more, "indent" } })
    {
        button->layout().setFlexShrink(0.f);
        App::SetHelpTag(button, what);
        button->onClick.subscribe(this, [this, what = std::string(what)](const CZPointerButtonEvent &){ Format(m_editor, what); });
    }

    keepFocus(m_font.menu);
    keepFocus(m_size.menu);
    m_color.layout().setFlexShrink(0.f);
    App::SetHelpTag(&m_color, "Text Color");
    m_color.onClick.subscribe(this, [this](const CZPointerButtonEvent &e){ showColors(e); });
}

/// The text goes on having the keyboard once @p popup is closed (a press in it is out of the text's window).
void FormatBar::keepFocus(MSurface &popup) noexcept
{
    popup.onMappedChanged.subscribe(this, [this, &popup]{
        if (popup.mapped())
            m_wasEditing = m_editor.editing();
        else if (m_wasEditing)
            m_editor.setKeyboardFocus(true);
    });
}

void FormatBar::update() noexcept
{
    const AKCharStyle style { m_editor.currentStyle() };
    const AKLineStyle line { m_editor.currentLineStyle() };
    m_bold.setChecked(m_editor.hasStyle(&AKCharStyle::bold));
    m_italic.setChecked(m_editor.hasStyle(&AKCharStyle::italic));
    m_underline.setChecked(m_editor.hasStyle(&AKCharStyle::underline));
    m_strike.setChecked(m_editor.hasStyle(&AKCharStyle::strikethrough));
    m_left.setChecked(line.align == AKLineStyle::Align::Left);
    m_center.setChecked(line.align == AKLineStyle::Align::Center);
    m_right.setChecked(line.align == AKLineStyle::Align::Right);
    m_bullets.setChecked(line.list == AKLineStyle::List::Bullets);
    m_numbers.setChecked(line.list == AKLineStyle::List::Numbers);
    m_less.setEnabled(line.indent > 0 || line.list != AKLineStyle::List::None);
    m_color.setIconColor(style.color ? std::optional<CZAdaptiveColor>(style.color) : std::nullopt);

    // Others' fonts and sizes are listed too while they're the ones in use
    const auto name { [](const std::string &f){ return f.empty() ? std::string("Default Font") : f.substr(0, f.find(',')); } };
    std::vector<std::string> fonts { Fonts() };
    auto font { std::find_if(fonts.begin(), fonts.end(), [&](const std::string &f){ return f == style.family || (!style.family.empty() && CZStringUtils::Lower(name(f)) == CZStringUtils::Lower(name(style.family))); }) };

    if (font == fonts.end())
        font = fonts.insert(fonts.begin() + 1, style.family);

    const size_t fontAt { size_t(font - fonts.begin()) };

    if (fonts != m_fonts)
    {
        m_fonts = fonts;
        std::vector<std::string> names;

        for (const std::string &f : m_fonts)
            names.push_back(name(f));

        m_font.setItems(names, fontAt);
    }
    else
        m_font.setSelectedIndex(fontAt);

    const int size { style.size > 0.f ? int(std::lround(style.size)) : DefaultSize };
    std::vector<int> sizes { 9, 10, 11, 12, 13, 14, 16, 18, 24, 36, 48, 64 };

    if (std::find(sizes.begin(), sizes.end(), size) == sizes.end())
        sizes.insert(std::upper_bound(sizes.begin(), sizes.end(), size), size);

    const size_t sizeAt { size_t(std::find(sizes.begin(), sizes.end(), size) - sizes.begin()) };

    if (sizes != m_sizes)
    {
        m_sizes = sizes;
        std::vector<std::string> names;

        for (const int s : m_sizes)
            names.push_back(std::to_string(s));

        m_size.setItems(names, sizeAt);
    }
    else
        m_size.setSelectedIndex(sizeAt);
}

void FormatBar::showColors(const CZPointerButtonEvent &e) noexcept
{
    // Transparent: the default one
    static constexpr SkColor colors[] { SK_ColorTRANSPARENT, 0xFF8E8E93, 0xFF8B572A, 0xFFFF3B30, 0xFFFF9500, 0xFFF5B800,
                                        0xFF34C759, 0xFF00A79D, 0xFF007AFF, 0xFF5856D6, 0xFFAF52DE, 0xFFFF2D55 };
    m_popoverNodes.clear();
    m_popover = std::make_unique<MPopover>();
    keepFocus(*m_popover);
    auto &content { m_popover->content };
    content.layout().setGap(YGGutterRow, 6.f);
    AKNode *row { nullptr };

    for (size_t i = 0; i < std::size(colors); i++)
    {
        if (i % 6 == 0)
        {
            row = m_popoverNodes.emplace_back(std::make_unique<AKContainer>(YGFlexDirectionRow, false, &content)).get();
            row->layout().setGap(YGGutterColumn, 6.f);
        }

        auto swatch { std::make_unique<AKColorSwatch>(colors[i], row) };
        swatch->setSelected(m_editor.currentStyle().color == colors[i]);
        swatch->onClick = [this](SkColor color){
            m_editor.applyStyle([color](AKCharStyle &s){ s.color = color; });

            if (m_popover)
                m_popover->setMapped(false);
        };
        m_popoverNodes.emplace_back(std::move(swatch));
    }

    // Any other one: the Colors window, for the text (until it's shown for something else)
    auto &more { *m_popoverNodes.emplace_back(std::make_unique<AKButton>("Show Colors…", &content)) };
    static_cast<AKButton&>(more).onClick.subscribe(this, [this](const CZPointerButtonEvent &){
        if (m_popover)
            m_popover->setMapped(false);

        const SkColor current { m_editor.currentStyle().color };
        MColorPanel::Get().show(this, SkColor4f::FromColor(current == SK_ColorTRANSPARENT ? SK_ColorBLACK : current), [this](const SkColor4f &color){
            const SkColor c { color.toSkColor() };
            m_editor.applyStyle([c](AKCharStyle &s){ s.color = c; });
            update();
        }, false, MColorPanel::WindowOf(*this));
    });

    m_popover->popup(m_color, &e);
}

}

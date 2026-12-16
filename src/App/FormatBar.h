#ifndef ML_FORMATBAR_H
#define ML_FORMATBAR_H

#include <App/LetterEditor.h>
#include <CZ/AK/Nodes/AKColorSwatch.h>
#include <CZ/AK/Nodes/AKContainer.h>
#include <CZ/AK/Nodes/AKSolidColor.h>
#include <CZ/AK/Nodes/AKText.h>
#include <CZ/AK/Nodes/AKToolbarButton.h>
#include <CZ/Marco/Nodes/MPopUpButton.h>
#include <CZ/Marco/Roles/MPopover.h>
#include <memory>
#include <string>
#include <vector>

namespace ML
{

/// The styles of what's written: font, size, color, alignment, lists...
class FormatBar final : public CZ::AKContainer
{
public:
    /// update() has to be called once @p editor is made.
    FormatBar(LetterEditor &editor, CZ::AKNode *parent) noexcept;

    /// Shows the styles of the selection.
    void update() noexcept;

    /// By its name, also the ones of the Format menu ("bold", "center", "bullets"...).
    static void Format(LetterEditor &editor, const std::string &what) noexcept;

private:
    void showColors(const CZ::CZPointerButtonEvent &e) noexcept;

    void keepFocus(CZ::MSurface &popup) noexcept;

    LetterEditor &m_editor;
    bool m_wasEditing { false };
    std::vector<std::string> m_fonts;   // As styles have them, the first one is the default
    std::vector<int> m_sizes;
    CZ::MPopUpButton m_font { {}, this }, m_size { {}, this };
    CZ::AKToolbarButton m_color { "format_color_text", this };
    CZ::AKSolidColor m_line1 { 0, this };
    CZ::AKToolbarButton m_bold { "format_bold", this }, m_italic { "format_italic", this }, m_underline { "format_underlined", this }, m_strike { "strikethrough_s", this };
    CZ::AKSolidColor m_line2 { 0, this };
    CZ::AKToolbarButton m_left { "format_align_left", this }, m_center { "format_align_center", this }, m_right { "format_align_right", this };
    CZ::AKSolidColor m_line3 { 0, this };
    CZ::AKToolbarButton m_bullets { "format_list_bulleted", this }, m_numbers { "format_list_numbered", this };
    CZ::AKToolbarButton m_less { "format_indent_decrease", this }, m_more { "format_indent_increase", this };
    CZ::AKSolidColor m_bottom { 0, this };

    std::unique_ptr<CZ::MPopover> m_popover;
    std::vector<std::unique_ptr<CZ::AKNode>> m_popoverNodes;
};

}

#endif // ML_FORMATBAR_H

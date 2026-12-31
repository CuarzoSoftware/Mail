#include <App/Paint.h>
#include <Model/Text.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKPicture.h>
#include <CZ/skia/core/SkBitmap.h>
#include <CZ/skia/core/SkData.h>
#include <CZ/skia/core/SkFontMgr.h>
#include <CZ/skia/core/SkTypeface.h>
#include <CZ/Core/Utils/CZStringUtils.h>
#include <algorithm>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

using namespace CZ;

namespace ML::Paint
{

/// @p family as it is in this computer, nullptr if it isn't.
static sk_sp<SkTypeface> Face(const std::string &family, const SkFontStyle &style) noexcept
{
    static std::map<std::tuple<std::string, int, int>, sk_sp<SkTypeface>> faces;
    const auto [it, added] { faces.try_emplace({ family, style.weight(), style.slant() }) };

    if (added)
        if (auto app { AKApp::Get() })
            it->second = app->fontManager()->matchFamilyStyle(family.c_str(), style);

    return it->second;
}

static SkFont Make(sk_sp<SkTypeface> face, float size) noexcept
{
    SkFont font { std::move(face), size };
    font.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    font.setSubpixel(true);
    font.setHinting(SkFontHinting::kSlight);
    return font;
}

SkFont FontOf(std::string_view families, float size, int weight, bool italic) noexcept
{
    const SkFontStyle style { weight, SkFontStyle::kNormal_Width, italic ? SkFontStyle::kItalic_Slant : SkFontStyle::kUpright_Slant };
    sk_sp<SkTypeface> face;

    for (std::string family : CZStringUtils::Split(families, ','))
    {
        family = CZStringUtils::Trim(family);

        if (family.size() > 1 && (family[0] == '"' || family[0] == '\''))
            family = family.substr(1, family.size() - 2);

        const std::string name { CZStringUtils::Lower(family) };

        // The system's
        if (name == "sans-serif" || name == "system-ui" || name == "ui-sans-serif" || name == "-apple-system" || name == "blinkmacsystemfont" || name == "inter")
            family = "Inter";
        else if (name == "monospace" || name == "ui-monospace" || name == "courier new" || name == "courier" || name == "menlo" || name == "consolas" || name == "monaco")
            family = "monospace";

        if (!family.empty() && (face = Face(family, style)))
            break;
    }

    for (const char *family : { "Inter", "sans-serif" })
        if (!face)
            face = Face(family, style);

    if (!face)
        if (auto app { AKApp::Get() })
            face = app->fontManager()->legacyMakeTypeface(nullptr, style);

    SkFont font { Make(face, size) };

    // What the font doesn't have
    if (face && weight >= 600 && face->fontStyle().weight() < 600)
        font.setEmbolden(true);

    if (face && italic && face->fontStyle().slant() == SkFontStyle::kUpright_Slant)
        font.setSkewX(-0.2f);

    return font;
}

SkFont Font(float size, int weight) noexcept
{
    return FontOf("Inter", size, weight, false);
}

SkISize PictureSize(const std::string &data) noexcept
{
    return AKPicture::Size(SkData::MakeWithoutCopy(data.data(), data.size()));
}

sk_sp<SkImage> Picture(const std::string &data, int maxSize) noexcept
{
    SkBitmap bitmap { AKPicture::Decode(SkData::MakeWithoutCopy(data.data(), data.size()),
        [maxSize](SkISize size){ return AKPicture::Fitting(size, SkISize::Make(maxSize, maxSize)); }) };

    if (bitmap.isNull())
        return nullptr;

    bitmap.setImmutable();
    return bitmap.asImage();
}

}

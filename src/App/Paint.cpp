#include <App/Paint.h>
#include <Model/Text.h>
#include <CZ/AK/AKApp.h>
#include <CZ/AK/AKEmoji.h>
#include <CZ/skia/codec/SkCodec.h>
#include <CZ/skia/codec/SkEncodedOrigin.h>
#include <CZ/skia/core/SkBitmap.h>
#include <CZ/skia/core/SkData.h>
#include <CZ/skia/core/SkFontMetrics.h>
#include <CZ/skia/core/SkFontMgr.h>
#include <CZ/skia/core/SkPaint.h>
#include <CZ/skia/core/SkStream.h>
#include <CZ/skia/core/SkTypeface.h>
#include <CZ/skia/modules/skparagraph/include/ParagraphBuilder.h>
#include <CZ/skia/src/base/SkUTF.h>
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

    for (std::string family : Split(families, ','))
    {
        family = Trim(family);

        if (family.size() > 1 && (family[0] == '"' || family[0] == '\''))
            family = family.substr(1, family.size() - 2);

        const std::string name { Lower(family) };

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

/* ------------------------------------------- Text ------------------------------------------- */

/// A part of a text: in the font given, or (emoji, other scripts...) in the ones that have it.
struct Run
{
    std::string_view text;
    bool fallback;
};

static std::vector<Run> RunsOf(std::string_view text, const SkFont &font) noexcept
{
    std::vector<Run> runs;

    for (size_t pos = 0; pos < text.size(); )
    {
        SkUnichar c { -1 };
        const size_t next { AKNextCharacter(text, pos, &c) };

        // Missing, or several code points (emojis, joined when shaped)
        const bool fallback { c >= 0 && font.getTypeface() && (font.getTypeface()->unicharToGlyph(c) == 0 || next - pos > SkUTF::ToUTF8(c)) };

        if (!runs.empty() && runs.back().fallback == fallback)
            runs.back().text = { runs.back().text.data(), runs.back().text.size() + next - pos };
        else
            runs.push_back({ text.substr(pos, next - pos), fallback });

        pos = next;
    }

    return runs;
}

/// @p text with the fonts that have its characters (like Kay's texts), shaped: an emoji may be several joined.
static std::unique_ptr<skia::textlayout::Paragraph> Shape(std::string_view text, const SkFont &font, SkColor color) noexcept
{
    using namespace skia::textlayout;
    auto app { AKApp::Get() };

    if (!app)
        return nullptr;

    SkString family;
    font.getTypeface()->getFamilyName(&family);

    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(color);

    TextStyle style;
    style.setFontFamilies({ family });
    style.setFontStyle(font.getTypeface()->fontStyle());
    style.setFontSize(font.getSize());
    style.setForegroundPaint(paint);

    ParagraphStyle paragraphStyle;
    paragraphStyle.setTextStyle(style);
    paragraphStyle.setMaxLines(1);

    auto builder { ParagraphBuilder::make(paragraphStyle, app->fontCollection()) };

    if (!builder)
        return nullptr;

    AKAddText(*builder, style, text);
    auto paragraph { builder->Build() };
    paragraph->layout(100000.f);
    return paragraph;
}

float TextWidth(std::string_view text, const SkFont &font) noexcept
{
    float width { 0.f };

    for (const Run &run : RunsOf(text, font))
    {
        if (run.fallback)
            if (const auto paragraph { Shape(run.text, font, SK_ColorBLACK) })
            {
                width += paragraph->getMaxIntrinsicWidth();
                continue;
            }

        width += font.measureText(run.text.data(), run.text.size(), SkTextEncoding::kUTF8);
    }

    return width;
}

float DrawText(SkCanvas &c, std::string_view text, float x, float y, const SkFont &font, SkColor color) noexcept
{
    const float left { x };
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(color);

    for (const Run &run : RunsOf(text, font))
    {
        if (run.fallback)
            if (const auto paragraph { Shape(run.text, font, color) })
            {
                paragraph->paint(&c, x, y - paragraph->getAlphabeticBaseline());
                x += paragraph->getMaxIntrinsicWidth();
                continue;
            }

        c.drawSimpleText(run.text.data(), run.text.size(), SkTextEncoding::kUTF8, x, y, font, paint);
        x += font.measureText(run.text.data(), run.text.size(), SkTextEncoding::kUTF8);
    }

    return x - left;
}

std::string Elide(std::string_view text, const SkFont &font, float maxWidth) noexcept
{
    if (maxWidth <= 0.f)
        return {};

    if (TextWidth(text, font) <= maxWidth)
        return std::string(text);

    // Where it may be cut: between characters (not inside of an emoji)
    std::vector<size_t> cuts;

    for (size_t pos = 0; pos < text.size(); pos = AKNextCharacter(text, pos))
        cuts.push_back(pos);

    for (auto cut { cuts.rbegin() }; cut != cuts.rend() && *cut > 0; ++cut)
    {
        std::string out { text.substr(0, *cut) };

        while (!out.empty() && out.back() == ' ')
            out.pop_back();

        if (!out.empty() && TextWidth(out + "…", font) <= maxWidth)
            return out + "…";
    }

    return {};
}

float CenterBaseline(const SkFont &font, float top, float height) noexcept
{
    SkFontMetrics m;
    font.getMetrics(&m);
    const float cap { m.fCapHeight > 0.f ? m.fCapHeight : -m.fAscent * 0.7f };
    return top + (height + cap) * 0.5f;
}

SkISize PictureSize(const std::string &data) noexcept
{
    const auto codec { SkCodec::MakeFromData(SkData::MakeWithoutCopy(data.data(), data.size())) };

    if (!codec || codec->dimensions().isEmpty() || int64_t(codec->dimensions().width()) * codec->dimensions().height() > 100'000'000)
        return SkISize::MakeEmpty();

    const SkISize size { codec->dimensions() };
    return SkEncodedOriginSwapsWidthHeight(codec->getOrigin()) ? SkISize::Make(size.height(), size.width()) : size;
}

sk_sp<SkImage> Picture(const std::string &data, int maxSize) noexcept
{
    auto codec { SkCodec::MakeFromData(SkData::MakeWithoutCopy(data.data(), data.size())) };

    if (!codec)
        return nullptr;

    const SkISize whole { codec->dimensions() };

    if (whole.isEmpty() || int64_t(whole.width()) * whole.height() > 100'000'000)
        return nullptr;

    const int longest { std::max(whole.width(), whole.height()) };
    const SkISize scaled { longest > maxSize ? codec->getScaledDimensions(float(maxSize) / float(longest)) : whole };
    SkBitmap full;

    if (!full.tryAllocPixels(SkImageInfo::Make(scaled, kRGBA_8888_SkColorType, kPremul_SkAlphaType)))
        return nullptr;

    const auto result { codec->getPixels(full.info(), full.getPixels(), full.rowBytes()) };

    if (result != SkCodec::kSuccess && result != SkCodec::kIncompleteInput && result != SkCodec::kErrorInInput)
        return nullptr;

    full.setImmutable();
    const SkEncodedOrigin origin { codec->getOrigin() };

    if (origin == kTopLeft_SkEncodedOrigin)
        return full.asImage();

    // Photos of phones tell how they were held
    const SkISize upright { SkEncodedOriginSwapsWidthHeight(origin) ? SkISize::Make(scaled.height(), scaled.width()) : scaled };
    SkBitmap turned;

    if (!turned.tryAllocPixels(full.info().makeDimensions(upright)))
        return nullptr;

    SkCanvas canvas { turned };
    canvas.clear(SK_ColorTRANSPARENT);
    canvas.concat(SkEncodedOriginToMatrix(origin, upright.width(), upright.height()));
    canvas.drawImage(full.asImage(), 0.f, 0.f);
    turned.setImmutable();
    return turned.asImage();
}

}

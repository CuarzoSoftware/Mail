#ifndef ML_PAINT_H
#define ML_PAINT_H

#include <CZ/AK/AKDraw.h>
#include <CZ/skia/core/SkCanvas.h>
#include <CZ/skia/core/SkFont.h>
#include <CZ/skia/core/SkImage.h>
#include <string>
#include <string_view>

/// Drawing text and pictures in canvases.
namespace ML::Paint
{

/// The interface's font (Inter).
SkFont Font(float size, int weight = 400) noexcept;

/// A font of a message: the first of @p families (as CSS lists them) there is.
SkFont FontOf(std::string_view families, float size, int weight, bool italic) noexcept;

using CZ::AKDraw::TextWidth;
using CZ::AKDraw::DrawText;
using CZ::AKDraw::Elide;
using CZ::AKDraw::CenterBaseline;

/// A picture from a file's contents (upright), at most @p maxSize pixels. Nothing if it isn't one.
sk_sp<SkImage> Picture(const std::string &data, int maxSize = 4096) noexcept;

/// How large it is (upright), without decoding it. Empty if it isn't one.
SkISize PictureSize(const std::string &data) noexcept;

}

#endif // ML_PAINT_H

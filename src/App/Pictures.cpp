#include <App/Pictures.h>
#include <App/App.h>
#include <App/Paint.h>
#include <CZ/AK/AKPicture.h>
#include <CZ/skia/core/SkBitmap.h>
#include <CZ/skia/core/SkCanvas.h>
#include <CZ/skia/core/SkImage.h>
#include <CZ/skia/core/SkStream.h>
#include <CZ/skia/encode/SkJpegEncoder.h>
#include <CZ/skia/encode/SkPngEncoder.h>

using namespace CZ;

namespace ML::Pictures
{

static constexpr SkISize SignatureArea { 400, 120 };
static constexpr const char *SignaturePrefix { "signature-" };

static const char *Type(const std::string &data) noexcept
{
    return data.starts_with("\xFF\xD8") ? "image/jpeg" : data.starts_with("\x89PNG") ? "image/png" : data.starts_with("GIF8") ? "image/gif" : "";
}

static SkBitmap Decode(const std::string &data, SkISize area) noexcept
{
    return AKPicture::Decode(SkData::MakeWithoutCopy(data.data(), data.size()), [area](SkISize size){ return AKPicture::Fitting(size, area); });
}

static bool Opaque(const SkBitmap &bitmap) noexcept
{
    return bitmap.isOpaque() || SkBitmap::ComputeIsOpaque(bitmap);
}

static std::string Encode(const SkBitmap &bitmap, bool jpeg, int quality) noexcept
{
    SkDynamicMemoryWStream stream;

    if (jpeg)
    {
        SkJpegEncoder::Options options;
        options.fQuality = quality;

        if (!SkJpegEncoder::Encode(&stream, bitmap.pixmap(), options))
            return {};
    }
    else if (!SkPngEncoder::Encode(&stream, bitmap.pixmap(), {}))
        return {};

    const auto data { stream.detachAsData() };
    return { static_cast<const char*>(data->data()), data->size() };
}

bool CanCompress(const Attachment &file) noexcept
{
    return file.type.starts_with("image/") && file.type != "image/gif" && file.type != "image/svg+xml" && !Paint::PictureSize(file.data).isEmpty();
}

std::string Compress(const std::string &data, PictureQuality quality) noexcept
{
    static constexpr struct { int side, quality; } levels[] { { 0, 0 }, { 2560, 85 }, { 1600, 72 }, { 1024, 55 } };
    const auto &level { levels[size_t(quality)] };

    if (level.side == 0)
        return {};

    const SkBitmap bitmap { Decode(data, { level.side, level.side }) };

    if (bitmap.isNull())
        return {};

    std::string out { Encode(bitmap, Opaque(bitmap), level.quality) };
    return out.size() < data.size() ? out : std::string();
}

void Replace(Attachment &file, const std::string &data) noexcept
{
    const std::string type { Type(data) };
    file.data = data;

    if (type == file.type)
        return;

    file.type = type;
    const auto dot { file.name.rfind('.') };
    file.name = file.name.substr(0, dot == 0 ? std::string::npos : dot) + (type == "image/jpeg" ? ".jpg" : ".png");
}

std::string ForSignature(const std::string &data) noexcept
{
    // Sharp in screens with a scale of 2
    static constexpr SkISize area { SignatureArea.width() * 2, SignatureArea.height() * 2 };
    const SkISize size { Paint::PictureSize(data) };
    const std::string type { Type(data) };

    if (size.isEmpty())
        return {};

    // As it is, if every mail app can show it
    if (AKPicture::Fitting(size, area) == size && data.size() <= 200'000 && !type.empty())
        return data;

    const SkBitmap bitmap { Decode(data, area) };
    return bitmap.isNull() ? std::string() : Encode(bitmap, type == "image/jpeg", 90);
}

SkISize SignatureSize(const std::string &data) noexcept
{
    const SkISize size { Paint::PictureSize(data) };
    return size.isEmpty() || !*Type(data) ? SkISize::MakeEmpty() : AKPicture::Fitting(size, SignatureArea);
}

Attachment Signature(const std::string &account) noexcept
{
    Attachment a;
    a.data = account.empty() ? std::string() : Files(account).signaturePicture();

    if (SignatureSize(a.data).isEmpty())
        return {};

    a.type = Type(a.data);
    a.name = "signature." + (a.type == "image/jpeg" ? std::string("jpg") : a.type.substr(6));
    a.id = SignaturePrefix + Mail::NewId(App::Sender(account).email);
    a.shown = true;
    return a;
}

bool IsSignature(const std::string &id) noexcept
{
    return id.starts_with(SignaturePrefix);
}

}

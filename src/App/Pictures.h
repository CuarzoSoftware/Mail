#ifndef ML_PICTURES_H
#define ML_PICTURES_H

#include <Model/Files.h>
#include <CZ/skia/core/SkSize.h>
#include <string>

/// The pictures that are sent.
namespace ML::Pictures
{

/// Whether the picture in @p file can be made smaller (not animations nor drawings).
bool CanCompress(const Attachment &file) noexcept;

/// The picture in @p data, smaller: JPEG, or PNG if it has transparency. Empty if it wouldn't be.
/// From any thread.
std::string Compress(const std::string &data, PictureQuality quality) noexcept;

/// @p file with other contents: its type and name follow them.
void Replace(Attachment &file, const std::string &data) noexcept;

/// The picture in @p data to be a signature: not larger than needed. Empty if it isn't one.
std::string ForSignature(const std::string &data) noexcept;

/// How large a signature (from ForSignature()) is shown, in px.
SkISize SignatureSize(const std::string &data) noexcept;

/// The picture after the signature of @p account, ready to be in a message (without contents: none).
Attachment Signature(const std::string &account) noexcept;

/// Whether the picture with this Content-ID is a signature.
bool IsSignature(const std::string &id) noexcept;

}

#endif // ML_PICTURES_H

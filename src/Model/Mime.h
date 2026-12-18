#ifndef ML_MIME_H
#define ML_MIME_H

#include <Model/Text.h>
#include <string>
#include <string_view>
#include <vector>

namespace ML
{

struct Address
{
    std::string name, email;

    /// Its name, or its address without one.
    const std::string &shown() const noexcept { return name.empty() ? email : name; }

    /// "Ana Rojas <ana@example.com>".
    std::string text() const noexcept;

    bool operator==(const Address &) const noexcept = default;
};

/// The addresses in @p text ("Ana <ana@example.com>, luis@example.com"), encoded or not.
std::vector<Address> ParseAddresses(const std::string &text) noexcept;

/// The text of a header: its encoded words ("=?utf-8?q?Jos=C3=A9?=") decoded.
std::string DecodeWords(const std::string &text) noexcept;

/// A file in a message.
struct Attachment
{
    std::string name;
    std::string type;           ///< "image/png"
    std::string id;             ///< Its Content-ID (without "<>"): how the text refers to it
    std::string data;
    bool shown { false };       ///< The text shows it: it isn't listed as a file
    uint32_t added { 0 };       ///< A picture added while writing: its number, to make it smaller (see ComposeWindow)
};

/// The contents of a message.
struct Mail
{
    Address from, sender;
    std::vector<Address> to, cc, bcc, replyTo;
    std::string subject;
    std::string id;                         ///< Message-ID, without "<>"
    std::vector<std::string> references;    ///< The ones it answers to, the last is the one it does
    Time date { 0 };
    std::string text;                       ///< As plain text
    std::string html;                       ///< As HTML (made from the text if it only has it)
    bool rich { false };                    ///< It came with HTML
    std::vector<Attachment> attachments;

    /// The value of the header @p name in the source of a message, as it is (one line).
    static std::string Header(std::string_view source, std::string_view name) noexcept;

    /// Reads a message (it may be cut). @p headersOnly: without its contents.
    static Mail Parse(std::string_view source, bool headersOnly = false) noexcept;

    /// The message to be sent. Bcc is left out unless @p draft.
    std::string build(bool draft = false) const noexcept;

    /// A new id, with the domain of @p email.
    static std::string NewId(const std::string &email) noexcept;
};

/// The type of a file by its name ("image/png").
std::string TypeOf(const std::string &name) noexcept;

std::string DecodeBase64(std::string_view s) noexcept;
std::string EncodeBase64(std::string_view s, size_t lineLength = 76) noexcept;
std::string DecodeQuotedPrintable(std::string_view s) noexcept;

/// The subject of an answer ("Re: "), without adding it twice.
std::string Prefixed(const std::string &prefix, const std::string &subject) noexcept;

/// @p subject without "Re:", "Fwd:"...
std::string BareSubject(const std::string &subject) noexcept;

/**
 * A message forwarded as it came, after what's written: @p written (a whole document, as
 * Rich::html() makes it) followed by @p forwarded's body. The forwarded message's styles go to the
 * head (some apps drop them anywhere else), its body's attributes to the block it's put in, which
 * is marked (see SplitForwarded()).
 */
std::string WithForwarded(const std::string &written, const std::string &forwarded) noexcept;

/// The inverse of WithForwarded(): false if @p html forwards nothing like that. @p forwarded is a
/// whole document (with the styles of the head).
bool SplitForwarded(const std::string &html, std::string &written, std::string &forwarded) noexcept;

}

#endif // ML_MIME_H

#ifndef ML_TEXT_H
#define ML_TEXT_H

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ML
{

using Time = int64_t; ///< Seconds since the epoch

std::string Trim(std::string_view s) noexcept;
std::string Lower(std::string_view s) noexcept;         ///< Only ASCII letters
bool StartsWithNoCase(std::string_view s, std::string_view prefix) noexcept;

/// For searching: lowercase, without accents.
std::string Fold(std::string_view s) noexcept;

/// "3 messages", "1 message".
std::string Count(size_t n, const char *one, const char *many) noexcept;

/// "2.4 MB".
std::string SizeText(uint64_t bytes) noexcept;

/* Dates */

Time Now() noexcept;

/// A time of the day ("10:45 AM"), "Yesterday" or a date ("12/10/26"): for lists.
std::string ShortDate(Time t, Time now) noexcept;

/// "December 15, 2026 at 10:45 AM".
std::string LongDate(Time t) noexcept;

/// The date of a message ("Tue, 15 Dec 2026 10:45:00 -0300"; also IMAP's "15-Dec-2026 10:45:00 -0300"), 0 if it isn't one.
Time ParseDate(const std::string &text) noexcept;

/// Now, as messages have it.
std::string MessageDate(Time t) noexcept;

/* Character sets */

/// @p text, in @p charset, as UTF-8 (what isn't valid is replaced).
std::string ToUtf8(std::string_view text, const std::string &charset) noexcept;
std::string Utf8(uint32_t point) noexcept;

/// The first @p bytes of @p s, not cutting a character.
std::string Cut(const std::string &s, size_t bytes) noexcept;

/* Plain text and HTML */

std::string EscapeHtml(std::string_view s) noexcept;

/// The character of the entity at @p i ("&amp;"), moving @p i after it. Empty if it isn't one.
std::string EntityAt(std::string_view s, size_t &i) noexcept;

/// Goes through the tags of @p html: @p text with what's between them, @p tag with each one ("/p", and the whole "<...>").
void ForEachTag(std::string_view html, const std::function<void(std::string_view)> &text, const std::function<void(const std::string &name, std::string_view whole)> &tag) noexcept;

/// A line of text as HTML, keeping its spaces. @p links: the addresses in it can be clicked.
std::string Linked(std::string_view s, bool links = true) noexcept;

/// What @p html says, with its lines.
std::string HtmlToText(std::string_view html) noexcept;

/// @p text as HTML: its links can be clicked, and what it quotes ("> ") is set apart.
std::string TextToHtml(std::string_view text) noexcept;

/// Only one line, for lists: without quotes nor long links.
std::string Preview(const std::string &text, size_t bytes = 220) noexcept;

/// @p text, each line after "> ".
std::string Quote(const std::string &text) noexcept;

/**
 * @brief @p html safe to lay out: without scripts nor forms, not nested without end.
 *
 * Messages are made by anyone: the renderer goes down an element's children recursively.
 */
std::string TameHtml(std::string_view html) noexcept;

/// The message chose its colors, so it's shown as it was made: over white.
bool HasColors(const std::string &html) noexcept;

/// The message says it can also be shown in the dark ("color-scheme", in the meta that WebKit reads).
bool KnowsDark(const std::string &html) noexcept;

/**
 * @brief @p html with styles that suit a page as tall as what it has.
 *
 * Sizes relative to the window's height would make it taller without end: they become fixed ones. Unless @p dark, its
 * rules for dark windows are never used.
 */
std::string TameStyles(std::string_view html, bool dark) noexcept;

/// @p html without the message it answers, when it only has it at its end (else, as it is).
std::string WithoutQuote(const std::string &html) noexcept;

/* Files */

/// Written aside, then renamed over it: never seen half written. Only the user can read it.
bool WriteFile(const std::filesystem::path &path, const std::string &data) noexcept;
std::string ReadFile(const std::filesystem::path &path) noexcept;

/// @p name as a file's: without directories, never hidden nor empty.
std::string SafeName(const std::string &name) noexcept;

/// A field of a line of fields (no tabs nor new lines).
std::string Escape(std::string_view s) noexcept;
std::string Unescape(std::string_view s) noexcept;
std::vector<std::string> Split(std::string_view s, char separator) noexcept;

/// A name for a file or directory, from any text (and back).
std::string EncodeFile(std::string_view s) noexcept;
std::string DecodeFile(std::string_view s) noexcept;

}

#endif // ML_TEXT_H

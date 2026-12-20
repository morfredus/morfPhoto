// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// Small text helpers shared by the providers.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sillage::text {

// Removes white space at both ends, like a person would: ASCII white space plus the Unicode space
// separators (no-break space, ideographic space, ...), so " Paris " becomes "Paris".
std::string trim(std::string_view s);
// The trimmed text, or nothing when only white space is left.
std::optional<std::string> nonEmpty(std::string_view s);
// Lower-cases or upper-cases ASCII letters only (file names, extensions, vocabulary). Other characters are kept as they are.
std::string lowerAscii(std::string_view s);
std::string upperAscii(std::string_view s);
// A comparison key: lower case, accents removed (Latin letters of U+00C0 to U+017F: "Été" gives "ete"), white space runs
// collapsed to one space and trimmed. Two spellings of a word that differ only by case, accents or spacing give the same
// key; the original text is never changed, only compared through it.
std::string fold(std::string_view s);
// A camera model without the make that some files repeat in it: "NIKON D700" and "D700" give "D700" (a RAW file says
// the first, a file exported by some programs the second). Only a make from a short list is removed, and never when
// nothing is left after it.
std::string cameraName(std::string_view model);
// The make as a person writes it: "NIKON CORPORATION" gives "Nikon", "OLYMPUS IMAGING CORP." gives "Olympus", "FUJIFILM" gives
// "Fujifilm". A make that is not in the short list loses its company words (Corporation, Ltd...) and, if it is all capitals,
// its capitals. Empty text gives empty text.
std::string makeName(std::string_view make);
// What two spellings of one lens have in common: case, spaces, accents, and the way the numbers are written do not count
// ("AF-S NIKKOR 24-70mm f/2.8G ED", "AF-S Nikkor 24-70 mm F/2.8G ED" and "af-s nikkor 24.0-70.0mm f/2.8g ed" meet).
// Two lenses that differ by a letter of their name ("f/2.8G" and "f/2.8E") stay two. Only for comparing, never shown.
std::string lensKey(std::string_view lens);
// Replaces every byte sequence that is not valid UTF-8 by U+FFFD, so a damaged file can never put an
// invalid string into a result that is later written as JSON.
std::string validUtf8(std::string_view s);
// Whole-string number parsing: optional sign, no trailing characters, nothing out of range.
std::optional<int> toInt(std::string_view s);
std::optional<double> toDouble(std::string_view s);
std::vector<std::string> split(std::string_view s, char separator);
std::string join(const std::vector<std::string>& parts, char separator);
bool startsWith(std::string_view s, std::string_view prefix);
bool endsWith(std::string_view s, std::string_view suffix);

}  // namespace sillage::text

// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace sillage {

// A photo's shooting time is a wall-clock time without time zone (what the camera displayed).
// It is stored as seconds since 1970-01-01 00:00:00 of that same wall clock, so it can be
// compared, sorted and cut into year, month, day and hour with plain arithmetic.
struct CivilTime {
    int year = 1970;
    int month = 1;   // 1..12
    int day = 1;     // 1..31
    int hour = 0;    // 0..23
    int minute = 0;  // 0..59
    int second = 0;  // 0..59
};

// Accepts "YYYY-MM-DD", "YYYY-MM-DD HH:MM:SS" and "YYYY-MM-DDTHH:MM:SS" (also with ':' between the
// date parts, as EXIF writes them), with optional fractional seconds that are dropped. A time zone
// suffix ("Z", "+02:00") is refused: the value would silently mean something else.
// Returns nothing for anything else and for impossible dates (February 30th, hour 24...).
std::optional<std::int64_t> parseLocalDateTime(std::string_view text) noexcept;

std::int64_t localSecondsFromCivil(const CivilTime& t) noexcept;
CivilTime civilFromLocalSeconds(std::int64_t seconds) noexcept;

}  // namespace sillage

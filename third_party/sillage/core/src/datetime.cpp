// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/datetime.h"

namespace sillage {

namespace {

// Days between 1970-01-01 and a civil date (proleptic Gregorian). Howard Hinnant's algorithm.
std::int64_t daysFromCivil(std::int64_t y, int m, int d) noexcept {
    y -= m <= 2 ? 1 : 0;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const std::int64_t yoe = y - era * 400;
    const std::int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const std::int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

bool isLeap(int y) noexcept {
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

int daysInMonth(int y, int m) noexcept {
    static const int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && isLeap(y) ? 29 : kDays[m - 1];
}

// Reads exactly `n` digits at text[pos]; advances pos. False when something else is there.
bool digits(std::string_view text, std::size_t& pos, int n, int& out) noexcept {
    if (pos + static_cast<std::size_t>(n) > text.size()) {
        return false;
    }
    int v = 0;
    for (int i = 0; i < n; ++i) {
        const char c = text[pos + static_cast<std::size_t>(i)];
        if (c < '0' || c > '9') {
            return false;
        }
        v = v * 10 + (c - '0');
    }
    pos += static_cast<std::size_t>(n);
    out = v;
    return true;
}

bool expect(std::string_view text, std::size_t& pos, char c) noexcept {
    if (pos < text.size() && text[pos] == c) {
        ++pos;
        return true;
    }
    return false;
}

}  // namespace

std::int64_t localSecondsFromCivil(const CivilTime& t) noexcept {
    return daysFromCivil(t.year, t.month, t.day) * 86400 + t.hour * 3600 + t.minute * 60 + t.second;
}

CivilTime civilFromLocalSeconds(std::int64_t seconds) noexcept {
    std::int64_t days = seconds / 86400;
    std::int64_t rest = seconds % 86400;
    if (rest < 0) {  // floor division, also before 1970
        rest += 86400;
        --days;
    }
    const std::int64_t z = days + 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const std::int64_t doe = z - era * 146097;
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const std::int64_t mp = (5 * doy + 2) / 153;
    CivilTime t;
    t.day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    t.month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    t.year = static_cast<int>(yoe + era * 400 + (t.month <= 2 ? 1 : 0));
    t.hour = static_cast<int>(rest / 3600);
    t.minute = static_cast<int>(rest % 3600 / 60);
    t.second = static_cast<int>(rest % 60);
    return t;
}

std::optional<std::int64_t> parseLocalDateTime(std::string_view text) noexcept {
    CivilTime t;
    std::size_t pos = 0;
    if (!digits(text, pos, 4, t.year) || t.year < 1) {
        return std::nullopt;
    }
    // The two separators of the date are both '-' or both ':'.
    const char sep = pos < text.size() ? text[pos] : '\0';
    if ((sep != '-' && sep != ':') || !expect(text, pos, sep) || !digits(text, pos, 2, t.month) ||
        !expect(text, pos, sep) || !digits(text, pos, 2, t.day)) {
        return std::nullopt;
    }
    if (t.month < 1 || t.month > 12 || t.day < 1 || t.day > daysInMonth(t.year, t.month)) {
        return std::nullopt;
    }
    if (pos < text.size()) {  // a time of day follows
        if (!expect(text, pos, ' ') && !expect(text, pos, 'T')) {
            return std::nullopt;
        }
        if (!digits(text, pos, 2, t.hour) || !expect(text, pos, ':') ||
            !digits(text, pos, 2, t.minute) || !expect(text, pos, ':') ||
            !digits(text, pos, 2, t.second)) {
            return std::nullopt;
        }
        if (t.hour > 23 || t.minute > 59 || t.second > 59) {
            return std::nullopt;
        }
        if (expect(text, pos, '.')) {  // fractional seconds: at least one digit, dropped
            const std::size_t start = pos;
            while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
                ++pos;
            }
            if (pos == start) {
                return std::nullopt;
            }
        }
        if (pos != text.size()) {  // time zone suffix or garbage
            return std::nullopt;
        }
    }
    return localSecondsFromCivil(t);
}

}  // namespace sillage

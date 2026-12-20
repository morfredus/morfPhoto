// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// Helpers shared by the readers (internal, not installed).
#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include "sillage/sidecars.h"
#include "sillage/text.h"

namespace sillage::detail {

// Largest sidecar read: an XMP is a few tens of KB, a few MB with the whole development history.
constexpr std::size_t kMaxSidecarBytes = 16u * 1024 * 1024;

// Trimmed, empty ones dropped, duplicates removed, order kept.
inline std::vector<std::string> cleaned(const std::vector<std::string>& in) {
    std::vector<std::string> out;
    for (const std::string& v : in) {
        std::string t = text::trim(v);
        if (!t.empty() && std::find(out.begin(), out.end(), t) == out.end()) out.push_back(std::move(t));
    }
    return out;
}

// Two hexadecimal digits as a byte.
inline std::optional<int> hexByte(char hi, char lo) {
    const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    const int a = digit(hi), b = digit(lo);
    if (a < 0 || b < 0) return std::nullopt;
    return a * 16 + b;
}

// A crop given by its left, top, right and bottom edges as fractions of the frame (darktable, Lightcraft). An edge outside the
// frame, or an empty rectangle, is no crop this reader can trust: unknown. Rounding noise (1e-16 for 0, 0.9999999 for 1) is snapped.
inline std::optional<CropKept> cropOfEdges(double x0, double y0, double x1, double y1) {
    constexpr double eps = 1e-6;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) return std::nullopt;
    if (x0 < -eps || y0 < -eps || x1 > 1 + eps || y1 > 1 + eps || x1 - x0 <= eps || y1 - y0 <= eps) return std::nullopt;
    CropKept c;
    c.w = std::min(1.0, x1 - x0);
    c.h = std::min(1.0, y1 - y0);
    if (c.w > 1 - eps) c.w = 1;
    if (c.h > 1 - eps) c.h = 1;
    return c;
}

// darktable's own tags (format, changed, auto-applied...) are not the person's keywords: never shown.
inline bool isDarktableInternalKeyword(const std::string& k) {
    return k == "darktable" || text::startsWith(k, "darktable | ");
}

}  // namespace sillage::detail

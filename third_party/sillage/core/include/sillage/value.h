// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#pragma once

#include <cstdint>
#include <utility>

namespace sillage {

// What the engine knows about one piece of information of one photo.
//
//  - Known:     the value is there and usable.
//  - Absent:    nobody provided it (no sidecar, no EXIF tag, a column the host did not send).
//  - Unusable:  something was provided but cannot be used (unreadable sidecar, malformed date,
//               out-of-range code).
//
// Statistics only ever use Known values, so an absent or unusable value is never counted as zero.
// The two other states feed the data quality report: "71 photos without sidecar" is not the same
// problem as "48 unreadable sidecars".
enum class State : std::uint8_t { Known = 0, Absent = 1, Unusable = 2 };

template <class T>
struct Value {
    State state = State::Absent;
    T value{};  // meaningful only when state == State::Known

    static Value known(T v) {
        Value r;
        r.state = State::Known;
        r.value = std::move(v);
        return r;
    }
    static Value absent() { return Value{}; }
    static Value unusable() {
        Value r;
        r.state = State::Unusable;
        return r;
    }
    bool isKnown() const noexcept { return state == State::Known; }
};

}  // namespace sillage

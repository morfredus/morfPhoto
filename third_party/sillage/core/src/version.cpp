// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/version.h"

namespace sillage {

const char* version() noexcept {
    return SILLAGE_VERSION_STRING;
}

const char* build() noexcept {
    return SILLAGE_BUILD_STRING;
}

}  // namespace sillage

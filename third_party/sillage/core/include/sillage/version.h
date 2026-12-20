// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#pragma once

namespace sillage {

// Product version, as written in the VERSION file at the root of the repository.
const char* version() noexcept;

// What identifies this exact build: the short hash of the commit it was built from, "unknown" when it was built outside
// a git checkout. Set when CMake configures (or with -DSILLAGE_BUILD=...).
const char* build() noexcept;

}  // namespace sillage

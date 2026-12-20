// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#pragma once

#include <string>
#include <vector>

namespace sillage::detail {

// The statements that bring a base from version `version - 1` to `version` (1..8). The text is
// morfPhoto's own: the two programs must leave identical bases.
const std::vector<std::string>& migrationStatements(int version);

}  // namespace sillage::detail

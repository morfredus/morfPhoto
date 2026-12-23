// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// Helpers shared by the readers of other programs' bases (internal, not installed).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "sillage/database.h"

namespace sillage::sqlite_internal {

// Opens a base read only and keeps one read transaction for the whole load, so that the program which owns it cannot
// change it halfway: a half-read base would look like photos that lost their ratings. `probe` is a query that only works
// on the expected kind of base. Null with `error` filled: "in use" when the program holds it, "not a ..." otherwise.
std::unique_ptr<Database> openForeignBase(const std::string& path, const std::string& probe, const std::string& kind,
                                          const std::string& program, std::string* error);

// The lower-cased normalized path the reads are filed under.
std::string pathKey(const std::string& path);

// One warning for the folders of a base that are not on this machine (nothing when there is none).
void warnMissingFolders(const std::string& program, const std::vector<std::string>& missing, std::vector<std::string>* warnings);

}  // namespace sillage::sqlite_internal

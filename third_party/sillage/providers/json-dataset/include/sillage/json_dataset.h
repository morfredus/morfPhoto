// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "sillage/dataset.h"

namespace sillage {

struct ImportResult {
    DatasetPtr dataset;                  // null when `error` is not empty
    std::string error;                   // why nothing was imported (the whole document is refused)
    std::vector<std::string> warnings;   // what was skipped or unusual, the import went on
};

// Reads a columnar dataset in the JSON form published by morfPhoto (`/api/v1/photos/dataset`):
//
//   { "count": N,
//     "columns":      { "taken_at": [...N values...], "camera": [...], ... },
//     "dictionaries": { "camera": ["Model A", ...], ... },
//     "folders":      { "1": "label", ... } }
//
// Per value: null is Absent; a value of the wrong type, a dictionary code out of range or a
// malformed date is Unusable; anything else is Known. A column that is missing altogether is
// Absent for every row. A column whose length differs from `count` is a structural error: nothing
// is guessed, the whole document is refused. Unknown columns are skipped and reported.
ImportResult importDatasetJson(std::string_view text);

}  // namespace sillage

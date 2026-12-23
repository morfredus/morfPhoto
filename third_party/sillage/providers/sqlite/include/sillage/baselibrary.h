// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// What the libraries kept in a program's own database have in common (digiKam, darktable, Lightroom Classic): a base
// opened read only, loaded once into memory, then asked photo by photo by path.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "sillage/sidecars.h"

namespace sillage {

// What darktable and Lightroom need to be read. (digiKam places its collections its own way: see DigikamOptions.)
struct BaseOptions {
    std::string dbPath;  // library.db (darktable) or the .lrcat (Lightroom Classic)
    // Folders that are not where the base says (a disk with another letter, a library made on another computer):
    // {the beginning of the path as the base writes it, the folder on this machine}.
    std::vector<std::pair<std::string, std::string>> rootMap;
};

// The path `folder` with its beginning replaced by the first matching entry of `rootMap`, normalized. A match ends on a
// folder boundary and does not care about case.
std::string mappedFolder(const std::string& folder, const std::vector<std::pair<std::string, std::string>>& rootMap);

// What a read says, as a text: it goes into the library fingerprint, so a photo whose data changed in the base is
// read again. Empty for an empty read.
std::string sourceDigest(const ProviderRead& read);

}  // namespace sillage

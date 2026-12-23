// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// digiKam's own library (`digikam4.db`, SQLite) as one more source of the photo library: the rating, the pick and
// color labels, the keywords and the position that digiKam keeps in its base, which it writes into the files only
// when the person asked it to. Read only: the file is opened read-only and never modified.
//
// The base is loaded once into memory, then asked photo by photo by path, so a pass over tens of thousands of
// photos does not query SQLite for each of them.
#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "sillage/baselibrary.h"

namespace sillage {

struct DigikamOptions {
    std::string dbPath;  // digikam4.db
    // Where a collection of digiKam is on this machine, when it cannot be found by itself: {the root as digiKam
    // writes it (its `specificPath`), the folder on this machine}. A root left out of this list is looked for where
    // digiKam wrote it, then where the identifier of the collection says its disk is mounted, then on each drive (Windows)
    // or under the places where disks and shares are mounted (`volumeParents`).
    std::vector<std::pair<std::string, std::string>> rootMap;
    // The folders whose subfolders are mounted disks and shares (`/media/me`, `/mnt`...). Empty: the usual places of the system.
    std::vector<std::string> volumeParents;
};

class DigikamLibrary {
public:
    // Null with `error` filled when the base cannot be opened or is not a digiKam base. `warnings` tells which
    // collection could not be placed on this machine (its photos are then unknown to digiKam, not wrong).
    static std::unique_ptr<DigikamLibrary> open(const DigikamOptions& options, std::string* error, std::vector<std::string>* warnings = nullptr);

    // What digiKam knows about the image at `path` (any spelling of it: it is normalized). `source` is empty when digiKam
    // does not know the image. Labels and keywords are always "known" for an image digiKam knows: no label is a known "none".
    ProviderRead read(const std::string& path) const;
    std::size_t photos() const { return reads_.size(); }

private:
    std::unordered_map<std::string, ProviderRead> reads_;  // by lower-cased normalized path
};

}  // namespace sillage

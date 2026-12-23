// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// A Lightroom Classic catalog (`.lrcat`, SQLite) as one more source of the photo library. Lightroom keeps stars,
// flags, labels and keywords in its catalog and writes them into XMP only when asked to. Read only: the catalog is never
// modified.
//
// Read: stars, flag (picked, rejected), color label, keywords (as a tree), position, the crop, and the virtual copies of
// a photo. "Edited" stays unknown.
//
// Adobe does not document this database. The tables read here were taken from other programs that read catalogs and
// must be checked on real catalogs, version by version: everything beyond the images and their folders is optional, and
// a table that is not as expected is reported in `warnings`, never guessed around.
#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "sillage/baselibrary.h"

namespace sillage {

class LightroomLibrary {
public:
    // Null with `error` filled when the catalog cannot be opened, is in use (Lightroom is running), or is not a
    // Lightroom catalog.
    static std::unique_ptr<LightroomLibrary> open(const BaseOptions& options, std::string* error, std::vector<std::string>* warnings = nullptr);

    // One read per version of the image at `path` (version 0 is the master, then the virtual copies), source
    // "lightroom". Empty when the catalog does not know the image.
    std::vector<ProviderRead> read(const std::string& path) const;
    std::size_t photos() const { return reads_.size(); }

private:
    std::unordered_map<std::string, std::vector<ProviderRead>> reads_;  // by lower-cased normalized path
};

}  // namespace sillage

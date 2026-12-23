// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// darktable's own library (`library.db` and, next to it, `data.db` which holds the names of the tags) as one more
// source of the photo library. darktable writes `.xmp` sidecars by default and the engine already reads them; this is for
// a person who switched that off, or whose sidecars are not next to the photos anymore. Read only: nothing is modified.
//
// Read: stars, rejection, color labels, tags (darktable's own are left out), position, "edited", the crop, and the
// duplicates (versions) of a photo. darktable has no "picked" flag.
//
// The base is loaded once into memory, then asked photo by photo by path.
#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "sillage/baselibrary.h"

namespace sillage {

class DarktableLibrary {
public:
    // Null with `error` filled when the base cannot be opened, is in use (darktable is running), or is not a darktable
    // library. `warnings` tells what was left out (folders that are not on this machine, a missing data.db).
    static std::unique_ptr<DarktableLibrary> open(const BaseOptions& options, std::string* error, std::vector<std::string>* warnings = nullptr);

    // One read per version of the image at `path` (version 0 is the original), source "darktable-db". Empty when
    // darktable does not know the image.
    std::vector<ProviderRead> read(const std::string& path) const;
    std::size_t photos() const { return reads_.size(); }

private:
    std::unordered_map<std::string, std::vector<ProviderRead>> reads_;  // by lower-cased normalized path
};

}  // namespace sillage

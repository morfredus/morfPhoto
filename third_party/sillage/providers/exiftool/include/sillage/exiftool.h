// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
//
// ExifTool, without the process: what to ask it, and what its answer means.
//
// The values are returned as ExifTool presents them. Nothing is corrected, rounded or grouped
// here: the date is asked in ISO form (the instant does not change), and the shutter speed is kept
// both readable ("1/250") and numeric, one never replacing the other.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sillage/dataset.h"
#include "sillage/sidecars.h"

namespace sillage {

// What one ExifTool answer says about one image.
struct ExifRecord {
    bool ok = false;
    std::string error;  // why ok is false
    std::optional<std::string> takenAt;  // "2024-06-15 14:23:01", as ExifTool formats it
    std::optional<std::string> make, model, lens, shutterText;
    std::optional<double> focalLength, focalLength35, aperture, shutterSeconds, exposureCompensation;
    std::optional<int> iso, rating;
    std::optional<double> latitude, longitude;
    // The frame of the image in pixels, to turn a crop given in pixels (ART, RawTherapee) into a share: the size the program shows
    // for the whole picture. `DefaultCropSize` for a raw (a DNG: 6000 x 4000, where `ImageWidth` is 6112 x 4064 with the margins of the
    // sensor), else `ExifImageWidth`/`ExifImageHeight`, else `ImageWidth`/`ImageHeight`. Both or none; turning is not told (only the product counts).
    std::optional<double> frameWidth, frameHeight;
    // Every tag ExifTool returned except SourceFile, as a JSON object: the embedded XMP is read from
    // it afterwards, with no second reading of the image.
    std::string rawJson;
};

// The arguments for one file, one per line of ExifTool's argument stream. `libraryTags` adds the XMP
// tags of the library (label, keywords, title...) for the embedded "file" provider. `endOfOptions`
// adds `--` (for a one-shot run); it must stay off in -stay_open mode, where the `-execute N` line
// that follows would be taken for a file name.
std::vector<std::string> exifArguments(const std::string& path, bool libraryTags, bool endOfOptions);

// A file name that would change what ExifTool does is refused: a line break injects arguments (the
// protocol is one per line), and in -stay_open mode a leading dash would be read as an option.
// Empty string = accepted, otherwise the reason.
std::string exifPathProblem(const std::string& path, bool stayOpen);

// Position of a marker (such as "{ready3}") only when it fills a whole line of the stream, else -1: a
// file name that contains the marker appears mid-line in the JSON and must not end the reading.
int exifMarkerPos(std::string_view buffer, std::string_view marker);

// Reads ExifTool's -json answer for one file.
ExifRecord parseExifOutput(std::string_view json);

// The embedded XMP ("file" provider) from the raw tags of a record; `source` is empty when the image
// carries nothing of the library.
ProviderRead readEmbedded(std::string_view rawJson);

// Fills the shooting fields of a photo. A failed read makes them Unusable (the file exists, ExifTool
// could not tell), a field ExifTool did not return stays Absent, a date it returned that cannot be
// understood becomes Unusable.
void applyExif(Photo& photo, const ExifRecord& record);

// The frame of an image (width, height) from the raw tags a record kept: what `ExifRecord::frameWidth`/`frameHeight` hold. Empty when the tags
// were not read (a photo indexed before level 6) or say no size.
std::optional<std::pair<double, double>> frameSize(std::string_view rawJson);

// What digiKam wrote in a file it saved from another one (its image editor never changes a file: it saves a new version, "name_v1.JPG", with
// the history of what was done in its XMP, `digiKam:ImageHistory`; read level 7). The history holds the absolute path of the original: it is
// never kept, only the file name, and the crop.
struct DigiKamHistory {
    std::string original;                         // the file this one was saved from (a name, no folder)
    std::optional<std::array<double, 4>> crop;    // x, y, width, height of the first crop, in pixels of the image it cropped
    std::optional<std::pair<double, double>> size;  // width, height the last crop left (the share is that over the frame of the original)
};
// From the raw tags a record kept. Empty when the file says nothing of digiKam, or its history has no original to name.
std::optional<DigiKamHistory> digikamHistory(std::string_view rawJson);

// The habits fields of a photo (exposure mode, picture style, exposure compensation) from the raw tags a record
// kept. An empty text says nothing; a tag that is not there stays absent. A photo indexed before these tags were
// asked has none of them until it is read again (a full pass).
void applyShootingExtras(Photo& photo, std::string_view rawJson);

}  // namespace sillage

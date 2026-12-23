// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// Sidecar readers: what photo software writes next to an image (rating, rejected, edited, picked,
// color labels, keywords, position) turned into the engine's fields.
//
// Pure: bytes and names in, structures out. No file access, no database, no Qt. The caller reads the
// files (the engine never locates photos) and decides which providers are active.
//
// A value that nobody states stays empty (std::nullopt): it is never replaced by a default.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "sillage/dataset.h"

namespace sillage {

// Providers and labels
// Sidecar providers the engine can read, in the order they are usually ranked.
const std::vector<std::string>& knownProviders();  // darktable, xmp, dxo, lightcraft, rawtherapee, art
// XMP embedded in the image file itself: always the last provider, never listed by the user.
inline const char* embeddedProviderId() { return "file"; }

// Color labels as a bit mask (internal); the contract names are lower-case English.
enum LabelBit { LabelRed = 1, LabelYellow = 2, LabelGreen = 4, LabelBlue = 8, LabelPurple = 16 };
std::vector<std::string> labelNames(int mask);  // 5 -> {"red", "green"}
int labelMaskFromName(std::string_view name);   // "Red" -> 1, unknown -> 0
// Hierarchical keyword in one canonical form: levels joined by " | ", each trimmed, empty ones dropped.
std::string normalizeKeyword(std::string_view raw, char separator);

// Which sidecar belongs to which image
struct SidecarFile {
    std::string directory;
    std::string name;  // file name with extension ("IMG_1.ARW.xmp")
    std::int64_t size = 0;
    std::int64_t mtime = 0;
};
struct SidecarRef {
    std::string path;     // full path, for the caller to read
    std::string name;     // file name (the only part a report should show)
    int version = 0;      // 0 = the original, 1... = copies (darktable "IMG_1_01.ARW.xmp")
    std::int64_t size = 0;
    std::int64_t mtime = 0;
};
// Candidates for one image, by NAME only, without opening anything:
//   IMG_1.ARW.xmp -> version 0 (darktable naming)     IMG_1_02.ARW.xmp -> version 2 (a copy)
//   IMG_1.xmp     -> version 0, shared with IMG_1.JPG (Lightroom, digiKam...)
//   IMG_1.ARW.dop -> DxO PhotoLab, version 0
//   IMG_1.ARW.pp3 -> RawTherapee, version 0
//   IMG_1.ARW.arp -> ART, version 0
// `IMG_1.ARW.xmp` wins over `IMG_1.xmp`. `imagesLower` holds the lower-cased names of the images of the
// same folder: it settles the one ambiguity, `IMG_01.ARW.xmp` is copy 1 of `IMG.ARW` unless `IMG_01.ARW`
// exists, in which case it is that image's own sidecar.
std::vector<SidecarRef> matchSidecars(std::string_view imageFilename, std::string_view directory,
                                      const std::vector<SidecarFile>& sidecarsOfDirectory,
                                      const std::set<std::string>& imagesLower);

// Reading one sidecar
// Properties of an XMP document. Key = "prefix:name" with a CANONICAL prefix chosen from the namespace
// (xmp:Rating, dc:subject, lr:hierarchicalSubject, darktable:...): documents pick their own prefixes.
struct XmpDocument {
    bool ok = false;  // an rdf:Description was found
    std::map<std::string, std::vector<std::string>> props;
    bool has(const std::string& key) const { return props.count(key) != 0; }
    std::string first(const std::string& key) const;
    // darktable's development history (`darktable:history`): one entry per step, with the attributes of its `rdf:li`. Only what a reader
    // needs is kept (the crop is read from it).
    struct HistoryStep {
        int num = -1;
        std::string operation;
        bool enabled = false;
        std::string params;  // hexadecimal, or `gz..` for a compressed block
    };
    std::vector<HistoryStep> history;
};
XmpDocument parseXmp(std::string_view bytes);

// The crop a person made in a development program: the part of the frame it keeps. `pixels` says what `w` and `h` are: shares of
// the frame (0 to 1: darktable, DxO, Lightcraft, which need no image size), or pixels of the processed image (ART, RawTherapee:
// the full size is then needed, see `cropShare`). `w` = `h` = 1 is a known "no crop".
struct CropKept {
    bool pixels = false;
    double w = 1, h = 1;
    bool isNone() const { return !pixels && w >= 1 && h >= 1; }
};
// The share of the frame a crop keeps (0 to 1; 1 = no crop). For a crop in pixels, the size of the full frame in the same units
// (the frame of the processed image, turned or not: only the product counts); without it the answer is unknown.
std::optional<double> cropShare(const CropKept& crop, std::optional<double> frameWidth = std::nullopt, std::optional<double> frameHeight = std::nullopt);
// How much more a cropped photo zooms than the whole frame: the focal length it really frames is the real one times this.
// `1 / sqrt(share)`, exact for a crop that keeps the ratio; for a crop that changes it, a compromise between the width and the diagonal.
double cropZoom(double share);

// A crop given by its left, top, right and bottom edges as shares of the frame; empty when they make no sense.
std::optional<CropKept> cropFromEdges(double left, double top, double right, double bottom);
// The crop darktable's development history holds (a sidecar's, or the one of its library).
std::optional<CropKept> darktableCrop(const XmpDocument& doc);

// What ONE provider knows about ONE version of a photo.
struct ProviderRead {
    std::string source;  // darktable | xmp | dxo | lightcraft | rawtherapee | art | file ; empty = nothing usable
    int version = 0;
    std::int64_t written = 0;  // when the file was last written (the file's date); 0 = unknown, ranked as the oldest
    std::optional<std::string> name, title, description, creator, rights;
    std::optional<int> rating;
    std::optional<bool> rejected, edited, picked;
    // The program has opened the photo to develop it (demosaiced a raw): only a base that tells it with certainty says so. Empty = unknown.
    std::optional<bool> developed;
    std::optional<double> latitude, longitude;
    std::optional<CropKept> crop;  // unknown (empty), or what the person kept; a known "no crop" is a crop that keeps everything
    bool hasLabels = false;  // the provider KNOWS this field, even when it is empty
    int labels = 0;
    bool hasKeywords = false;
    std::vector<std::string> keywords;
};

// An XMP sidecar, from darktable or from any other software (`source` says which).
ProviderRead readSidecarXmp(const XmpDocument& doc, int version);
// Lightcraft writes into the same .xmp as darktable, with `lc:` properties: the flag (`lc:flag`: "pick", "none" and "reject",
// all three seen on real files; anything else stays unknown) and its tools (`lc:settings`, a JSON document). "Edited" comes
// from the tools: Lightcraft writes them all at their default value for a photo nobody touched, so a photo is edited when a tool
// the person sets is away from its default (light, color, curve, mixer, grading, effects, crop, masks...). What the program fills
// in by itself (sharpening and color noise reduction per camera, the white balance read from the file) does not count.
ProviderRead readSidecarLightcraft(const XmpDocument& doc, int version);
// DxO PhotoLab (`photo.ext.dop`): nested tables, not XML. Reads rating (1 to 5; 0 is "not rated" and says nothing), keywords, position, the rights notice and
// "edited": PhotoLab writes the applied preset under `Settings.Base` and only what the person changed under
// `Settings.Overrides`, so a photo is edited when `Overrides` is not empty.
ProviderRead readSidecarDop(std::string_view bytes, int version);

// RawTherapee (`photo.ext.pp3`): an INI file. Reads the stars (1 to 5; 0 is "not ranked" and says nothing),
// the color label, the trash flag (a rejection) and the keywords of the metadata panel. "Edited" stays
// unknown: the program writes a .pp3 as soon as an image is opened, with default values.
ProviderRead readSidecarRawTherapee(std::string_view bytes, int version);

// ART (`photo.ext.arp`), a fork of RawTherapee whose file is the same INI: the color label, the trash flag (a
// rejection) and the keywords. ART keeps no star rating in it. "Edited" stays unknown: ART writes the whole
// profile as soon as an image is opened, every tool listed, so the file alone does not say whether it was edited.
ProviderRead readSidecarArt(std::string_view bytes, int version);

// Merging providers
struct LibraryVersion {
    int version = 0;
    bool isCopy = false;
    std::optional<std::string> name, title, description, creator, rights;
    std::optional<int> rating;
    std::optional<bool> rejected, edited, picked;
    // Developed (demosaiced) as a program's base says it; `editedIn` and `developedIn` name every program that says "edited" or "developed"
    // (see `programOf`), so that a photo touched in two programs shows both.
    std::optional<bool> developed;
    std::vector<std::string> editedIn, developedIn;
    std::optional<CropKept> crop;  // a real crop in any sidecar wins over a "no crop"; among crops, the first by rank or date
    int labels = 0;
    std::vector<std::string> keywords;
    std::map<std::string, std::string> sources;  // field -> provider that gave it
};
struct SidecarEntry {
    std::string name;
    std::string source;
    bool readable = true;
};
struct LibraryResult {
    std::vector<LibraryVersion> versions;  // by increasing version number
    std::vector<SidecarEntry> sidecars;
    std::optional<double> latitude, longitude;  // position taken from a sidecar (when EXIF has none)
    std::string gpsSource;
    std::string mainSource;  // the highest ranked provider present
};
// Merges field by field. When two sidecars state the same field, one of two rules decides which is kept:
//   - `preferred` empty (the default): the most recently written sidecar wins, because the last software the person used
//     holds the latest opinion. Sidecars written at the same time (darktable and Lightcraft share one .xmp), and those with
//     no known date, fall back to `priority`.
//   - `preferred` names a provider: that provider wins whenever it states the field; the others settle it between themselves
//     by the first rule. For a person whose main cataloguer is that program. A photo with no sidecar from it follows the first rule.
// `priority` lists providers, best first; `file` (the image's own XMP) always comes last. For rejected, one
// provider saying "yes" wins whatever the rule (a rejection is a gesture another software cannot undo); `edited` and `developed` follow the rule.
// The program a source belongs to, as a person names it: the library of darktable and its sidecars are both "darktable".
std::string programOf(const std::string& source);

LibraryResult mergeReads(const std::vector<ProviderRead>& reads, const std::vector<std::string>& priority,
                         const std::string& preferred = std::string());

// The whole job for one image: read each matched sidecar through `read` (nullopt = cannot be opened),
// keep the active providers, add the embedded XMP when the caller has it, merge.
using SidecarReader = std::function<std::optional<std::string>(const SidecarRef&)>;
// `extra`: reads that do not come from a file next to the image (digiKam's own base), merged like the others, when their
// provider is active.
LibraryResult readLibrary(const std::vector<SidecarRef>& refs, const std::vector<std::string>& activeProviders,
                          const SidecarReader& read, const ProviderRead* embedded = nullptr,
                          const std::string& preferred = std::string(), const std::vector<ProviderRead>* extra = nullptr);

// From a merged result to the engine's fields
// Fills the library fields of `photo` (rating, rejected, edited, picked, versions, source, labels,
// keywords, position) from the main version, as morfPhoto's dataset does. A position already known
// from the image is kept. A field nobody states stays Absent, except when one of the photo's sidecars
// could not be read: it may hold that field, so it is marked Unusable instead (the quality report
// then tells "no sidecar says it" from "a sidecar says something we cannot read").
void applyLibrary(Photo& photo, const LibraryResult& result);

// "Developed" (demosaiced, as opposed to "edited" by the person): a sidecar of a program that develops raw files proves it.
// DxO's `.dop` and ART's `.arp` do (checked: ART's forum, and DxO's file holds the applied preset); true then. False when the
// photo's sidecars were read and none comes from a program that develops, and from none that might (darktable, RawTherapee and
// Lightcraft files are not checked yet: when to count them is still open). Unknown otherwise. `sources` is the provider of each
// sidecar of the photo, empty for one that could not be read.
std::optional<bool> developedState(const std::vector<std::string>& sources);

}  // namespace sillage

// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
//
// One indexing pass over the watched folders of a catalog: walk each folder, read what is new or changed
// (ExifTool for the shooting values, the sidecars for the library), write the catalog, and mark gone what
// is gone. morfPhoto's rules, step for step.
//
// The safety rules: a folder whose source goes away mid-pass, or a pass that is cancelled, is left as it is
// (nothing is marked gone, the pass is "interrupted"); a file ExifTool cannot read keeps its old values; a removable disk's files are
// never marked gone.
// The context file of a folder (`.morfphoto.json`) is read when it is new or changed, and forgotten when it is gone.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "sillage/catalog.h"
#include "sillage/exiftool_session.h"

namespace sillage {

struct IndexProgress {
    std::string phase;          // "counting" (every folder is listed once, before anything is read), then "indexing", then "library" (sidecars)
    std::int64_t libraryDone = 0, libraryTotal = 0;  // during "library": the photos whose sidecars were matched so far, out of the folder's
    int foldersDone = 0, foldersTotal = 0;   // while counting: the folders listed so far
    std::int64_t filesSeen = 0;   // handled so far in the whole pass, updated after every file read
    std::int64_t filesTotal = -1; // -1 while counting; then the count of every folder, exact from the first file on
    bool filesTotalFinal = false;
    std::int64_t folderFilesSeen = 0;    // the same two numbers for the folder in hand
    std::int64_t folderFilesTotal = 0;
    std::string currentFolder;
};

struct IndexOptions {
    std::vector<std::string> roots;      // the allowed roots: a file outside them is ignored
    std::vector<std::string> providers;  // sidecar providers, best first; empty switches the library off
    // When two sidecars state the same field: empty = the most recently written wins; a provider id = that provider wins.
    std::string preferredSidecar;
    // digiKam's own library (`digikam4.db`), read only, as one more source of the photo library under the provider id
    // "digikam" (a sidecar says it first; `preferredSidecar = "digikam"` puts it first). Empty: not used. `digikamRoots` places
    // a collection that cannot be found by itself (see DigikamOptions).
    std::string digikamDb;
    std::vector<std::pair<std::string, std::string>> digikamRoots;
    // darktable's library (`library.db`) and a Lightroom Classic catalog (`.lrcat`), the same way, under the ids
    // "darktable-db" and "lightroom". The roots replace the beginning of a folder that is not where the base says
    // (see BaseOptions).
    std::string darktableDb;
    std::vector<std::pair<std::string, std::string>> darktableRoots;
    std::string lightroomCatalog;
    std::vector<std::pair<std::string, std::string>> lightroomRoots;
    bool full = false;                   // false: read again only what changed (size or date)
    std::string trigger = "cli";
    int probeTimeoutMs = 5000;
    ExifSessionOptions exif;             // `libraryTags` is set by the pass from `providers`
    std::function<void(const IndexProgress&)> progress;
    // Asked between two files: returning true stops the pass, which ends "interrupted" with what was read so far
    // saved and no file marked gone (a part of a folder says nothing about the rest).
    std::function<bool()> cancelled;
};

struct IndexResult {
    int runId = -1;
    // "done"; "interrupted" (a source went away, or the person stopped it); "incomplete" (some writes to the catalog failed:
    // a full disk, a catalog locked by another program); "failed" (the pass could not even be recorded).
    std::string state;
    RunCounts counts;
    int writeFailures = 0;  // writes to the catalog that failed during the pass; they are also counted in `counts.errors`
    std::string error;  // set when the pass could not start (ExifTool missing, a base of another program that cannot be read)
    std::vector<std::string> warnings;  // what was left out and why (a folder of another program's base not found on this machine)
};

// Indexes the active folders, or only `folderIds` when given.
IndexResult runIndex(Catalog& catalog, const IndexOptions& options, const std::vector<int>& folderIds = {});

// Digest of what decides whether a photo's library must be read again: the providers in use, the rule that settles a
// disagreement between sidecars, and each matched sidecar's name, size and date. Changing the rule changes the digest, so the
// next pass reads the sidecars again (the image files are not opened).
// `extra` is what a source with no file says about the photo (the digest of what digiKam, darktable or Lightroom say): when it changes, the photo is read again.
std::string libraryFingerprint(const std::vector<SidecarRef>& refs, const std::vector<std::string>& providers,
                               const std::string& preferred = std::string(), const std::string& extra = std::string());

}  // namespace sillage

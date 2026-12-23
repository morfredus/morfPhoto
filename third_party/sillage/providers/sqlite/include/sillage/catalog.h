// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
//
// Writing the catalog: the statements an indexing pass needs, on morfPhoto's schema (see database.h).
// A statement that fails is reported through `error()` and the call returns false or an empty result: the
// indexer decides what a failure means. All writes of a pass go through one connection, one thread.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "sillage/context.h"
#include "sillage/database.h"
#include "sillage/exiftool.h"
#include "sillage/scanner.h"
#include "sillage/sidecars.h"

namespace sillage {

// The set of tags a photo is read with. Raised whenever a program reads more (a new tag in the list asked of ExifTool).
inline constexpr int kReadLevel = 8;  // 8: ExifTool's verdict, so that an unreadable file is told apart. 7: the history digiKam writes in the files it saves (the crop of its image editor). 6: the size of the frame (DefaultCropSize, ImageWidth...), for the crop in pixels

struct FolderRow {
    int id = 0;
    std::string path, rootPath;
    bool recursive = true, enabled = true, removable = false;
};

// A folder as a settings window lists it: watched, or removed and kept aside.
struct FolderInfo {
    int id = 0;
    std::string path, rootPath;
    bool recursive = true;
    std::string removedAt;   // empty while the folder is watched
    std::string lastScanAt;  // empty when no pass has read it yet
    std::int64_t photos = 0;  // files present now
};

struct KnownFile {
    int id = 0;
    std::int64_t size = 0, mtime = 0;
    std::string state;  // present, missing, deleted
};

struct RunCounts {
    int seen = 0, created = 0, updated = 0, missing = 0, unavailable = 0, errors = 0;
};

struct LibraryState {
    int id = 0;
    std::string fingerprint;  // empty: the library has not read this file yet
};

class Catalog {
public:
    explicit Catalog(Database& db) : db_(db) {}
    const std::string& error() const { return error_; }
    // How many statements, openings and closings of a transaction failed since this object was made. A pass reads it to say that
    // the catalog is incomplete (a full disk, a catalog locked by another program) instead of ending "done" with data missing.
    int failedWrites() const { return failures_; }

    // Folders. `addFolder` returns the id of an existing folder with the same path, or creates it; 0 when it could not.

    int addFolder(const std::string& path, const std::string& rootPath, const std::string& label, bool recursive,
                  const std::string& now);
    std::vector<FolderRow> activeFolders();  // enabled and not removed
    std::vector<FolderInfo> allFolders();    // watched and removed ones, by path
    // Stops watching a folder. Soft, as in morfPhoto: its files are kept but marked deleted (so the analyses no longer
    // count them), and the folder is only set aside. Nothing is erased from the catalog, nothing from the disk.
    bool removeFolder(int folderId, const std::string& now);
    // Watches a removed folder again. Its files come back at the next pass, which sees them still on the disk.
    void restoreFolder(int folderId);
    // Erases a folder, watched or removed, with everything the catalog holds about its photos. No way back but indexing
    // the folder again. Nothing is erased from the disk. The file of the catalog is then compacted.
    bool deleteFolder(int folderId);
    // The same for every removed folder at once. Watched folders are not touched.
    bool purgeRemovedFolders();
    void setFolderScanned(int folderId, const std::string& when);

    // Files of a folder, by path.
    std::unordered_map<std::string, KnownFile> knownFiles(int folderId);
    void insertFile(int folderId, const FileEntry& f, const ExifRecord& exif, bool exifOk, const std::string& now);
    // A failed read keeps the old shooting values (a hiccup must not erase what is known).
    void updateFile(int fileId, const FileEntry& f, const ExifRecord& exif, bool exifOk, const std::string& now);
    void touchSeen(int fileId, const std::string& now);
    void markMissing(const std::vector<int>& fileIds, const std::string& now);

    // History of the passes. `startRun` returns 0 when the pass could not be recorded.
    int startRun(const std::string& mode, const std::string& trigger, const std::string& startedAt);
    void finishRun(int runId, const std::string& state, const RunCounts& counts, const std::string& finishedAt);
    void logError(int runId, const std::string& path, const std::string& stage, const std::string& message,
                  const std::string& when);
    // files_seen of the latest pass: the estimate a new pass starts its progress from (-1: none yet).
    std::int64_t lastFilesSeen();

    // Folder contexts: a rebuildable copy of the `.morfphoto.json` files. Keyed by the folder of the photos.
    std::unordered_map<std::string, std::int64_t> knownContextMtimes();  // folder -> date of the file last read
    void upsertContext(const FolderContext& context, const std::string& now);
    void deleteContext(const std::string& directory);

    // Library.
    std::unordered_map<std::string, LibraryState> libraryState(int folderId);
    std::string rawExif(int fileId);  // the embedded tags ExifTool gave, as stored ("" when none)
    void writeLibrary(int fileId, const std::string& fingerprint, const LibraryResult& result);

    // What the catalog says about itself. The read level is the set of tags the photos were read with (see kReadLevel in
    // indexer.h): a catalog that was never stamped was read by a program from before the level existed, which is level 1.
    // A catalog with no photo has nothing to read again, whatever its level.
    int readLevel();
    void setReadLevel(int level);
    std::int64_t presentFiles();
    // True when photos are there and were read with fewer tags than this program asks for: the information the new tags
    // carry is missing until the photos are read again. A full pass over every watched folder, or the first pass of an empty
    // catalog, stamps the catalog with `kReadLevel`.
    bool needsReread(int level = kReadLevel) { return presentFiles() > 0 && readLevel() < level; }

    // One transaction around many writes: one write per file without it would be slow.
    bool begin();
    bool commit();

private:
    bool eraseFolders(int folderId);  // 0: every removed folder

    Database& db_;
    std::string error_;
    int failures_ = 0;
};

}  // namespace sillage

// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
//
// Walking a watched folder: which images and which sidecar files it holds, with their size and date. Nothing
// is opened or read. The rules are morfPhoto's (same image extensions, same file types), so both find the same
// files. Paths are UTF-8 with forward slashes on every system.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "sillage/sidecars.h"  // SidecarFile: a sidecar file as the walk finds it (folder, name, size, date)

namespace sillage {

struct FileEntry {
    std::string path;       // full path, forward slashes
    std::string directory;  // its folder
    std::string filename;
    std::string extension;  // lowercase, with the dot (".nef")
    std::string fileType;   // "raw", "jpeg", "tiff", "heic", "png", "webp" or "other"
    std::int64_t size = 0;
    std::int64_t mtime = 0;  // seconds since 1970, whole seconds
    bool isSymlink = false;
};

struct ScanOptions {
    bool recursive = true;
    bool collectSidecars = true;
    // Extensions (lowercase, with the dot) kept as sidecar files. Reading them is another provider's work.
    std::vector<std::string> sidecarExtensions = {".xmp", ".dop", ".pp3", ".arp"};
    // Asked every `checkEvery` entries: false means the source went away (a network share, a removable
    // disk), and the walk stops at once and reports itself incomplete, so no file is taken for gone.
    std::function<bool()> stillAvailable;
    int checkEvery = 256;
};

struct ScanResult {
    std::vector<FileEntry> files;
    std::vector<SidecarFile> sidecars;
    bool completed = false;  // false: interrupted, what is listed is a part only
    std::string error;       // why the walk stopped, when it did
};

ScanResult scanFolder(const std::string& folder, const ScanOptions& options = {});

// "raw", "jpeg", "tiff", "heic", "png", "webp", or "other". `extension` with or without the dot, any case.
std::string fileTypeFor(const std::string& extension);
// The date of one file in whole seconds since 1970, or nothing when it cannot be read (it does not exist).
std::optional<std::int64_t> fileModifiedTime(const std::string& path);
// Is it an extension the engine indexes as an image (a RAW or one of the explicit types).
bool isImageExtension(const std::string& extension);

// A path the way the catalog keeps it: forward slashes, one slash between two names and none at the end (the root of a drive
// or of the system stays whole, a network path keeps its two leading slashes), a relative path made whole from the folder the
// program runs in, a Windows drive letter in capitals. Elsewhere than Windows a backslash is a letter of a name and is kept. The same text whoever gives the path: the program, the command line or another program that uses the engine.
std::string normalizedPath(const std::string& path);

// Is `candidate` the root or under one of `roots`, once both are made absolute and cleaned (`..` removed,
// links resolved where they exist). Case-insensitive on Windows.
bool isWithinRoots(const std::string& candidate, const std::vector<std::string>& roots);

// Is `path` an existing folder, answered within `timeoutMs`. A dead network mount can block a plain check for
// minutes, so the check runs on its own thread and a late answer counts as "no". 0 waits for ever.
bool probeAccessible(const std::string& path, int timeoutMs);

}  // namespace sillage

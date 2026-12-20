// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
//
// Running ExifTool: one persistent process (`-stay_open`) to which the files are sent one by one.
// Starting a process per file would be ruinous on a library of tens of thousands of images.
//
// Not for concurrent use: one session (hence one ExifTool process) per indexing thread.
#pragma once

#include <memory>
#include <string>

#include "sillage/exiftool.h"

namespace sillage {

struct ExifSessionOptions {
    std::string binary = "exiftool";  // looked up on the PATH when it has no folder
    bool stayOpen = true;             // false: one process per file (slow, nothing to lose track of)
    bool libraryTags = false;         // also ask for the XMP tags of the library (embedded provider)
    int timeoutMs = 15000;            // without any answer for this long, the file counts as failed
};

class ExifToolSession {
public:
    explicit ExifToolSession(ExifSessionOptions options = {});
    ~ExifToolSession();  // ends the process properly
    ExifToolSession(const ExifToolSession&) = delete;
    ExifToolSession& operator=(const ExifToolSession&) = delete;

    // Checks that ExifTool can be started, by running `binary -ver`. Done once at startup, to report a
    // missing binary clearly rather than let every file fail silently (images indexed, metadata empty).
    // On success `detail` receives "ExifTool 13.59", otherwise the cause.
    static bool probe(const std::string& binary, std::string* detail = nullptr);

    // Reads one image. Never throws: a failure is a record with `ok` false and the reason in `error`.
    // After a failure that leaves the process in doubt (no answer in time, process gone) it is killed
    // and a new one is started for the next file, so one bad file cannot spoil the ones after it.
    ExifRecord extract(const std::string& path);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace sillage

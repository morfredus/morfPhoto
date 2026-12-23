// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
//
// The catalog database. The schema started as morfPhoto's (versions 1 to 9); from version 10 it is Sillage's own and morfPhoto does not
// follow it (`PRAGMA user_version`). Opening for reading never modifies the file.
#pragma once

#include <memory>
#include <string>

#include "sillage/dataset.h"

struct sqlite3;

namespace sillage {

inline constexpr int kSchemaVersion = 10;

class Database {
public:
    enum class Mode { ReadOnly, ReadWrite };  // ReadWrite creates the file if it is missing

    // Opens the base; null with `error` filled when it cannot be opened.
    static std::unique_ptr<Database> open(const std::string& path, Mode mode, std::string* error);
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    // The version the base is at (0 for a new one).
    int schemaVersion() const;
    // Applies each missing migration, in order, each in its own transaction, then seals the version.
    // A base newer than this program knows is refused (it would be read wrongly).
    bool migrate(std::string* error);

    // One statement that returns nothing.
    bool exec(const std::string& sql, std::string* error);
    sqlite3* handle() const { return db_; }

private:
    Database() = default;
    sqlite3* db_ = nullptr;
};

struct LoadOptions {
    bool library = true;  // the sidecar and embedded XMP columns (needs schema 8)
    bool gps = true;      // position, the image's own first and a sidecar's as a fallback
};

struct LoadResult {
    DatasetPtr dataset;                 // null when `error` is not empty
    std::string error;
    std::vector<std::string> warnings;  // what was left out and why
    // The path of the file behind each row of the dataset, in the same order: the dataset holds none, the host that shows
    // the files keeps this beside it.
    std::vector<std::string> paths;
};

// The analysable photos of the base (present, and not in a folder left out of the analyses), as an engine
// dataset. The query is morfPhoto's own, so the result is what its dataset export would give.
LoadResult loadDataset(const Database& db, LoadOptions options = {});

// Stable identity of a shot across machines: name (lowercased), size and shooting date, never the path.
// FNV-1a 64 bits, the same as morfPhoto's, so datasets from both agree.
std::uint64_t fingerprintOf(const std::string& filename, std::int64_t size, const std::string& takenAt);

}  // namespace sillage

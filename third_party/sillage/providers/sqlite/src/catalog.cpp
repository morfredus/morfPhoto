// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/catalog.h"

#include <algorithm>
#include <cstdlib>

#include <nlohmann/json.hpp>

#include "sillage/text.h"
#include "statement.h"

namespace sillage {

namespace {

using sqlite_internal::Bind;
using sqlite_internal::Stmt;

Bind optStr(const std::optional<std::string>& v) { return v ? Bind(*v) : Bind(nullptr); }
Bind optDbl(const std::optional<double>& v) { return v ? Bind(*v) : Bind(nullptr); }
Bind optInt(const std::optional<int>& v) { return v ? Bind(static_cast<std::int64_t>(*v)) : Bind(nullptr); }
Bind optBool(const std::optional<bool>& v) { return v ? Bind(static_cast<std::int64_t>(*v ? 1 : 0)) : Bind(nullptr); }
Bind num(std::int64_t v) { return Bind(v); }

}  // namespace

#define SILLAGE_RUN(sql, ...)                                           \
    do {                                                                \
        Stmt sillageStmt(db_.handle(), sql, std::vector<Bind>{__VA_ARGS__}); \
        if (!sillageStmt.run(&error_)) ++failures_;                     \
    } while (0)

int Catalog::addFolder(const std::string& path, const std::string& rootPath, const std::string& label, bool recursive,
                       const std::string& now) {
    {
        // A folder is found whatever the case of its name on Windows, where `Photos` and `photos` are one folder.
#ifdef _WIN32
        const char* find = "SELECT id, deleted_at FROM folders WHERE path = ? COLLATE NOCASE";
#else
        const char* find = "SELECT id, deleted_at FROM folders WHERE path = ?";
#endif
        Stmt q(db_.handle(), find, {Bind(path)});
        if (q.next()) {
            const int id = static_cast<int>(q.integer(0));
            const bool removed = !q.isNull(1);
            if (removed) restoreFolder(id);  // asking for a folder again is watching it again
            return id;
        }
    }
    const int before = failures_;
    SILLAGE_RUN("INSERT INTO folders (path, root_path, label, recursive, added_at) VALUES (?,?,?,?,?)",
                Bind(path), Bind(rootPath), label.empty() ? Bind(nullptr) : Bind(label), num(recursive ? 1 : 0), Bind(now));
    // After a failed insert the last row id is the one of an earlier insert: it must not be taken for this folder's.
    if (failures_ != before) return 0;
    return static_cast<int>(sqlite3_last_insert_rowid(db_.handle()));
}

std::vector<FolderRow> Catalog::activeFolders() {
    std::vector<FolderRow> out;
    Stmt q(db_.handle(), "SELECT id, path, root_path, recursive, enabled, removable FROM folders "
                         "WHERE enabled = 1 AND deleted_at IS NULL", {});
    while (q.next()) out.push_back({static_cast<int>(q.integer(0)), q.text(1), q.text(2), q.integer(3) != 0, q.integer(4) != 0, q.integer(5) != 0});
    return out;
}

std::vector<FolderInfo> Catalog::allFolders() {
    std::vector<FolderInfo> out;
    Stmt q(db_.handle(), "SELECT f.id, f.path, f.root_path, f.recursive, f.deleted_at, f.last_scan_at, "
                         "(SELECT COUNT(*) FROM files x WHERE x.folder_id = f.id AND x.state = 'present') "
                         "FROM folders f ORDER BY f.path", {});
    while (q.next()) out.push_back({static_cast<int>(q.integer(0)), q.text(1), q.text(2), q.integer(3) != 0, q.text(4), q.text(5), q.integer(6)});
    return out;
}

bool Catalog::removeFolder(int folderId, const std::string& now) {
    // Both updates or neither: a folder set aside with its files still counted would mislead the analyses.
    if (!begin()) return false;
    error_.clear();
    SILLAGE_RUN("UPDATE files SET state = 'deleted', disappeared_at = ? WHERE folder_id = ? AND state != 'deleted'", Bind(now), num(folderId));
    if (error_.empty()) SILLAGE_RUN("UPDATE folders SET enabled = 0, deleted_at = ? WHERE id = ?", Bind(now), num(folderId));
    if (!error_.empty()) {
        std::string ignored;
        db_.exec("ROLLBACK", &ignored);
        return false;
    }
    return commit();
}

void Catalog::restoreFolder(int folderId) {
    SILLAGE_RUN("UPDATE folders SET enabled = 1, auto_disabled = 0, deleted_at = NULL WHERE id = ?", num(folderId));
}

bool Catalog::deleteFolder(int folderId) { return folderId > 0 && eraseFolders(folderId); }

bool Catalog::purgeRemovedFolders() { return eraseFolders(0); }

bool Catalog::eraseFolders(int folderId) {
#define SILLAGE_DOOMED "SELECT id FROM folders WHERE id = ?1 OR (?1 = 0 AND deleted_at IS NOT NULL)"
    if (!begin()) return false;
    error_.clear();
    // The library of a file goes with it (cascade). Contexts are keyed by directory: those left with no file go too.
    SILLAGE_RUN("DELETE FROM files WHERE folder_id IN (" SILLAGE_DOOMED ")", num(folderId));
    if (error_.empty()) SILLAGE_RUN("DELETE FROM folders WHERE id IN (" SILLAGE_DOOMED ")", num(folderId));
    if (error_.empty() && !db_.exec("DELETE FROM folder_contexts WHERE directory NOT IN (SELECT directory FROM files)", &error_)) ++failures_;
#undef SILLAGE_DOOMED
    if (!error_.empty()) {
        std::string ignored;
        db_.exec("ROLLBACK", &ignored);
        return false;
    }
    if (!commit()) return false;
    // Gives the space back to the disk. A failure (another program reading) loses nothing: the space is reused.
    // ponytail: runs on the caller's thread, a few seconds on a very large catalog; move to a worker if it shows.
    std::string ignored;
    db_.exec("VACUUM", &ignored);
    return true;
}

void Catalog::setFolderScanned(int folderId, const std::string& when) {
    SILLAGE_RUN("UPDATE folders SET last_scan_at = ? WHERE id = ?", Bind(when), num(folderId));
}

std::unordered_map<std::string, KnownFile> Catalog::knownFiles(int folderId) {
    std::unordered_map<std::string, KnownFile> out;
    Stmt q(db_.handle(), "SELECT id, path, size, mtime, state FROM files WHERE folder_id = ?", {num(folderId)});
    while (q.next()) out[q.text(1)] = {static_cast<int>(q.integer(0)), q.integer(2), q.integer(3), q.text(4)};
    return out;
}

void Catalog::insertFile(int folderId, const FileEntry& f, const ExifRecord& e, bool exifOk, const std::string& now) {
    SILLAGE_RUN(
        "INSERT INTO files (folder_id, path, directory, filename, extension, file_type, size, mtime, state, exif_ok, "
        "first_seen_at, last_seen_at, last_indexed_at, taken_at, make, camera_model, lens, focal_length, "
        "focal_length_35mm, aperture, shutter_speed, shutter_speed_s, iso, exposure_compensation, rating, latitude, "
        "longitude, raw_exif) VALUES (?,?,?,?,?,?,?,?,'present',?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
        num(folderId), Bind(f.path), Bind(f.directory), Bind(f.filename), Bind(f.extension), Bind(f.fileType),
        num(f.size), num(f.mtime), num(exifOk ? 1 : 0), Bind(now), Bind(now), Bind(now), optStr(e.takenAt), optStr(e.make),
        optStr(e.model), optStr(e.lens), optDbl(e.focalLength), optDbl(e.focalLength35), optDbl(e.aperture),
        optStr(e.shutterText), optDbl(e.shutterSeconds), optInt(e.iso), optDbl(e.exposureCompensation), optInt(e.rating),
        optDbl(e.latitude), optDbl(e.longitude), e.rawJson.empty() || e.rawJson == "{}" ? Bind(nullptr) : Bind(e.rawJson));
}

void Catalog::updateFile(int fileId, const FileEntry& f, const ExifRecord& e, bool exifOk, const std::string& now) {
    std::string sql =
        "UPDATE files SET directory = ?, filename = ?, extension = ?, file_type = ?, size = ?, mtime = ?, exif_ok = ?, "
        "last_seen_at = ?, last_indexed_at = ?, state = 'present', disappeared_at = NULL";
    std::vector<Bind> binds = {Bind(f.directory), Bind(f.filename), Bind(f.extension), Bind(f.fileType), num(f.size), num(f.mtime),
                               num(exifOk ? 1 : 0), Bind(now), Bind(now)};
    if (exifOk) {
        sql += ", taken_at = ?, make = ?, camera_model = ?, lens = ?, focal_length = ?, focal_length_35mm = ?, aperture = ?, "
               "shutter_speed = ?, shutter_speed_s = ?, iso = ?, exposure_compensation = ?, rating = ?, latitude = ?, "
               "longitude = ?, raw_exif = ?";
        for (const Bind& b : {optStr(e.takenAt), optStr(e.make), optStr(e.model), optStr(e.lens), optDbl(e.focalLength),
                              optDbl(e.focalLength35), optDbl(e.aperture), optStr(e.shutterText), optDbl(e.shutterSeconds),
                              optInt(e.iso), optDbl(e.exposureCompensation), optInt(e.rating), optDbl(e.latitude), optDbl(e.longitude),
                              e.rawJson.empty() || e.rawJson == "{}" ? Bind(nullptr) : Bind(e.rawJson)})
            binds.push_back(b);
    }
    sql += " WHERE id = ?";
    binds.push_back(num(fileId));
    Stmt s(db_.handle(), sql, binds);
    if (!s.run(&error_)) ++failures_;
}

void Catalog::touchSeen(int fileId, const std::string& now) {
    SILLAGE_RUN("UPDATE files SET last_seen_at = ?, state = 'present', disappeared_at = NULL WHERE id = ?", Bind(now), num(fileId));
}

void Catalog::markMissing(const std::vector<int>& ids, const std::string& now) {
    for (int id : ids)  // one by one: a list of thousands would exceed the limit of bound values
        SILLAGE_RUN("UPDATE files SET state = 'missing', disappeared_at = ? WHERE id = ? AND state != 'missing'", Bind(now), num(id));
}

int Catalog::startRun(const std::string& mode, const std::string& trigger, const std::string& startedAt) {
    const int before = failures_;
    SILLAGE_RUN("INSERT INTO index_runs (started_at, mode, trigger, state) VALUES (?, ?, ?, 'running')", Bind(startedAt), Bind(mode), Bind(trigger));
    if (failures_ != before) return 0;
    return static_cast<int>(sqlite3_last_insert_rowid(db_.handle()));
}

void Catalog::finishRun(int runId, const std::string& state, const RunCounts& c, const std::string& finishedAt) {
    SILLAGE_RUN("UPDATE index_runs SET finished_at = ?, state = ?, files_seen = ?, files_new = ?, files_updated = ?, "
                "files_missing = ?, files_unavailable = ?, errors_count = ? WHERE id = ?",
                Bind(finishedAt), Bind(state), num(c.seen), num(c.created), num(c.updated), num(c.missing), num(c.unavailable),
                num(c.errors), num(runId));
}

void Catalog::logError(int runId, const std::string& path, const std::string& stage, const std::string& message, const std::string& when) {
    SILLAGE_RUN("INSERT INTO index_errors (run_id, path, stage, message, occurred_at) VALUES (?, ?, ?, ?, ?)",
                num(runId), path.empty() ? Bind(nullptr) : Bind(path), Bind(stage), Bind(message), Bind(when));
}

int Catalog::readLevel() {
    Stmt q(db_.handle(), "SELECT value FROM meta WHERE key = 'read_level'", {});
    return q.ok() && q.next() ? std::max(1, std::atoi(q.text(0).c_str())) : 1;
}

void Catalog::setReadLevel(int level) {
    SILLAGE_RUN("INSERT INTO meta (key, value) VALUES ('read_level', ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value",
                Bind(std::to_string(level)));
}

std::int64_t Catalog::presentFiles() {
    Stmt q(db_.handle(), "SELECT COUNT(*) FROM files WHERE state = 'present'", {});
    return q.ok() && q.next() ? q.integer(0) : 0;
}

std::int64_t Catalog::lastFilesSeen() {
    Stmt q(db_.handle(), "SELECT files_seen FROM index_runs ORDER BY id DESC LIMIT 1", {});
    return q.next() ? q.integer(0) : -1;
}

std::unordered_map<std::string, std::int64_t> Catalog::knownContextMtimes() {
    std::unordered_map<std::string, std::int64_t> out;
    Stmt q(db_.handle(), "SELECT directory, source_mtime FROM folder_contexts", {});
    while (q.next()) out[q.text(0)] = q.integer(1);
    return out;
}

void Catalog::upsertContext(const FolderContext& c, const std::string& now) {
    const std::string warnings = text::join(c.warnings, ',');
    SILLAGE_RUN("INSERT INTO folder_contexts (directory, schema, context, subject, motif, description, created, updated, "
                "source_mtime, status, warnings, error, indexed_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?) "
                "ON CONFLICT(directory) DO UPDATE SET schema=excluded.schema, context=excluded.context, subject=excluded.subject, "
                "motif=excluded.motif, description=excluded.description, created=excluded.created, updated=excluded.updated, "
                "source_mtime=excluded.source_mtime, status=excluded.status, warnings=excluded.warnings, error=excluded.error, "
                "indexed_at=excluded.indexed_at",
                Bind(c.directory), num(c.schema), optStr(c.context), optStr(c.subject), optStr(c.motif), optStr(c.description),
                optStr(c.created), optStr(c.updated), num(c.sourceMtime), Bind(c.status),
                warnings.empty() ? Bind(nullptr) : Bind(warnings), c.error.empty() ? Bind(nullptr) : Bind(c.error), Bind(now));
}

void Catalog::deleteContext(const std::string& directory) {
    SILLAGE_RUN("DELETE FROM folder_contexts WHERE directory = ?", Bind(directory));
}

std::unordered_map<std::string, LibraryState> Catalog::libraryState(int folderId) {
    std::unordered_map<std::string, LibraryState> out;
    Stmt q(db_.handle(), "SELECT f.path, f.id, lf.fingerprint FROM files f LEFT JOIN library_files lf ON lf.file_id = f.id "
                         "WHERE f.folder_id = ?", {num(folderId)});
    while (q.next()) out[q.text(0)] = {static_cast<int>(q.integer(1)), q.text(2)};
    return out;
}

std::string Catalog::rawExif(int fileId) {
    Stmt q(db_.handle(), "SELECT raw_exif FROM files WHERE id = ?", {num(fileId)});
    return q.next() ? q.text(0) : std::string();
}

void Catalog::writeLibrary(int fileId, const std::string& fingerprint, const LibraryResult& r) {
    SILLAGE_RUN("DELETE FROM library_versions WHERE file_id = ?", num(fileId));  // the keywords go with them (cascade)
    SILLAGE_RUN("DELETE FROM library_sidecars WHERE file_id = ?", num(fileId));
    for (const LibraryVersion& v : r.versions) {
        nlohmann::json sources = nlohmann::json::object();
        for (const auto& kv : v.sources) sources[kv.first] = kv.second;
        const int before = failures_;
        SILLAGE_RUN("INSERT INTO library_versions (file_id, version, is_copy, name, rating, rejected, labels, edited, title, "
                    "description, creator, rights, sources, picked, crop_w, crop_h, crop_pixels) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
                    num(fileId), num(v.version), num(v.isCopy ? 1 : 0), optStr(v.name), optInt(v.rating), optBool(v.rejected),
                    num(v.labels), optBool(v.edited), optStr(v.title), optStr(v.description), optStr(v.creator), optStr(v.rights),
                    Bind(sources.dump()), optBool(v.picked), v.crop ? optDbl(v.crop->w) : optDbl(std::nullopt),
                    v.crop ? optDbl(v.crop->h) : optDbl(std::nullopt), v.crop ? num(v.crop->pixels ? 1 : 0) : Bind(nullptr));
        if (failures_ != before) continue;  // no row: the last row id would be that of an earlier version, and take its keywords
        const std::int64_t versionId = sqlite3_last_insert_rowid(db_.handle());
        for (const std::string& k : v.keywords)
            SILLAGE_RUN("INSERT OR IGNORE INTO library_keywords (version_id, keyword) VALUES (?,?)", num(versionId), Bind(k));
    }
    for (const SidecarEntry& s : r.sidecars)
        SILLAGE_RUN("INSERT OR REPLACE INTO library_sidecars (file_id, name, source, readable) VALUES (?,?,?,?)", num(fileId),
                    Bind(s.name), s.source.empty() ? Bind(nullptr) : Bind(s.source), num(s.readable ? 1 : 0));
    SILLAGE_RUN("INSERT OR REPLACE INTO library_files (file_id, fingerprint, versions, main_source, gps_latitude, gps_longitude, "
                "gps_source) VALUES (?,?,?,?,?,?,?)", num(fileId), Bind(fingerprint), num(static_cast<std::int64_t>(r.versions.size())),
                r.mainSource.empty() ? Bind(nullptr) : Bind(r.mainSource), optDbl(r.latitude), optDbl(r.longitude),
                r.gpsSource.empty() ? Bind(nullptr) : Bind(r.gpsSource));
}

bool Catalog::begin() {
    const bool ok = db_.exec("BEGIN", &error_);
    if (!ok) ++failures_;
    return ok;
}

bool Catalog::commit() {
    const bool ok = db_.exec("COMMIT", &error_);
    if (!ok) ++failures_;
    return ok;
}

}  // namespace sillage

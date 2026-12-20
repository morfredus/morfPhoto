// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
//
// The catalog schema, versions 1 to 8, copied from morfPhoto so that both programs share one base.
// Values are stored raw: 49, 50 and 51 mm stay 49, 50 and 51; a RAW and its JPEG are two rows. What
// each version adds is told in front of it. Every statement is idempotent only through the version
// number (`PRAGMA user_version`): a migration is never replayed.
#include "schema.h"

namespace sillage::detail {

namespace {

std::vector<std::string> v1() {
    return {
        // folders: what the person asked to watch, always under an allowed root.
        "CREATE TABLE folders ("
        "  id            INTEGER PRIMARY KEY,"
        "  path          TEXT    NOT NULL UNIQUE,"
        "  root_path     TEXT    NOT NULL,"
        "  label         TEXT,"
        "  enabled       INTEGER NOT NULL DEFAULT 1,"
        "  auto_disabled INTEGER NOT NULL DEFAULT 0,"
        "  recursive     INTEGER NOT NULL DEFAULT 1,"
        "  added_at      TEXT    NOT NULL,"
        "  last_scan_at  TEXT"
        ")",
        // files: one row per file on disk. (path, size, mtime) decides whether to read it again (no hash).
        // `taken_year` is computed, so a grouping by year does not reparse the date every time.
        "CREATE TABLE files ("
        "  id                    INTEGER PRIMARY KEY,"
        "  folder_id             INTEGER NOT NULL REFERENCES folders(id),"
        "  path                  TEXT    NOT NULL UNIQUE,"
        "  directory             TEXT    NOT NULL,"
        "  filename              TEXT    NOT NULL,"
        "  extension             TEXT,"
        "  file_type             TEXT,"
        "  size                  INTEGER NOT NULL,"
        "  mtime                 INTEGER NOT NULL,"
        "  taken_at              TEXT,"
        "  taken_year            INTEGER GENERATED ALWAYS AS"
        "                        (CAST(strftime('%Y', taken_at) AS INTEGER)) STORED,"
        "  make                  TEXT,"
        "  camera_model          TEXT,"
        "  lens                  TEXT,"
        "  focal_length          REAL,"
        "  focal_length_35mm     REAL,"
        "  aperture              REAL,"
        "  shutter_speed         TEXT,"
        "  shutter_speed_s       REAL,"
        "  iso                   INTEGER,"
        "  exposure_compensation REAL,"
        "  rating                INTEGER,"
        "  latitude              REAL,"
        "  longitude             REAL,"
        "  raw_exif              TEXT,"
        "  state                 TEXT    NOT NULL DEFAULT 'present',"
        "  exif_ok               INTEGER NOT NULL DEFAULT 0,"
        "  first_seen_at         TEXT    NOT NULL,"
        "  last_seen_at          TEXT    NOT NULL,"
        "  last_indexed_at       TEXT    NOT NULL,"
        "  disappeared_at        TEXT"
        ")",
        "CREATE INDEX idx_files_folder ON files(folder_id)",
        "CREATE INDEX idx_files_state  ON files(state)",
        "CREATE INDEX idx_files_year   ON files(taken_year)",
        "CREATE INDEX idx_files_camera ON files(camera_model)",
        "CREATE INDEX idx_files_lens   ON files(lens)",
        "CREATE INDEX idx_files_type   ON files(file_type)",
        // index_runs: the history of passes (progress, counters, trigger).
        "CREATE TABLE index_runs ("
        "  id            INTEGER PRIMARY KEY,"
        "  started_at    TEXT    NOT NULL,"
        "  finished_at   TEXT,"
        "  mode          TEXT    NOT NULL,"
        "  trigger       TEXT    NOT NULL DEFAULT 'watch',"
        "  state         TEXT    NOT NULL,"
        "  files_seen    INTEGER NOT NULL DEFAULT 0,"
        "  files_new     INTEGER NOT NULL DEFAULT 0,"
        "  files_updated INTEGER NOT NULL DEFAULT 0,"
        "  files_missing INTEGER NOT NULL DEFAULT 0,"
        "  errors_count  INTEGER NOT NULL DEFAULT 0"
        ")",
        // index_errors: errors per file, never swallowed.
        "CREATE TABLE index_errors ("
        "  id          INTEGER PRIMARY KEY,"
        "  run_id      INTEGER NOT NULL REFERENCES index_runs(id),"
        "  path        TEXT,"
        "  stage       TEXT    NOT NULL,"
        "  message     TEXT    NOT NULL,"
        "  occurred_at TEXT    NOT NULL"
        ")",
    };
}

// 2: a removed folder (soft delete, restorable) is told apart from one that is only disabled.
std::vector<std::string> v2() { return {"ALTER TABLE folders ADD COLUMN deleted_at TEXT"}; }

// 3: a pass interrupted by an unavailable source is visible; no file is marked gone then.
std::vector<std::string> v3() {
    return {"ALTER TABLE index_runs ADD COLUMN files_unavailable INTEGER NOT NULL DEFAULT 0"};
}

// 4: removable media (their absence is normal, files are never marked gone), the media's label, and
// leaving a folder out of the analyses without deleting its data.
std::vector<std::string> v4() {
    return {
        "ALTER TABLE folders ADD COLUMN removable INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE folders ADD COLUMN volume_label TEXT",
        "ALTER TABLE folders ADD COLUMN analytics_excluded INTEGER NOT NULL DEFAULT 0",
    };
}

// 5: photographic context per directory (the `.morfphoto.json` file is the truth, this is its projection).
// The key is the real directory (files.directory); no file means no row ("not qualified").
std::vector<std::string> v5() {
    return {
        "CREATE TABLE folder_contexts ("
        "  directory     TEXT    PRIMARY KEY,"
        "  schema        INTEGER,"
        "  context       TEXT,"
        "  subject       TEXT,"
        "  motif         TEXT,"
        "  description   TEXT,"
        "  created       TEXT,"
        "  updated       TEXT,"
        "  source_mtime  INTEGER,"
        "  status        TEXT    NOT NULL,"
        "  warnings      TEXT,"
        "  error         TEXT,"
        "  indexed_at    TEXT    NOT NULL"
        ")",
        "CREATE INDEX idx_ctx_context ON folder_contexts(context)",
        "CREATE INDEX idx_ctx_subject ON folder_contexts(subject)",
    };
}

// 6: composite index (directory, state): without it the summary joins scanned the whole table.
std::vector<std::string> v6() {
    return {"CREATE INDEX IF NOT EXISTS idx_files_dir_state ON files(directory, state)"};
}

// 7: the library (sidecars and embedded XMP). `files` does not change. All rebuildable from the sidecars;
// ON DELETE CASCADE follows the life of `files`. An unknown value stays NULL (no rating is not zero stars).
std::vector<std::string> v7() {
    return {
        "CREATE TABLE library_files ("
        "  file_id        INTEGER PRIMARY KEY REFERENCES files(id) ON DELETE CASCADE,"
        "  fingerprint    TEXT    NOT NULL,"
        "  versions       INTEGER NOT NULL,"
        "  main_source    TEXT,"
        "  gps_latitude   REAL,"
        "  gps_longitude  REAL,"
        "  gps_source     TEXT"
        ")",
        "CREATE TABLE library_versions ("
        "  id           INTEGER PRIMARY KEY,"
        "  file_id      INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,"
        "  version      INTEGER NOT NULL,"
        "  is_copy      INTEGER NOT NULL,"
        "  name         TEXT,"
        "  rating       INTEGER,"
        "  rejected     INTEGER,"
        "  labels       INTEGER NOT NULL,"
        "  edited       INTEGER,"
        "  title        TEXT,"
        "  description  TEXT,"
        "  creator      TEXT,"
        "  rights       TEXT,"
        "  sources      TEXT,"
        "  UNIQUE (file_id, version)"
        ")",
        "CREATE TABLE library_keywords ("
        "  version_id INTEGER NOT NULL REFERENCES library_versions(id) ON DELETE CASCADE,"
        "  keyword    TEXT    NOT NULL,"
        "  PRIMARY KEY (version_id, keyword)"
        ") WITHOUT ROWID",
        "CREATE TABLE library_sidecars ("
        "  file_id  INTEGER NOT NULL REFERENCES files(id) ON DELETE CASCADE,"
        "  name     TEXT    NOT NULL,"
        "  source   TEXT,"
        "  readable INTEGER NOT NULL,"
        "  PRIMARY KEY (file_id, name)"
        ") WITHOUT ROWID",
        "CREATE INDEX idx_library_versions_rating ON library_versions(rating, rejected)",
        "CREATE INDEX idx_library_keywords_kw ON library_keywords(keyword)",
        "CREATE INDEX idx_library_sidecars_source ON library_sidecars(source)",
    };
}

// 8: the "picked" flag of a version. NULL = unknown until the sidecars are read again.
std::vector<std::string> v8() { return {"ALTER TABLE library_versions ADD COLUMN picked INTEGER"}; }

// 9: what the catalog says about itself (key, value). First key: "read_level", the set of tags the photos were read with.
std::vector<std::string> v9() { return {"CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID"}; }

// 10: the crop the person made, per version (Sillage only; morfPhoto does not read it). `crop_w` x `crop_h` is the part of the frame it keeps,
// shares of the frame (0 to 1) or pixels of the processed image when `crop_pixels` is 1 (ART, RawTherapee: the frame size is then read from the
// raw tags of the file). NULL = no sidecar said; 1 x 1 = a known "no crop".
std::vector<std::string> v10() {
    return {"ALTER TABLE library_versions ADD COLUMN crop_w REAL", "ALTER TABLE library_versions ADD COLUMN crop_h REAL",
            "ALTER TABLE library_versions ADD COLUMN crop_pixels INTEGER"};
}

}  // namespace

const std::vector<std::string>& migrationStatements(int version) {
    static const std::vector<std::string> empty;
    static const std::vector<std::string> all[] = {v1(), v2(), v3(), v4(), v5(), v6(), v7(), v8(), v9(), v10()};
    return version >= 1 && version <= 10 ? all[version - 1] : empty;
}

}  // namespace sillage::detail

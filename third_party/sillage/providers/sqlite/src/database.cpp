// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include <sqlite3.h>

#include "schema.h"
#include "sillage/database.h"

namespace sillage {

namespace {
std::string message(sqlite3* db, const char* what) {
    return std::string(what) + ": " + (db ? sqlite3_errmsg(db) : "out of memory");
}
}  // namespace

std::unique_ptr<Database> Database::open(const std::string& path, Mode mode, std::string* error) {
    std::unique_ptr<Database> d(new Database);
    const int flags = mode == Mode::ReadOnly ? SQLITE_OPEN_READONLY : (SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    if (sqlite3_open_v2(path.c_str(), &d->db_, flags | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        if (error) *error = message(d->db_, "cannot open the database");
        return nullptr;
    }
    sqlite3_busy_timeout(d->db_, 5000);  // another program (morfPhoto) may hold the write lock a moment
    if (mode == Mode::ReadWrite) {
        // The cascades of the schema (a file's library goes with it) need foreign keys, which are off by default
        // and per connection. WAL lets another program read the base while a pass writes it.
        std::string ignored;
        d->exec("PRAGMA foreign_keys = ON", &ignored);
        d->exec("PRAGMA journal_mode = WAL", &ignored);
    }
    return d;
}

Database::~Database() {
    if (db_) sqlite3_close(db_);
}

int Database::schemaVersion() const {
    sqlite3_stmt* st = nullptr;
    int v = 0;
    if (sqlite3_prepare_v2(db_, "PRAGMA user_version", -1, &st, nullptr) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        v = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return v;
}

bool Database::exec(const std::string& sql, std::string* error) {
    char* err = nullptr;
    if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
        if (error) *error = std::string(err ? err : "sqlite error") + " (" + sql.substr(0, 60) + ")";
        sqlite3_free(err);
        return false;
    }
    return true;
}

bool Database::migrate(std::string* error) {
    const int current = schemaVersion();
    if (current > kSchemaVersion) {
        if (error) *error = "the database is at version " + std::to_string(current) + ", newer than this program knows (" + std::to_string(kSchemaVersion) + ")";
        return false;
    }
    for (int v = current + 1; v <= kSchemaVersion; ++v) {
        // One transaction per version, with the new number sealed inside it: a failure leaves the base at the
        // previous version, whole.
        if (!exec("BEGIN", error)) return false;
        bool ok = true;
        for (const std::string& s : detail::migrationStatements(v)) ok = ok && exec(s, error);
        ok = ok && exec("PRAGMA user_version = " + std::to_string(v), error);
        if (!ok) {
            exec("ROLLBACK", nullptr);
            return false;
        }
        if (!exec("COMMIT", error)) return false;
    }
    return true;
}

}  // namespace sillage

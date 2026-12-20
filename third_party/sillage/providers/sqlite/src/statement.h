// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// The one prepared-statement wrapper of the SQLite provider (internal, not installed): the catalog writes and the
// dataset read both use it, so a column is read the same way everywhere.
#pragma once

#include <sqlite3.h>

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "sillage/value.h"

namespace sillage::sqlite_internal {

using Bind = std::variant<std::nullptr_t, std::int64_t, double, std::string>;

// One prepared statement, bound, run or read row by row.
class Stmt {
public:
    Stmt(sqlite3* db, const std::string& sql, const std::vector<Bind>& binds = {}) : db_(db) {
        rc_ = sqlite3_prepare_v2(db, sql.c_str(), -1, &st_, nullptr);
        for (std::size_t i = 0; rc_ == SQLITE_OK && i < binds.size(); ++i) {
            const int n = static_cast<int>(i) + 1;
            const Bind& b = binds[i];
            if (std::holds_alternative<std::nullptr_t>(b)) rc_ = sqlite3_bind_null(st_, n);
            else if (std::holds_alternative<std::int64_t>(b)) rc_ = sqlite3_bind_int64(st_, n, std::get<std::int64_t>(b));
            else if (std::holds_alternative<double>(b)) rc_ = sqlite3_bind_double(st_, n, std::get<double>(b));
            else rc_ = sqlite3_bind_text(st_, n, std::get<std::string>(b).c_str(), -1, SQLITE_TRANSIENT);
        }
    }
    ~Stmt() { sqlite3_finalize(st_); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;

    bool ok() const { return rc_ == SQLITE_OK; }
    bool next() { return ok() && sqlite3_step(st_) == SQLITE_ROW; }
    // Runs it to the end; false with the engine's message when it fails.
    bool run(std::string* error) {
        if (!ok()) { *error = sqlite3_errmsg(db_); return false; }
        const int rc = sqlite3_step(st_);
        if (rc != SQLITE_DONE && rc != SQLITE_ROW) { *error = sqlite3_errmsg(db_); return false; }
        return true;
    }

    bool isNull(int i) const { return sqlite3_column_type(st_, i) == SQLITE_NULL; }
    std::string text(int i) const {
        const unsigned char* t = sqlite3_column_text(st_, i);
        return t ? std::string(reinterpret_cast<const char*>(t), static_cast<std::size_t>(sqlite3_column_bytes(st_, i))) : std::string();
    }
    std::int64_t integer(int i) const { return sqlite3_column_int64(st_, i); }
    double real(int i) const { return sqlite3_column_double(st_, i); }

    // Typed values: NULL is Absent, never a zero.
    Value<std::string> str(int i) const { return isNull(i) ? Value<std::string>::absent() : Value<std::string>::known(text(i)); }
    Value<double> dbl(int i) const { return isNull(i) ? Value<double>::absent() : Value<double>::known(real(i)); }
    Value<std::int32_t> i32(int i) const { return isNull(i) ? Value<std::int32_t>::absent() : Value<std::int32_t>::known(static_cast<std::int32_t>(integer(i))); }
    Value<bool> flag(int i) const { return isNull(i) ? Value<bool>::absent() : Value<bool>::known(integer(i) != 0); }

private:
    sqlite3* db_;
    sqlite3_stmt* st_ = nullptr;
    int rc_ = SQLITE_ERROR;
};

}  // namespace sillage::sqlite_internal

// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "basecommon.h"

#include <sqlite3.h>

#include "sillage/baselibrary.h"
#include "sillage/scanner.h"
#include "sillage/text.h"
#include "statement.h"

namespace sillage {

std::string mappedFolder(const std::string& folder, const std::vector<std::pair<std::string, std::string>>& rootMap) {
    const std::string path = normalizedPath(folder);
    const std::string lower = text::lowerAscii(path);
    for (const auto& m : rootMap) {
        std::string from = text::lowerAscii(normalizedPath(m.first));
        while (!from.empty() && from.back() == '/') from.pop_back();
        if (from.empty() || lower.compare(0, from.size(), from) != 0) continue;
        if (lower.size() > from.size() && lower[from.size()] != '/') continue;  // "/Photos" is not the start of "/PhotosOld"
        return normalizedPath(m.second + path.substr(from.size()));
    }
    return path;
}

std::string sourceDigest(const ProviderRead& r) {
    if (r.source.empty()) return std::string();
    std::string out = "r" + (r.rating ? std::to_string(*r.rating) : "-");
    out += r.rejected ? (*r.rejected ? "x" : "o") : "?";
    out += r.picked ? (*r.picked ? "p" : "n") : "?";
    out += "l" + std::to_string(r.labels);
    if (r.latitude && r.longitude) out += "g" + std::to_string(*r.latitude) + "," + std::to_string(*r.longitude);
    // What digiKam never gives is added only when present, so the digest of a digiKam read stays what it was.
    if (r.version > 0) out += "v" + std::to_string(r.version);
    if (r.edited) out += *r.edited ? "E" : "e";
    if (r.developed) out += *r.developed ? "D" : "d";
    if (r.crop) out += "c" + std::to_string(r.crop->w) + "x" + std::to_string(r.crop->h);
    out += "k" + text::join(r.keywords, '\n');
    return out;
}

namespace sqlite_internal {

std::unique_ptr<Database> openForeignBase(const std::string& path, const std::string& probe, const std::string& kind,
                                          const std::string& program, std::string* error) {
    auto db = Database::open(path, Database::Mode::ReadOnly, error);
    if (!db) return nullptr;
    std::string why;
    // The transaction takes its lock at the first read, the probe, and keeps it until the base is closed.
    db->exec("BEGIN", &why);
    Stmt s(db->handle(), probe);
    bool readable = s.ok();
    if (readable) {
        const bool row = s.next();
        readable = row || sqlite3_errcode(db->handle()) == SQLITE_DONE;
    }
    if (!readable) {
        const int code = sqlite3_errcode(db->handle()) & 0xff;
        if (error)
            *error = (code == SQLITE_BUSY || code == SQLITE_LOCKED)
                         ? "the " + kind + " is in use: close " + program + " and try again (" + path + ")"
                         : "not a " + kind + ": " + path;
        return nullptr;
    }
    return db;
}

std::string pathKey(const std::string& path) { return text::lowerAscii(normalizedPath(path)); }

void warnMissingFolders(const std::string& program, const std::vector<std::string>& missing, std::vector<std::string>* warnings) {
    if (missing.empty() || !warnings) return;
    std::string w = program + " folder not found on this machine: " + missing.front();
    if (missing.size() > 1) w += " (and " + std::to_string(missing.size() - 1) + " more)";
    warnings->push_back(w);
}

}  // namespace sqlite_internal
}  // namespace sillage

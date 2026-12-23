// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/darktablelib.h"

#include <algorithm>
#include <filesystem>
#include <set>

#include "basecommon.h"
#include "sillage/text.h"
#include "statement.h"

namespace sillage {

namespace fs = std::filesystem;
using sqlite_internal::Stmt;

std::unique_ptr<DarktableLibrary> DarktableLibrary::open(const BaseOptions& options, std::string* error, std::vector<std::string>* warnings) {
    auto db = sqlite_internal::openForeignBase(options.dbPath, "SELECT 1 FROM images, film_rolls LIMIT 1", "darktable library",
                                               "darktable", error);
    if (!db) return nullptr;
    sqlite3* h = db->handle();

    // The film rolls: one per folder, with its full path.
    std::unordered_map<std::int64_t, std::string> folders;
    std::vector<std::string> missing;
    {
        Stmt s(h, "SELECT id, folder FROM film_rolls");
        while (s.next()) {
            const std::string folder = mappedFolder(s.text(1), options.rootMap);
            std::error_code ec;
            if (!fs::is_directory(fs::u8path(folder), ec)) missing.push_back(s.text(1));
            folders[s.integer(0)] = folder;
        }
    }
    sqlite_internal::warnMissingFolders("darktable", missing, warnings);

    // The tags: their names are in data.db, next to the library; the link with the images is in the library.
    std::unordered_map<std::int64_t, std::string> tagNames;
    bool keywordsKnown = false;
    {
        const std::string data = (fs::u8path(options.dbPath).parent_path() / "data.db").u8string();
        std::error_code ec;
        if (fs::is_regular_file(fs::u8path(data), ec)) {
            auto tags = sqlite_internal::openForeignBase(data, "SELECT 1 FROM tags LIMIT 1", "darktable data base", "darktable", error);
            if (!tags) return nullptr;
            Stmt s(tags->handle(), "SELECT id, name FROM tags");
            while (s.next()) tagNames[s.integer(0)] = s.text(1);
            keywordsKnown = true;
        } else if (warnings) {
            warnings->push_back("darktable: data.db not found next to library.db, keywords are not read");
        }
    }
    std::unordered_map<std::int64_t, std::set<std::string>> keywords;
    if (keywordsKnown) {
        Stmt s(h, "SELECT imgid, tagid FROM tagged_images");
        while (s.next()) {
            const auto t = tagNames.find(s.integer(1));
            if (t == tagNames.end()) continue;
            const std::string k = normalizeKeyword(t->second, '|');
            // "darktable|format|jpg" and the like are the program's bookkeeping, not the person's keywords.
            if (!k.empty() && k != "darktable" && !text::startsWith(k, "darktable | ")) keywords[s.integer(0)].insert(k);
        }
    }

    std::unordered_map<std::int64_t, int> labels;
    {
        Stmt s(h, "SELECT imgid, color FROM color_labels");
        while (s.next()) {
            const std::int64_t color = s.integer(1);  // 0 red, 1 yellow, 2 green, 3 blue, 4 purple: the engine's order
            if (color >= 0 && color <= 4) labels[s.integer(0)] |= 1 << color;
        }
    }

    // The development history, shaped as in a sidecar so that the crop is decoded by the same code.
    std::unordered_map<std::int64_t, XmpDocument> histories;
    {
        Stmt s(h, "SELECT imgid, num, operation, enabled, CASE WHEN operation = 'crop' THEN hex(op_params) ELSE '' END FROM history");
        while (s.next()) {
            XmpDocument::HistoryStep step;
            step.num = static_cast<int>(s.integer(1));
            step.operation = s.text(2);
            step.enabled = s.integer(3) != 0;
            step.params = s.text(4);
            histories[s.integer(0)].history.push_back(std::move(step));
        }
    }

    // "Edited", as darktable itself tells it: the current history differs from the one it gives every new photo.
    std::unordered_map<std::int64_t, bool> edited;
    {
        Stmt s(h,
               "SELECT imgid, current_hash IS NOT basic_hash AND current_hash IS NOT auto_hash FROM history_hash "
               "WHERE current_hash IS NOT NULL");
        while (s.next()) edited[s.integer(0)] = s.integer(1) != 0;
    }

    auto lib = std::unique_ptr<DarktableLibrary>(new DarktableLibrary);
    Stmt s(h, "SELECT id, film_id, filename, flags, version, latitude, longitude, history_end FROM images");
    if (!s.ok()) {
        if (error) *error = "unexpected darktable schema: cannot read the images";
        return nullptr;
    }
    while (s.next()) {
        const auto folder = folders.find(s.integer(1));
        if (folder == folders.end()) continue;
        const std::int64_t id = s.integer(0);
        ProviderRead r;
        r.source = "darktable-db";
        r.version = static_cast<int>(s.integer(4));
        // `flags`: the stars in the three low bits, 8 for a rejected photo (old libraries wrote 6 stars for it).
        const std::int64_t flags = s.integer(3);
        const int stars = static_cast<int>(flags & 7);
        if (stars >= 1 && stars <= 5) r.rating = stars;
        r.rejected = (flags & 8) != 0 || stars == 6;
        r.hasLabels = true;
        const auto label = labels.find(id);
        if (label != labels.end()) r.labels = label->second;
        r.hasKeywords = keywordsKnown;
        const auto tags = keywords.find(id);
        if (tags != keywords.end()) r.keywords.assign(tags->second.begin(), tags->second.end());
        if (!s.isNull(5) && !s.isNull(6)) {
            r.latitude = s.real(5);
            r.longitude = s.real(6);
        }
        const auto e = edited.find(id);
        if (e != edited.end()) r.edited = e->second;
        const auto history = histories.find(id);
        // Developed: a raw darktable has opened in its darkroom. Opening it applies the automatic presets (the flag 512, set
        // on every image opened, verified on a real library) and writes a history; a raw never opened has neither, and a
        // photo that is not a raw has no demosaicing to speak of. Both are told "no", never left unknown.
        r.developed = (flags & 64) != 0 && ((flags & 512) != 0 || history != histories.end());
        if (history != histories.end()) {
            if (!s.isNull(7)) history->second.props["darktable:history_end"] = {std::to_string(s.integer(7))};
            r.crop = darktableCrop(history->second);
        }
        lib->reads_[sqlite_internal::pathKey(folder->second + "/" + s.text(2))].push_back(std::move(r));
    }
    for (auto& entry : lib->reads_)
        std::sort(entry.second.begin(), entry.second.end(),
                  [](const ProviderRead& a, const ProviderRead& b) { return a.version < b.version; });
    return lib;
}

std::vector<ProviderRead> DarktableLibrary::read(const std::string& path) const {
    const auto it = reads_.find(sqlite_internal::pathKey(path));
    return it == reads_.end() ? std::vector<ProviderRead>() : it->second;
}

}  // namespace sillage

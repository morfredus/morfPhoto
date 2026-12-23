// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <regex>
#include <set>
#include <unordered_map>
#include <vector>

#include "sillage/database.h"
#include "sillage/datetime.h"
#include "sillage/exiftool.h"
#include "sillage/text.h"
#include "sillage/sidecars.h"
#include "statement.h"

namespace sillage {

namespace {

// Lowercasing for the fingerprint
// morfPhoto lowercases the file name with Unicode rules before hashing it; names are mostly ASCII, but
// an accented capital must give the same fingerprint on both sides. These are the simple mappings of the
// alphabets a photo library meets (Latin, Greek, Cyrillic); anything else is left as it is.
char32_t lowerOf(char32_t c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c < 0x80) return c;
    if ((c >= 0xC0 && c <= 0xDE && c != 0xD7)) return c + 32;
    if ((c >= 0x100 && c <= 0x137 && c != 0x130) || (c >= 0x14A && c <= 0x177)) return (c % 2 == 0) ? c + 1 : c;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return (c % 2 == 1) ? c + 1 : c;
    if (c == 0x178) return 0xFF;
    if ((c >= 0x391 && c <= 0x3A1) || (c >= 0x3A3 && c <= 0x3A9)) return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    return c;
}

std::string lowerUtf8(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char b = static_cast<unsigned char>(s[i]);
        const int len = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 1;
        if (b < 0x80) {  // ASCII
            out += static_cast<char>(lowerOf(b));
            ++i;
            continue;
        }
        if (len == 1 || i + static_cast<std::size_t>(len) > s.size()) {  // not valid UTF-8: kept as it is
            out += s[i++];
            continue;
        }
        char32_t c = b & (0xFF >> (len + 1));
        for (int k = 1; k < len; ++k) c = (c << 6) | (static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]) & 0x3F);
        i += static_cast<std::size_t>(len);
        const char32_t l = lowerOf(c);
        if (l < 0x80) out += static_cast<char>(l);
        else if (l < 0x800) { out += static_cast<char>(0xC0 | (l >> 6)); out += static_cast<char>(0x80 | (l & 0x3F)); }
        else if (l < 0x10000) { out += static_cast<char>(0xE0 | (l >> 12)); out += static_cast<char>(0x80 | ((l >> 6) & 0x3F)); out += static_cast<char>(0x80 | (l & 0x3F)); }
        else { out += static_cast<char>(0xF0 | (l >> 18)); out += static_cast<char>(0x80 | ((l >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((l >> 6) & 0x3F)); out += static_cast<char>(0x80 | (l & 0x3F)); }
    }
    return out;
}

using sqlite_internal::Bind;
using sqlite_internal::Stmt;

// A phone has several cameras ("Pixel 7 Pro back camera 6.81mm f/1.85", "Pixel 7 Pro front camera ...", "Samsung Galaxy S8 Rear Camera"):
// they are one piece of equipment, named after the phone. Any other lens keeps its name.
std::string lensGroupName(const std::string& lens) {
    static const std::regex phone(R"(^\s*(.+?)\s+(?:back|rear|front)\s+camera\b)", std::regex::icase);
    std::smatch m;
    return std::regex_search(lens, m, phone) ? text::trim(m[1].str()) : lens;
}

// A serial number that can tell a lens from another: "0", "00000000" or a few characters are placeholders some bodies write.
bool usableSerial(const std::string& s) {
    return s.size() >= 5 && s.find_first_not_of("0 -") != std::string::npos;
}

}  // namespace

std::uint64_t fingerprintOf(const std::string& filename, std::int64_t size, const std::string& takenAt) {
    const std::string key = lowerUtf8(filename) + '\x1f' + std::to_string(size) + '\x1f' + takenAt;
    std::uint64_t h = 1469598103934665603ULL;  // FNV-1a 64 bits, offset basis
    for (const char c : key) {
        h ^= static_cast<unsigned char>(c);
        h *= 1099511628211ULL;  // FNV prime
    }
    return h;
}

LoadResult loadDataset(const Database& database, LoadOptions options) {
    LoadResult r;
    sqlite3* db = database.handle();
    const int version = database.schemaVersion();
    if (version < 1) {
        // digiKam's own base (digikam4.db) is a valid SQLite file too, and is the one a person is most likely to pick here by mistake:
        // it is a source of the library, read while indexing, not a catalog. Say so rather than "schema version 0".
        Stmt dk(db, "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name IN ('Images', 'Albums', 'AlbumRoots')");
        if (dk.ok() && dk.next() && dk.integer(0) == 3)
            r.error = "this is a digiKam database, not a Sillage catalog. digiKam's base is read as a source while indexing: "
                      "create or open a catalog (File, New catalog), then in the indexing window tick \"Also read the library of digiKam\" "
                      "and choose this file there.";
        else if (Stmt other(db, "SELECT name FROM sqlite_master WHERE type = 'table' AND name IN ('film_rolls', 'Adobe_images')");
                 other.ok() && other.next()) {
            const std::string program = other.text(0) == "film_rolls" ? "darktable" : "Lightroom Classic";
            r.error = "this is a " + program + " library, not a Sillage catalog. It is read as a source while indexing: create or open "
                      "a catalog (File, New catalog), then in the indexing window tick \"Also read the library of " + program +
                      "\" and choose this file there.";
        } else
            r.error = "this file is not a Sillage catalog (it holds no catalog, schema version 0)";
        return r;
    }
    // The library tables exist from version 7 and the "picked" column from 8. Older: left out, said so.
    bool library = options.library;
    if (library && version < 8) {
        library = false;
        r.warnings.push_back("schema version " + std::to_string(version) + " is older than 8: library columns not loaded");
    }

    // Keywords of each photo's main version (the lowest), grouped by file.
    std::unordered_map<std::int64_t, std::vector<std::string>> keywords;
    if (library) {
        Stmt kq(db,
            "SELECT v.file_id, k.keyword FROM library_keywords k JOIN library_versions v ON v.id = k.version_id "
            "WHERE v.version = (SELECT MIN(version) FROM library_versions WHERE file_id = v.file_id) "
            "ORDER BY k.keyword");
        if (!kq.ok()) {
            r.error = std::string("library keywords: ") + sqlite3_errmsg(db);
            return r;
        }
        while (kq.next()) keywords[kq.integer(0)].push_back(kq.text(1));
    }

    // The provider of each sidecar of each photo (empty when it could not be read): "developed" is told from them.
    std::unordered_map<std::int64_t, std::vector<std::string>> sidecarSources;
    if (library) {
        Stmt sq(db, "SELECT file_id, CASE WHEN readable != 0 THEN COALESCE(source, '') ELSE '' END FROM library_sidecars");
        if (!sq.ok()) {
            r.error = std::string("library sidecars: ") + sqlite3_errmsg(db);
            return r;
        }
        while (sq.next()) sidecarSources[sq.integer(0)].push_back(sq.text(1));
    }

    // Who edited and who developed each shot, as the merge wrote it in the sources of its versions. A catalog written before these
    // were kept has only the program that decided "edited": it stands for the list.
    struct Marks {
        std::vector<std::string> edited, developed;
        std::optional<bool> developedIs;  // what the order of trust decided, when a base spoke
    };
    std::unordered_map<std::int64_t, Marks> marks;
    if (library) {
        const auto add = [](std::vector<std::string>& list, const std::string& name) {
            if (!name.empty() && std::find(list.begin(), list.end(), name) == list.end()) list.push_back(name);
        };
        const auto addAll = [&add](std::vector<std::string>& list, const std::string& names) {
            for (const std::string& n : text::split(names, ',')) add(list, n);
        };
        Stmt mq(db, "SELECT file_id, edited, sources FROM library_versions ORDER BY file_id, version");
        while (mq.ok() && mq.next()) {
            const nlohmann::json sources = nlohmann::json::parse(mq.text(2), nullptr, false);
            if (!sources.is_object()) continue;
            const auto get = [&sources](const char* key) {
                const auto it = sources.find(key);
                return it != sources.end() && it->is_string() ? it->get<std::string>() : std::string();
            };
            Marks& m = marks[mq.integer(0)];
            if (sources.contains("edited_in")) addAll(m.edited, get("edited_in"));
            else if (!mq.isNull(1) && mq.integer(1) != 0) add(m.edited, programOf(get("edited")));
            addAll(m.developed, get("developed_in"));
            const std::string is = get("developed_is");
            if (is == "yes") m.developedIs = true;
            else if (is == "no" && !m.developedIs) m.developedIs = false;
        }
    }

    // What the files of each shot are: a RAW with a JPEG of the same name in the same folder is one shot made of two
    // files. The RAW is "raw+jpeg" and its JPEG twin "jpeg_of_pair" (the profile counts a shot once); a file with no
    // twin is "raw" or "jpeg". Other formats say nothing.
    std::unordered_map<std::int64_t, std::string> fileKinds;
    std::unordered_map<std::int64_t, std::int64_t> jpegTwinOf;  // a RAW of a pair -> the id of its JPEG
    {
        struct Item {
            std::int64_t id;
            std::string type;
        };
        std::unordered_map<std::string, std::vector<Item>> byStem;  // directory + lowercase name without extension
        Stmt fq(db, "SELECT id, directory, filename, extension, file_type FROM files WHERE state = 'present'");
        if (!fq.ok()) {
            r.error = std::string("file kinds: ") + sqlite3_errmsg(db);
            return r;
        }
        while (fq.next()) {
            std::string name = fq.text(2);
            const std::size_t ext = fq.text(3).size();
            if (ext > 0 && ext < name.size()) name.resize(name.size() - ext);
            for (char& ch : name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            byStem[fq.text(1) + '\n' + name].push_back({fq.integer(0), fq.text(4)});
        }
        for (const auto& entry : byStem) {
            bool hasRaw = false, hasJpeg = false;
            for (const Item& it : entry.second) {
                hasRaw = hasRaw || it.type == "raw";
                hasJpeg = hasJpeg || it.type == "jpeg";
            }
            std::int64_t twin = 0;
            for (const Item& it : entry.second)
                if (it.type == "jpeg") { twin = it.id; break; }
            for (const Item& it : entry.second) {
                if (it.type == "raw" && twin != 0) jpegTwinOf[it.id] = twin;
                if (it.type == "raw") fileKinds[it.id] = hasJpeg ? "raw+jpeg" : "raw";
                else if (it.type == "jpeg") fileKinds[it.id] = hasRaw ? "jpeg_of_pair" : "jpeg";
            }
        }
    }

    // Files digiKam saved from another file of the library. Its image editor never changes a file: it saves a new one ("name_v1.JPG") and
    // writes what it did in its XMP (read level 7). The shot is the original's and is counted once, so the saved file is "derived" (left
    // out of the profile, like the JPEG twin of a RAW) and the crop its history tells is the original's. The share is that of the last crop
    // over the frame of the original (its raw tags): with the original absent from the library, or a crop that does not fit its frame, the
    // share stays unknown, never guessed. Versions are taken in the order of their names: the latest crop wins, a version with none changes nothing.
    std::unordered_map<std::int64_t, double> digikamShare;  // an original -> the share of the frame its saved versions keep
    if (library) {
        struct Saved {
            std::int64_t id;
            std::string directory;
            DigiKamHistory history;
        };
        std::vector<Saved> saved;
        Stmt dq(db, "SELECT id, directory, raw_exif FROM files WHERE state = 'present' AND json_valid(raw_exif) "
                    "AND json_extract(raw_exif, '$.DigiKamOriginal') IS NOT NULL ORDER BY directory, filename");
        while (dq.ok() && dq.next())
            if (std::optional<DigiKamHistory> h = digikamHistory(dq.text(2))) saved.push_back({dq.integer(0), dq.text(1), std::move(*h)});
        for (const Saved& s : saved) {
            Stmt oq(db, "SELECT id, raw_exif FROM files WHERE state = 'present' AND directory = ? AND filename = ? AND id <> ?",
                    {Bind(s.directory), Bind(s.history.original), Bind(s.id)});
            if (!oq.ok() || !oq.next()) continue;  // the original is not in the library: this file is a photo of its own
            fileKinds[s.id] = "derived";
            if (!s.history.crop || !s.history.size) continue;
            const std::optional<std::pair<double, double>> frame = frameSize(oq.isNull(1) ? std::string() : oq.text(1));
            if (!frame) continue;
            const std::array<double, 4>& c = *s.history.crop;
            if (c[0] + c[2] > frame->first + 1 || c[1] + c[3] > frame->second + 1) continue;  // the crop does not fit the frame
            const double share = s.history.size->first * s.history.size->second / (frame->first * frame->second);
            if (share > 0 && share <= 1) digikamShare[oq.integer(0)] = share;
        }
    }

    // One pass over the present photos, in chronological order. The file name and size only feed the
    // fingerprint: the dataset itself stays anonymous. Context and subject come from the directory's
    // qualification (null when the directory is not qualified).
    std::string sql =
        "SELECT f.taken_at, f.camera_model, f.lens, f.file_type, f.focal_length, "
        "f.focal_length_35mm, f.aperture, f.iso, f.shutter_speed_s, f.folder_id, "
        "f.filename, f.size, c.context, c.subject, f.id";
    if (library)
        sql += ", lf.versions, lf.main_source, pv.rating, pv.rejected, pv.edited, pv.labels, "
               "CASE WHEN pv.sources LIKE '%\"color_labels\"%' THEN 1 ELSE 0 END, "
               "CASE WHEN pv.sources LIKE '%\"keywords\"%' THEN 1 ELSE 0 END, "
               "(SELECT MAX(edited) FROM library_versions WHERE file_id = f.id), "
               "(SELECT MAX(rating) FROM library_versions WHERE file_id = f.id), pv.picked"
        // The crop of the main version (schema 10): shares, or pixels of the processed image (the frame comes from the raw tags of the file).
        + std::string(version >= 10 ? ", pv.crop_w, pv.crop_h, pv.crop_pixels" : ", NULL, NULL, NULL");
    // Position: the file's own EXIF is authoritative, a sidecar's only fills a gap.
    const int gpsBase = library ? 29 : 15;
    if (options.gps)
        sql += version >= 7
            ? ", COALESCE(f.latitude, lf.gps_latitude), COALESCE(f.longitude, lf.gps_longitude), "
              "CASE WHEN f.latitude IS NOT NULL AND f.longitude IS NOT NULL THEN 'file' ELSE lf.gps_source END"
            : ", f.latitude, f.longitude, CASE WHEN f.latitude IS NOT NULL AND f.longitude IS NOT NULL THEN 'file' END";
    // The make of each camera model: a model is of one make, so the make the photos of that model carry (the most frequent one,
    // when files disagree) is given to every photo of the model, including the exports that lost it. Keyed by the model as the
    // engine names it, so "NIKON D700" and "D700" meet.
    std::unordered_map<std::string, std::string> makeOfModel;
    {
        std::unordered_map<std::string, std::map<std::string, std::int64_t>> votes;
        Stmt mq(db, "SELECT camera_model, make, COUNT(*) FROM files WHERE state = 'present' AND camera_model IS NOT NULL "
                    "AND make IS NOT NULL AND TRIM(make) <> '' GROUP BY camera_model, make");
        while (mq.ok() && mq.next()) {
            const std::string brand = text::makeName(mq.text(1));
            if (!brand.empty()) votes[text::cameraName(mq.text(0))][brand] += mq.integer(2);
        }
        for (const auto& model : votes) {
            const auto best = std::max_element(model.second.begin(), model.second.end(),
                                               [](const auto& a, const auto& b) { return a.second < b.second; });
            makeOfModel[model.first] = best->first;
        }
    }
    // One lens written in several ways ("24-70mm" and "24.0-70.0 mm", another case, another spacing) is one lens: the spelling
    // the most photos carry is the one shown. Nothing is changed in the catalog.
    // Two names that share a lens serial number (the lens ID of one program, the model of another) are one lens as well; the serial
    // comes from the tags kept with each photo (read level 2), so a catalog read before has none and only the spellings meet.
    std::unordered_map<std::string, std::string> lensShown;
    {
        struct Row {
            std::string text, serial, id;
            std::int64_t n;
        };
        std::vector<Row> rows;
        Stmt lq(db, "SELECT lens, CASE WHEN json_valid(raw_exif) THEN CAST(json_extract(raw_exif, '$.LensSerialNumber') AS TEXT) END, "
                    "CASE WHEN json_valid(raw_exif) THEN CAST(json_extract(raw_exif, '$.LensID') AS TEXT) END, COUNT(*) "
                    "FROM files WHERE state = 'present' AND lens IS NOT NULL AND TRIM(lens) <> '' GROUP BY 1, 2, 3");
        while (lq.ok() && lq.next())
            rows.push_back({lensGroupName(lq.text(0)), lq.isNull(1) ? std::string() : text::trim(lq.text(1)),
                            lq.isNull(2) ? std::string() : lensGroupName(text::trim(lq.text(2))), lq.integer(3)});
        std::unordered_map<std::string, std::string> parent;  // the lens keys, joined by a shared serial
        const auto root = [&parent](std::string k) {
            while (parent.count(k) && parent[k] != k) k = parent[k];
            return k;
        };
        std::unordered_map<std::string, std::string> bySerial;  // serial -> a lens key that carries it
        for (const Row& row : rows) {
            const std::string key = text::lensKey(row.text);
            parent.emplace(key, key);
            // The lens ID ExifTool works out (the name of the lens in its own list) and the model the body writes are two names of one
            // lens when they are written differently: Nikon bodies write the third-party lenses so. Dashes are no name.
            if (!row.id.empty() && text::trim(row.text).find_first_not_of('-') != std::string::npos) {
                const std::string idKey = text::lensKey(row.id);
                parent.emplace(idKey, idKey);
                if (root(idKey) != root(key)) parent[root(key)] = root(idKey);
            }
            if (!usableSerial(row.serial)) continue;
            const auto seen = bySerial.emplace(row.serial, key);
            if (!seen.second) parent[root(key)] = root(seen.first->second);
        }
        std::unordered_map<std::string, std::map<std::string, std::int64_t>> spellings;  // joined lens -> spelling -> photos
        for (const Row& row : rows) spellings[root(text::lensKey(row.text))][row.text] += row.n;
        // The name shown: one that ExifTool also gives as the lens ID of a photo (its own full name for the lens) when there is one,
        // else the spelling most photos carry. A Nikon JPEG says "35.0 mm f/1.8" where the RAW gives "AF-S DX Nikkor 35mm f/1.8G".
        std::unordered_map<std::string, std::set<std::string>> idKeys;
        for (const Row& row : rows)
            if (!row.id.empty()) idKeys[root(text::lensKey(row.text))].insert(text::lensKey(row.id));
        std::unordered_map<std::string, std::string> shownOf;
        for (const auto& group : spellings) {
            const auto& ids = idKeys[group.first];
            const auto better = [&ids](const auto& a, const auto& b) {  // is b preferred to a?
                const bool aId = ids.count(text::lensKey(a.first)) != 0, bId = ids.count(text::lensKey(b.first)) != 0;
                if (aId != bId) return bId;
                return a.second < b.second || (a.second == b.second && a.first > b.first);
            };
            const auto best = std::max_element(group.second.begin(), group.second.end(), better);
            shownOf[group.first] = text::trim(best->first);
        }
        for (const auto& entry : parent) lensShown[entry.first] = shownOf[root(entry.first)];
    }
    // The raw tags ExifTool returned come last: the habits fields (exposure mode, picture style, compensation) are read from them.
    const int rawIdx = gpsBase + (options.gps ? 3 : 0);
    sql += ", f.raw_exif";
    const int makeIdx = rawIdx + 1;
    sql += ", f.make";
    const int okIdx = makeIdx + 1;
    sql += ", f.exif_ok";
    sql += " FROM files f LEFT JOIN folder_contexts c ON c.directory = f.directory";
    if ((library || options.gps) && version >= 7) sql += " LEFT JOIN library_files lf ON lf.file_id = f.id";
    if (library)
        sql += " LEFT JOIN library_versions pv ON pv.file_id = f.id AND pv.version = "
               "(SELECT MIN(version) FROM library_versions WHERE file_id = f.id)";
    // Present, and not in a folder left out of the analyses.
    sql += " WHERE state = 'present' AND folder_id NOT IN (SELECT id FROM folders WHERE analytics_excluded = 1)"
           " ORDER BY f.taken_at IS NULL, f.taken_at, f.id";

    Stmt q(db, sql);
    if (!q.ok()) {
        r.error = std::string("photos: ") + sqlite3_errmsg(db);
        return r;
    }
    // The share of the frame a crop keeps: shares as they are, pixels over the frame the raw tags of the file tell (none: unknown).
    const auto cropShareOf = [](double w, double h, bool pixels, const std::string& rawJson) -> std::optional<double> {
        CropKept crop;
        crop.w = w;
        crop.h = h;
        crop.pixels = pixels;
        const std::optional<std::pair<double, double>> frame = frameSize(rawJson);
        return cropShare(crop, frame ? std::optional<double>(frame->first) : std::nullopt, frame ? std::optional<double>(frame->second) : std::nullopt);
    };
    std::unordered_map<std::int64_t, std::string> pathOf;
    Stmt pq(db, "SELECT id, path FROM files WHERE state = 'present'");
    if (pq.ok())
        while (pq.next()) pathOf.emplace(pq.integer(0), pq.text(1));
    DatasetBuilder builder;
    while (q.next()) {
        Photo p;
        if (q.isNull(0)) {
            p.takenAt = Value<std::int64_t>::absent();
        } else {
            const std::optional<std::int64_t> t = parseLocalDateTime(q.text(0));
            p.takenAt = t ? Value<std::int64_t>::known(*t) : Value<std::int64_t>::unusable();
        }
        p.camera = q.isNull(1) ? q.str(1) : Value<std::string>::known(text::cameraName(q.text(1)));  // "NIKON D700" and "D700" are one camera
        if (!q.isNull(1)) {
            const auto brand = makeOfModel.find(text::cameraName(q.text(1)));
            if (brand != makeOfModel.end()) p.make = Value<std::string>::known(brand->second);
        } else if (!q.isNull(makeIdx) && !text::makeName(q.text(makeIdx)).empty()) {
            p.make = Value<std::string>::known(text::makeName(q.text(makeIdx)));  // a make with no model: the make alone
        }
        p.lens = q.str(2);
        // "----" is what Sony bodies write when no lens talks to them (an adapted or manual lens): no lens is stated, which is not a
        // lens named "----".
        if (!q.isNull(2) && text::trim(q.text(2)).find_first_not_of('-') == std::string::npos) p.lens = Value<std::string>::absent();
        else if (!q.isNull(2)) {
            const auto shown = lensShown.find(text::lensKey(lensGroupName(q.text(2))));
            if (shown != lensShown.end()) p.lens = Value<std::string>::known(shown->second);
        }
        p.fileType = q.str(3);
        p.focalLength = q.dbl(4);
        p.focalLength35 = q.dbl(5);
        p.aperture = q.dbl(6);
        p.iso = q.dbl(7);
        p.shutterSpeedS = q.dbl(8);
        p.folderId = q.i32(9);
        p.fingerprint = Value<std::uint64_t>::known(fingerprintOf(q.text(10), q.integer(11), q.text(0)));
        p.unreadable = Value<bool>::known(q.integer(okIdx) == 0);
        applyShootingExtras(p, q.isNull(rawIdx) ? std::string() : q.text(rawIdx));
        const auto kind = fileKinds.find(q.integer(14));
        if (kind != fileKinds.end()) p.fileKind = Value<std::string>::known(kind->second);
        p.context = q.str(12);
        p.subject = q.str(13);
        if (library) {
            const bool known = !q.isNull(15);  // a library_files row exists
            p.versions = known ? Value<std::int32_t>::known(static_cast<std::int32_t>(q.integer(15))) : Value<std::int32_t>::absent();
            p.source = q.str(16);
            p.rating = q.i32(17);
            p.rejected = q.flag(18);
            p.edited = q.flag(19);
            p.editedAny = q.flag(23);
            p.ratingMax = q.i32(24);
            p.picked = q.flag(25);
            if (!q.isNull(26) && !q.isNull(27)) {
                // A share, or pixels: the frame of the image is told by the raw tags the photo was read with (read level 6).
                const std::optional<double> share = cropShareOf(q.real(26), q.real(27), !q.isNull(28) && q.integer(28) != 0,
                                                                q.isNull(rawIdx) ? std::string() : q.text(rawIdx));
                if (share) p.cropShare = Value<double>::known(*share);
            }
            // A RAW whose own sidecars say nothing about the crop takes the one of its JPEG twin (the profile counts the pair once, on the RAW,
            // and the two files frame the same shot).
            if (!p.cropShare.isKnown()) {
                const auto twin = jpegTwinOf.find(q.integer(14));
                if (version >= 10 && twin != jpegTwinOf.end()) {
                    Stmt tq(db, "SELECT v.crop_w, v.crop_h, v.crop_pixels, f.raw_exif FROM files f JOIN library_versions v ON v.file_id = f.id "
                                "WHERE f.id = " + std::to_string(twin->second) + " AND v.crop_w IS NOT NULL AND v.crop_h IS NOT NULL "
                                "ORDER BY v.version LIMIT 1");
                    if (tq.ok() && tq.next()) {
                        const std::optional<double> share = cropShareOf(tq.real(0), tq.real(1), !tq.isNull(2) && tq.integer(2) != 0,
                                                                        tq.isNull(3) ? std::string() : tq.text(3));
                        if (share) p.cropShare = Value<double>::known(*share);
                    }
                }
            }
            // A crop made in digiKam's image editor and saved in another file: the original's (or, for a RAW, its JPEG twin's) when no sidecar
            // tells a real crop (a sidecar that says "no crop" does not hide it).
            if (!digikamShare.empty() && (!p.cropShare.isKnown() || p.cropShare.value >= 0.9999)) {
                auto saved = digikamShare.find(q.integer(14));
                if (saved == digikamShare.end()) {
                    const auto twin = jpegTwinOf.find(q.integer(14));
                    if (twin != jpegTwinOf.end()) saved = digikamShare.find(twin->second);
                }
                if (saved != digikamShare.end()) p.cropShare = Value<double>::known(saved->second);
            }
            if (known) {  // no library_files row: the sidecars were never read, nothing to say
                const auto sc = sidecarSources.find(q.integer(14));
                const std::optional<bool> dev = developedState(sc == sidecarSources.end() ? std::vector<std::string>() : sc->second);
                if (dev) p.developed = Value<bool>::known(*dev);
                // Who developed and who edited it. A doubt is a "none": only what a program says with certainty is named.
                std::vector<std::string> developedIn, editedIn;
                const auto mk = marks.find(q.integer(14));
                if (mk != marks.end()) {
                    developedIn = mk->second.developed;
                    editedIn = mk->second.edited;
                    // A base that decided "developed" (by the order of trust) decides the figure, unless a developing program's sidecar proves it.
                    if (mk->second.developedIs && !(dev && *dev)) p.developed = Value<bool>::known(*mk->second.developedIs);
                }
                if (sc != sidecarSources.end())
                    for (const std::string& s : sc->second)
                        if ((s == "dxo" || s == "art") && std::find(developedIn.begin(), developedIn.end(), s) == developedIn.end())
                            developedIn.push_back(s);
                if (developedIn.empty()) developedIn.push_back("none");
                if (editedIn.empty()) editedIn.push_back("none");
                p.developedIn = Value<std::vector<std::string>>::known(std::move(developedIn));
                p.editedIn = Value<std::vector<std::string>>::known(std::move(editedIn));
            }
            // Labels and keywords are known only when the main version's provider carries them: an empty
            // list is a known "none", not an unknown.
            if (q.integer(21) != 0) p.colorLabels = Value<std::vector<std::string>>::known(labelNames(static_cast<int>(q.integer(20))));
            if (q.integer(22) != 0) {
                const auto it = keywords.find(q.integer(14));
                p.keywords = Value<std::vector<std::string>>::known(it == keywords.end() ? std::vector<std::string>() : it->second);
            }
        }
        if (options.gps) {
            p.latitude = q.dbl(gpsBase);
            p.longitude = q.dbl(gpsBase + 1);
            p.gpsSource = q.str(gpsBase + 2);
        }
        builder.add(p);
        r.paths.push_back(std::move(pathOf[q.integer(14)]));
    }

    // Labels of the folders: the label when there is one, else the path.
    Stmt fq(db, "SELECT id, COALESCE(label, path) FROM folders");
    if (fq.ok())
        while (fq.next()) builder.setFolderLabel(static_cast<std::int32_t>(fq.integer(0)), fq.text(1));
    r.dataset = builder.build();
    return r;
}

}  // namespace sillage

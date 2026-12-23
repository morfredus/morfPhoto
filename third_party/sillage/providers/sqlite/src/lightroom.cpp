// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/lightroom.h"

#include <sqlite3.h>

#include <cctype>
#include <cmath>
#include <filesystem>
#include <set>

#include "basecommon.h"
#include "sillage/text.h"
#include "statement.h"

namespace sillage {

namespace fs = std::filesystem;
using sqlite_internal::Stmt;

namespace {

// Lightroom stores the NAME of the label, in the language of the label set in use: the default sets of the most
// common languages are known here. Another name (a custom set) has no color to give: -1.
int labelBit(const std::string& name) {
    const std::string n = text::lowerAscii(text::trim(name));
    if (n.empty()) return 0;
    if (n == "red" || n == "rouge" || n == "rot" || n == "rojo" || n == "rosso") return LabelRed;
    if (n == "yellow" || n == "jaune" || n == "gelb" || n == "amarillo" || n == "giallo") return LabelYellow;
    if (n == "green" || n == "vert" || n == "gr\xc3\xbcn" || n == "verde") return LabelGreen;
    if (n == "blue" || n == "bleu" || n == "blau" || n == "azul" || n == "blu") return LabelBlue;
    if (n == "purple" || n == "violet" || n == "lila" || n == "morado" || n == "viola") return LabelPurple;
    return -1;
}

// The number written after `key = ` in the develop settings, which Lightroom keeps as a Lua table.
std::optional<double> setting(const std::string& settings, const std::string& key) {
    for (std::size_t at = settings.find(key); at != std::string::npos; at = settings.find(key, at + 1)) {
        if (at > 0 && std::isalnum(static_cast<unsigned char>(settings[at - 1]))) continue;  // the end of a longer name
        std::size_t p = at + key.size();
        while (p < settings.size() && settings[p] == ' ') ++p;
        if (p >= settings.size() || settings[p] != '=') continue;
        ++p;
        const std::size_t end = settings.find_first_of(",}\n\r", p);
        return text::toDouble(text::trim(settings.substr(p, end == std::string::npos ? std::string::npos : end - p)));
    }
    return std::nullopt;
}

// The four edges of the crop, as shares of the frame (the same values as the `crs:Crop...` of an XMP). A straightened
// crop (`CropAngle`) is left unknown: its edges do not give its size, and the way to compute it was not checked.
std::optional<CropKept> developCrop(const std::string& settings) {
    const auto left = setting(settings, "CropLeft"), top = setting(settings, "CropTop");
    const auto right = setting(settings, "CropRight"), bottom = setting(settings, "CropBottom");
    if (!left || !top || !right || !bottom) return std::nullopt;
    const auto angle = setting(settings, "CropAngle");
    if (angle && std::fabs(*angle) > 1e-6) return std::nullopt;
    return cropFromEdges(*left, *top, *right, *bottom);
}

}  // namespace

std::unique_ptr<LightroomLibrary> LightroomLibrary::open(const BaseOptions& options, std::string* error, std::vector<std::string>* warnings) {
    auto db = sqlite_internal::openForeignBase(
        options.dbPath, "SELECT 1 FROM Adobe_images, AgLibraryFile, AgLibraryFolder, AgLibraryRootFolder LIMIT 1",
        "Lightroom catalog", "Lightroom", error);
    if (!db) return nullptr;
    sqlite3* h = db->handle();
    // A table that is not as expected: that information is left out, and said.
    const auto optional = [&](const Stmt& s, const char* what) {
        if (!s.ok() && warnings) warnings->push_back(std::string("Lightroom: ") + what + " not read (" + sqlite3_errmsg(h) + ")");
        return s.ok();
    };

    // Keywords: a tree of names. The root of the tree has no name, so it ends the climb by itself.
    bool keywordsKnown = false;
    std::unordered_map<std::int64_t, std::set<std::string>> keywords;
    {
        struct Keyword { std::int64_t parent = 0; std::string name; };
        std::unordered_map<std::int64_t, Keyword> tree;
        Stmt k(h, "SELECT id_local, parent, name FROM AgLibraryKeyword");
        Stmt ki(h, "SELECT image, tag FROM AgLibraryKeywordImage");
        if (optional(k, "keywords") && optional(ki, "keywords")) {
            keywordsKnown = true;
            while (k.next()) tree[k.integer(0)] = {k.integer(1), k.text(2)};
            while (ki.next()) {
                std::string path;
                std::int64_t id = ki.integer(1);
                for (int guard = 0; id != 0 && guard < 32; ++guard) {  // the guard stops a loop in a damaged tree
                    const auto t = tree.find(id);
                    if (t == tree.end() || t->second.name.empty()) break;
                    path = path.empty() ? t->second.name : t->second.name + "|" + path;
                    id = t->second.parent;
                }
                const std::string keyword = normalizeKeyword(path, '|');
                if (!keyword.empty()) keywords[ki.integer(0)].insert(keyword);
            }
        }
    }

    std::unordered_map<std::int64_t, std::pair<double, double>> positions;
    {
        Stmt s(h, "SELECT image, gpsLatitude, gpsLongitude FROM AgHarvestedExifMetadata WHERE hasGPS = 1");
        if (optional(s, "positions")) {
            while (s.next())
                if (!s.isNull(1) && !s.isNull(2)) positions[s.integer(0)] = {s.real(1), s.real(2)};
        }
    }

    std::unordered_map<std::int64_t, CropKept> crops;
    {
        Stmt s(h, "SELECT image, text FROM Adobe_imageDevelopSettings");
        if (optional(s, "crops")) {
            while (s.next())
                if (const auto crop = developCrop(s.text(1))) crops[s.integer(0)] = *crop;
        }
    }

    auto lib = std::unique_ptr<LightroomLibrary>(new LightroomLibrary);
    // The masters come first (`masterImage` is empty for them), then the virtual copies in the order they were made.
    Stmt s(h,
           "SELECT i.id_local, r.absolutePath, d.pathFromRoot, f.baseName, f.extension, i.rating, i.pick, i.colorLabels, i.masterImage "
           "FROM Adobe_images i JOIN AgLibraryFile f ON f.id_local = i.rootFile "
           "JOIN AgLibraryFolder d ON d.id_local = f.folder JOIN AgLibraryRootFolder r ON r.id_local = d.rootFolder "
           "ORDER BY i.masterImage IS NOT NULL, i.id_local");
    if (!s.ok()) {
        if (error) *error = "unexpected Lightroom schema: cannot read the images (" + std::string(sqlite3_errmsg(h)) + ")";
        return nullptr;
    }
    std::unordered_map<std::string, bool> folderThere;
    std::vector<std::string> missing;
    while (s.next()) {
        const std::string written = s.text(1) + s.text(2);  // both end with a slash
        const std::string folder = mappedFolder(written, options.rootMap);
        auto there = folderThere.find(folder);
        if (there == folderThere.end()) {
            std::error_code ec;
            there = folderThere.emplace(folder, fs::is_directory(fs::u8path(folder), ec)).first;
            if (!there->second) missing.push_back(written);
        }
        const std::int64_t id = s.integer(0);
        const std::string extension = s.text(4);
        const std::string path = folder + "/" + s.text(3) + (extension.empty() ? std::string() : "." + extension);
        std::vector<ProviderRead>& versions = lib->reads_[sqlite_internal::pathKey(path)];

        ProviderRead r;
        r.source = "lightroom";
        r.version = static_cast<int>(versions.size());
        if (!s.isNull(5) && s.real(5) >= 1 && s.real(5) <= 5) r.rating = static_cast<int>(s.real(5));
        // The flag: 1 picked, -1 rejected, 0 none.
        const double pick = s.real(6);
        r.picked = pick > 0;
        r.rejected = pick < 0;
        const int bit = labelBit(s.text(7));
        r.hasLabels = bit >= 0;
        if (bit > 0) r.labels = bit;
        r.hasKeywords = keywordsKnown;
        const auto tags = keywords.find(id);
        if (tags != keywords.end()) r.keywords.assign(tags->second.begin(), tags->second.end());
        const auto position = positions.find(id);
        if (position != positions.end()) {
            r.latitude = position->second.first;
            r.longitude = position->second.second;
        }
        const auto crop = crops.find(id);
        if (crop != crops.end()) r.crop = crop->second;
        versions.push_back(std::move(r));
    }
    sqlite_internal::warnMissingFolders("Lightroom", missing, warnings);
    return lib;
}

std::vector<ProviderRead> LightroomLibrary::read(const std::string& path) const {
    const auto it = reads_.find(sqlite_internal::pathKey(path));
    return it == reads_.end() ? std::vector<ProviderRead>() : it->second;
}

}  // namespace sillage

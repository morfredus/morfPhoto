// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/digikam.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <set>

#include "sillage/database.h"
#include "sillage/scanner.h"
#include "sillage/text.h"
#include "statement.h"

namespace sillage {

namespace fs = std::filesystem;
using sqlite_internal::Stmt;

namespace {

bool isDirectory(const std::string& path) {
    std::error_code ec;
    return fs::is_directory(fs::u8path(path), ec);
}

// One parameter of a collection's identifier (`volumeid:?uuid=...&path=/mnt/x`, `networkshareid:?mountpath=/mnt/share`), decoded.
std::string identifierParam(const std::string& identifier, const std::string& name) {
    const std::size_t q = identifier.find('?');
    if (q == std::string::npos) return std::string();
    std::size_t pos = q + 1;
    while (pos < identifier.size()) {
        std::size_t end = identifier.find('&', pos);
        if (end == std::string::npos) end = identifier.size();
        const std::string pair = identifier.substr(pos, end - pos);
        if (pair.compare(0, name.size() + 1, name + "=") == 0) {
            const std::string raw = pair.substr(name.size() + 1);
            std::string out;
            for (std::size_t i = 0; i < raw.size(); ++i) {
                if (raw[i] == '%' && i + 2 < raw.size() && std::isxdigit(static_cast<unsigned char>(raw[i + 1])) &&
                    std::isxdigit(static_cast<unsigned char>(raw[i + 2]))) {
                    out += static_cast<char>(std::stoi(raw.substr(i + 1, 2), nullptr, 16));
                    i += 2;
                } else {
                    out += raw[i];
                }
            }
            return out;
        }
        pos = end + 1;
    }
    return std::string();
}

// The places where a disk or a share is usually mounted: each subfolder of these is a candidate disk.
std::vector<std::string> defaultVolumeParents() {
    std::vector<std::string> parents;
#ifndef _WIN32
    const char* user = std::getenv("USER");
    parents = {"/mnt", "/media", "/Volumes"};
    if (user && *user) {
        parents.push_back(std::string("/media/") + user);
        parents.push_back(std::string("/run/media/") + user);
    }
#endif
    return parents;
}

// Where a collection of digiKam is on this machine. digiKam stores `specificPath` relative to the disk the collection lives on, so
// `/Users/me/Pictures` means `C:/Users/me/Pictures` on a Windows disk, and `/Photos` means `/media/me/USB/Photos` on a USB stick:
// the disk is found from the collection's identifier when it names its mount point, else by trying the drives or the mounted disks.
std::string placeRoot(const std::string& specificPath, const std::string& identifier, const DigikamOptions& options) {
    for (const auto& m : options.rootMap)
        if (normalizedPath(m.first) == normalizedPath(specificPath)) return normalizedPath(m.second);
    // The identifier may say where the disk is mounted (a network share always does): the most precise answer, so it comes first,
    // before a folder of the same name that happens to exist on the system disk.
    for (const char* name : {"mountpath", "path"}) {
        const std::string mount = identifierParam(identifier, name);
        if (!mount.empty() && isDirectory(mount + specificPath)) return normalizedPath(mount + specificPath);
    }
    if (isDirectory(specificPath)) return normalizedPath(specificPath);
#ifdef _WIN32
    for (char drive = 'C'; drive <= 'Z'; ++drive) {
        const std::string candidate = std::string(1, drive) + ":" + specificPath;
        if (isDirectory(candidate)) return normalizedPath(candidate);
    }
    for (char drive = 'A'; drive <= 'B'; ++drive) {
        const std::string candidate = std::string(1, drive) + ":" + specificPath;
        if (isDirectory(candidate)) return normalizedPath(candidate);
    }
#endif
    const std::vector<std::string> parents = options.volumeParents.empty() ? defaultVolumeParents() : options.volumeParents;
    for (const std::string& parent : parents) {
        std::error_code ec;
        for (fs::directory_iterator it(fs::u8path(parent), ec), end; !ec && it != end; it.increment(ec)) {
            const std::string candidate = it->path().generic_u8string() + specificPath;
            if (isDirectory(candidate)) return normalizedPath(candidate);
        }
    }
    return std::string();
}

std::string key(const std::string& path) { return text::lowerAscii(normalizedPath(path)); }

// digiKam keeps color labels, pick labels and its own bookkeeping as tags marked "internalTag". Names as digiKam writes them.
int labelBit(const std::string& name) {
    if (name == "Color Label Red") return LabelRed;
    if (name == "Color Label Yellow") return LabelYellow;
    if (name == "Color Label Green") return LabelGreen;
    if (name == "Color Label Blue") return LabelBlue;
    if (name == "Color Label Magenta") return LabelPurple;
    return 0;  // orange, gray, black and white have no place in the engine's five colors
}

}  // namespace

std::unique_ptr<DigikamLibrary> DigikamLibrary::open(const DigikamOptions& options, std::string* error, std::vector<std::string>* warnings) {
    auto db = Database::open(options.dbPath, Database::Mode::ReadOnly, error);
    if (!db) return nullptr;
    sqlite3* h = db->handle();
    if (!Stmt(h, "SELECT 1 FROM Images LIMIT 1").ok() || !Stmt(h, "SELECT 1 FROM AlbumRoots LIMIT 1").ok()) {
        if (error) *error = "not a digiKam database (no Images or AlbumRoots table): " + options.dbPath;
        return nullptr;
    }

    // The collections, placed on this machine.
    std::unordered_map<std::int64_t, std::string> roots;
    {
        Stmt s(h, "SELECT id, specificPath, identifier FROM AlbumRoots");
        while (s.next()) {
            const std::string place = placeRoot(s.text(1), s.text(2), options);
            if (place.empty()) {
                if (warnings) warnings->push_back("digiKam collection not found on this machine: " + s.text(1));
            } else {
                roots[s.integer(0)] = place;
            }
        }
    }

    // Tags: the tree of names, and which ones are digiKam's own (labels) or face-recognition leftovers. A named person is a tag like
    // another (digiKam writes it into the XMP as a keyword, "People | Anna"), so it stays a keyword: the sidecar and the base agree.
    struct Tag { std::int64_t parent = 0; std::string name; };
    std::unordered_map<std::int64_t, Tag> tags;
    std::set<std::int64_t> internal, people;
    {
        Stmt s(h, "SELECT id, pid, name FROM Tags");
        while (s.next()) tags[s.integer(0)] = {s.integer(1), s.text(2)};
    }
    {
        Stmt s(h, "SELECT tagid, property FROM TagProperties WHERE property IN ('internalTag','unknownPerson','unconfirmedPerson','ignoredPerson')");
        while (s.next()) (s.text(1) == "internalTag" ? internal : people).insert(s.integer(0));  // `people`: the faces nobody named
    }
    const auto keywordOf = [&](std::int64_t id) {
        std::vector<std::string> parts;
        for (int guard = 0; id != 0 && guard < 32; ++guard) {  // the guard stops a loop in a damaged tree
            const auto t = tags.find(id);
            if (t == tags.end()) break;
            if (people.count(id) || internal.count(id)) return std::string();  // an own tag or an unnamed face above: not a keyword
            parts.push_back(t->second.name);
            id = t->second.parent;
        }
        std::reverse(parts.begin(), parts.end());
        return normalizeKeyword(text::join(parts, '/'), '/');
    };

    // The tags of each image.
    std::unordered_map<std::int64_t, std::vector<std::int64_t>> tagsOf;
    {
        Stmt s(h, "SELECT imageid, tagid FROM ImageTags");
        while (s.next()) tagsOf[s.integer(0)].push_back(s.integer(1));
    }

    auto lib = std::unique_ptr<DigikamLibrary>(new DigikamLibrary);
    // Only the visible images (status 1): the trash and the obsolete entries are not part of the library.
    Stmt s(h,
           "SELECT i.id, a.albumRoot, a.relativePath, i.name, ii.rating, p.latitudeNumber, p.longitudeNumber "
           "FROM Images i JOIN Albums a ON a.id = i.album "
           "LEFT JOIN ImageInformation ii ON ii.imageid = i.id LEFT JOIN ImagePositions p ON p.imageid = i.id "
           "WHERE i.status = 1");
    if (!s.ok()) {
        if (error) *error = "unexpected digiKam schema: cannot read the images";
        return nullptr;
    }
    while (s.next()) {
        const auto root = roots.find(s.integer(1));
        if (root == roots.end()) continue;
        std::string folder = s.text(2);
        if (folder == "/") folder.clear();
        ProviderRead r;
        r.source = "digikam";
        // digiKam: -1 is "not rated" and 0 is no stars; the engine reads both as not rated.
        if (!s.isNull(4) && s.integer(4) >= 1 && s.integer(4) <= 5) r.rating = static_cast<int>(s.integer(4));
        if (!s.isNull(5) && !s.isNull(6)) {
            r.latitude = s.real(5);
            r.longitude = s.real(6);
        }
        r.hasLabels = true;
        r.hasKeywords = true;
        bool pickKnown = false, rejected = false, accepted = false;
        std::set<std::string> keywords;
        const auto t = tagsOf.find(s.integer(0));
        if (t != tagsOf.end()) {
            for (const std::int64_t id : t->second) {
                const auto tag = tags.find(id);
                if (tag == tags.end()) continue;
                if (internal.count(id)) {
                    r.labels |= labelBit(tag->second.name);
                    if (tag->second.name.rfind("Pick Label ", 0) == 0) {
                        pickKnown = true;
                        rejected = rejected || tag->second.name == "Pick Label Rejected";
                        accepted = accepted || tag->second.name == "Pick Label Accepted";
                    }
                } else {
                    const std::string k = keywordOf(id);
                    if (!k.empty()) keywords.insert(k);
                }
            }
        }
        if (pickKnown) {
            r.rejected = rejected;
            r.picked = accepted;
        }
        r.keywords.assign(keywords.begin(), keywords.end());
        lib->reads_[key(root->second + folder + "/" + s.text(3))] = std::move(r);
    }
    return lib;
}

ProviderRead DigikamLibrary::read(const std::string& path) const {
    const auto it = reads_.find(key(path));
    return it == reads_.end() ? ProviderRead() : it->second;
}

}  // namespace sillage

// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// Matching sidecars to images, merging providers, and mapping the result to the engine's fields.
#include <algorithm>
#include <cstddef>
#include <set>
#include <type_traits>
#include <string>
#include <vector>

#include "internal.h"
#include "sillage/sidecars.h"
#include "sillage/text.h"

namespace sillage {

const std::vector<std::string>& knownProviders() {
    static const std::vector<std::string> providers = {"darktable", "xmp", "dxo", "lightcraft", "rawtherapee", "art"};
    return providers;
}

std::vector<std::string> labelNames(int mask) {
    std::vector<std::string> out;
    if (mask & LabelRed) out.push_back("red");
    if (mask & LabelYellow) out.push_back("yellow");
    if (mask & LabelGreen) out.push_back("green");
    if (mask & LabelBlue) out.push_back("blue");
    if (mask & LabelPurple) out.push_back("purple");
    return out;
}

int labelMaskFromName(std::string_view name) {
    const std::string n = text::lowerAscii(text::trim(name));
    if (n == "red") return LabelRed;
    if (n == "yellow") return LabelYellow;
    if (n == "green") return LabelGreen;
    if (n == "blue") return LabelBlue;
    if (n == "purple" || n == "violet") return LabelPurple;
    return 0;
}

std::string normalizeKeyword(std::string_view raw, char separator) {
    std::string out;
    for (const std::string& level : text::split(raw, separator)) {
        const std::string t = text::trim(level);
        if (t.empty()) continue;
        if (!out.empty()) out += " | ";
        out += t;
    }
    return out;
}

// Which sidecar belongs to which image

std::vector<SidecarRef> matchSidecars(std::string_view imageFilename, std::string_view directory,
                                      const std::vector<SidecarFile>& sidecars, const std::set<std::string>& imagesLower) {
    const std::size_t dot = imageFilename.rfind('.');
    const bool hasExt = dot != std::string_view::npos && dot > 0;
    const std::string stem(hasExt ? imageFilename.substr(0, dot) : imageFilename);
    const std::string ext(hasExt ? imageFilename.substr(dot) : std::string_view());  // ".ARW"
    const std::string full = text::lowerAscii(imageFilename) + ".xmp";    // IMG.arw.xmp
    const std::string shared = text::lowerAscii(stem) + ".xmp";           // img.xmp
    // darktable copies: IMG_02.ARW.xmp (the number is the version). Checked by hand, without a regular
    // expression: one per image, over folders of thousands of photos, it would cost.
    const std::string copyPrefix = text::lowerAscii(stem) + "_";
    const std::string copySuffix = text::lowerAscii(ext) + ".xmp";
    const std::string dopName = text::lowerAscii(imageFilename) + ".dop";  // IMG.arw.dop (DxO)
    const std::string pp3Name = text::lowerAscii(imageFilename) + ".pp3";  // IMG.arw.pp3 (RawTherapee)
    const std::string arpName = text::lowerAscii(imageFilename) + ".arp";  // IMG.arw.arp (ART)

    const SidecarFile* dop = nullptr;
    const SidecarFile* pp3 = nullptr;
    const SidecarFile* arp = nullptr;
    const SidecarFile* own = nullptr;     // IMG.ARW.xmp
    const SidecarFile* common = nullptr;  // IMG.xmp
    std::vector<std::pair<int, const SidecarFile*>> copies;
    for (const SidecarFile& s : sidecars) {
        const std::string lower = text::lowerAscii(s.name);
        if (lower == dopName) {
            dop = &s;
        } else if (lower == pp3Name) {
            pp3 = &s;
        } else if (lower == arpName) {
            arp = &s;
        } else if (lower == full) {
            own = &s;
        } else if (lower == shared) {
            common = &s;
        } else {
            if (!text::startsWith(lower, copyPrefix) || !text::endsWith(lower, copySuffix) ||
                lower.size() <= copyPrefix.size() + copySuffix.size())
                continue;
            const std::string digits = lower.substr(copyPrefix.size(), lower.size() - copyPrefix.size() - copySuffix.size());
            const std::optional<int> version = text::toInt(digits);
            if (!version || *version <= 0 || digits[0] == '+' || digits[0] == '-') continue;
            // `IMG_01.ARW` is itself an image of the folder: this sidecar is its own.
            if (imagesLower.count(copyPrefix + digits + text::lowerAscii(ext)) != 0) continue;
            copies.push_back({*version, &s});
        }
    }

    const auto ref = [&directory](const SidecarFile& s, int version) {
        SidecarRef r;
        r.path = std::string(directory) + "/" + s.name;
        r.name = s.name;
        r.version = version;
        r.size = s.size;
        r.mtime = s.mtime;
        return r;
    };
    std::vector<SidecarRef> out;
    if (own) out.push_back(ref(*own, 0));
    else if (common) out.push_back(ref(*common, 0));
    if (dop) out.push_back(ref(*dop, 0));  // DxO: always version 0 (copies are not read, format unconfirmed)
    if (pp3) out.push_back(ref(*pp3, 0));  // RawTherapee: one profile per image
    if (arp) out.push_back(ref(*arp, 0));  // ART: the same
    for (const auto& c : copies) out.push_back(ref(*c.second, c.first));
    std::stable_sort(out.begin(), out.end(), [](const SidecarRef& a, const SidecarRef& b) { return a.version < b.version; });
    return out;
}

// Merging providers

std::string programOf(const std::string& source) { return source == "darktable-db" ? std::string("darktable") : source; }

LibraryResult mergeReads(const std::vector<ProviderRead>& reads, const std::vector<std::string>& priority,
                         const std::string& preferred) {
    std::vector<std::string> order = priority;
    order.push_back(embeddedProviderId());
    const auto rank = [&order](const std::string& source) {
        const auto it = std::find(order.begin(), order.end(), source);
        return static_cast<std::size_t>(it - order.begin());  // not listed: after everything
    };

    // Reads sorted: the preferred provider first, if there is one; then the newest sidecar; then priority (equal ranks keep
    // arrival order). The image's own XMP stays last whatever its date. When the preferred provider has no sidecar for a photo,
    // nothing is preferred there: the newest wins as usual.
    const std::string embedded = embeddedProviderId();
    std::vector<ProviderRead> sorted = reads;
    std::stable_sort(sorted.begin(), sorted.end(), [&](const ProviderRead& a, const ProviderRead& b) {
        const bool aFile = a.source == embedded, bFile = b.source == embedded;
        if (aFile != bFile) return bFile;
        const bool aFirst = !preferred.empty() && a.source == preferred, bFirst = !preferred.empty() && b.source == preferred;
        if (aFirst != bFirst) return aFirst;
        if (a.written != b.written) return a.written > b.written;
        return rank(a.source) < rank(b.source);
    });

    std::set<int> numbers;
    for (const ProviderRead& r : sorted) numbers.insert(r.version);

    LibraryResult out;
    // Main provider: the best ranked one present (`file` only when it is alone).
    for (const ProviderRead& r : sorted) {
        if (r.source != embeddedProviderId()) {
            out.mainSource = r.source;
            break;
        }
    }
    if (out.mainSource.empty() && !sorted.empty()) out.mainSource = embeddedProviderId();

    for (const int n : numbers) {
        LibraryVersion v;
        v.version = n;
        v.isCopy = n > 0;
        bool labelsDone = false, keywordsDone = false;
        const auto addProgram = [](std::vector<std::string>& list, const std::string& source) {
            const std::string program = programOf(source);
            if (std::find(list.begin(), list.end(), program) == list.end()) list.push_back(program);
        };
        bool anyRejected = false, anyNotRejected = false;
        std::string rejectedSource, notRejectedSource;
        bool realCrop = false;

        // First provider (by priority) whose value is not empty.
        const auto take = [&v](auto& target, const auto& value, const char* field, const std::string& source) {
            if (!target && value) {
                target = value;
                v.sources[field] = source;
            }
        };

        for (const ProviderRead& r : sorted) {
            if (r.version != n) continue;
            take(v.name, r.name, "name", r.source);
            take(v.rating, r.rating, "rating", r.source);
            take(v.picked, r.picked, "picked", r.source);
            // Rejected: true if ANY provider says so (a rejection, in one software, is a gesture another
            // cannot undo); false if at least one says not rejected and none contradicts.
            if (r.rejected) {
                if (*r.rejected) {
                    anyRejected = true;
                    if (rejectedSource.empty()) rejectedSource = r.source;
                } else {
                    anyNotRejected = true;
                    if (notRejectedSource.empty()) notRejectedSource = r.source;
                }
            }
            take(v.title, r.title, "title", r.source);
            take(v.description, r.description, "description", r.source);
            take(v.creator, r.creator, "creator", r.source);
            take(v.rights, r.rights, "rights", r.source);
            if (!labelsDone && r.hasLabels) {
                v.labels = r.labels;
                v.sources["color_labels"] = r.source;
                labelsDone = true;
            }
            if (!keywordsDone && r.hasKeywords) {
                v.keywords = r.keywords;
                v.sources["keywords"] = r.source;
                keywordsDone = true;
            }
            // Edited and developed follow the order of the other fields: the program the person trusts, else the one used last, else the
            // sidecars before the bases (a base has no reliable date). Every program that says yes is named, whichever one decides.
            take(v.developed, r.developed, "developed", r.source);
            take(v.edited, r.edited, "edited", r.source);
            if (r.developed && *r.developed) addProgram(v.developedIn, r.source);
            if (r.edited && *r.edited) addProgram(v.editedIn, r.source);
            // Crop: a real crop in one sidecar wins over a "no crop" in another (ART writes a sidecar as soon as a photo is opened,
            // with the crop off, even if it was cropped in another program); among real crops, the first by rank or date.
            if (r.crop) {
                const bool real = !r.crop->isNone();
                if (!v.crop || (real && !realCrop)) {
                    v.crop = r.crop;
                    v.sources["crop"] = r.source;
                    realCrop = real;
                }
            }
            // Position: the first provider that has one (never the image's own EXIF: the caller keeps it).
            if (n == 0 && !out.latitude && r.latitude && r.longitude) {
                out.latitude = r.latitude;
                out.longitude = r.longitude;
                out.gpsSource = r.source;
            }
        }
        if (anyRejected) {
            v.rejected = true;
            v.sources["rejected"] = rejectedSource;
        } else if (anyNotRejected) {
            v.rejected = false;
            v.sources["rejected"] = notRejectedSource;
        }
        // Who says so, for the filters: what is written is the list itself, read back as it is.
        if (!v.editedIn.empty()) v.sources["edited_in"] = text::join(v.editedIn, ',');
        if (!v.developedIn.empty()) v.sources["developed_in"] = text::join(v.developedIn, ',');
        if (v.developed) v.sources["developed_is"] = *v.developed ? "yes" : "no";
        out.versions.push_back(std::move(v));
    }
    return out;
}

LibraryResult readLibrary(const std::vector<SidecarRef>& refs, const std::vector<std::string>& active,
                          const SidecarReader& read, const ProviderRead* embedded, const std::string& preferred,
                          const std::vector<ProviderRead>* extra) {
    const auto isActive = [&active](const std::string& p) { return std::find(active.begin(), active.end(), p) != active.end(); };
    std::vector<ProviderRead> reads;
    std::vector<SidecarEntry> entries;
    for (const SidecarRef& ref : refs) {
        const std::optional<std::string> bytes = read(ref);
        // The format is told by the extension: `.dop` is DxO PhotoLab, `.pp3` RawTherapee, `.arp` ART, everything else XMP.
        const std::string lowerName = text::lowerAscii(ref.name);
        const bool isDop = text::endsWith(lowerName, ".dop");
        const bool isPp3 = text::endsWith(lowerName, ".pp3");
        const bool isArp = text::endsWith(lowerName, ".arp");
        const bool isXmp = !isDop && !isPp3 && !isArp;
        const bool sizeOk = bytes && bytes->size() <= detail::kMaxSidecarBytes;
        XmpDocument xdoc;
        if (isXmp && sizeOk) xdoc = parseXmp(*bytes);
        ProviderRead one;
        if (isDop) one = sizeOk ? readSidecarDop(*bytes, ref.version) : ProviderRead();
        else if (isPp3) one = sizeOk ? readSidecarRawTherapee(*bytes, ref.version) : ProviderRead();
        else if (isArp) one = sizeOk ? readSidecarArt(*bytes, ref.version) : ProviderRead();
        else one = readSidecarXmp(xdoc, ref.version);
        if (one.source.empty()) {
            // Unreadable or not XMP: counted in the report, blocks nothing.
            entries.push_back({ref.name, std::string(), false});
            continue;
        }
        // Lightcraft writes into the same .xmp as darktable: its flag is read apart and credited to
        // `lightcraft`, even when the file is classed darktable.
        if (isXmp && isActive("lightcraft")) {
            ProviderRead lc = readSidecarLightcraft(xdoc, ref.version);
            lc.written = ref.mtime;
            if (!lc.source.empty()) reads.push_back(std::move(lc));
        }
        // A darktable sidecar read with only the "xmp" provider is still usable.
        if (!isActive(one.source)) {
            if (one.source == "darktable" && isActive("xmp")) one.source = "xmp";
            else continue;  // provider not active: the sidecar does not exist for us
        }
        entries.push_back({ref.name, one.source, true});
        one.written = ref.mtime;
        reads.push_back(std::move(one));
    }
    if (embedded && !embedded->source.empty()) reads.push_back(*embedded);
    if (extra)
        for (const ProviderRead& r : *extra)
            if (!r.source.empty() && isActive(r.source)) reads.push_back(r);
    LibraryResult result = mergeReads(reads, active, preferred);
    result.sidecars = std::move(entries);
    return result;
}

// From a merged result to the engine's fields

std::optional<bool> developedState(const std::vector<std::string>& sources) {
    bool unsure = false;
    for (const std::string& s : sources) {
        if (s == "dxo" || s == "art") return true;
        // Unreadable (empty) or from a program whose files are not checked: no way to say "not developed".
        if (s.empty() || s == "darktable" || s == "rawtherapee" || s == "lightcraft") unsure = true;
    }
    if (unsure) return std::nullopt;
    return false;
}

void applyLibrary(Photo& p, const LibraryResult& r) {
    const LibraryVersion* main = r.versions.empty() ? nullptr : &r.versions.front();  // the lowest version
    bool unreadable = false;
    for (const SidecarEntry& e : r.sidecars) unreadable = unreadable || !e.readable;

    // What a field becomes when nothing states it: Absent, or Unusable when a sidecar could not be read.
    const auto fill = [unreadable](auto& field, auto&& value) {
        using V = std::decay_t<decltype(field)>;
        if (value) field = V::known(*value);
        else field = unreadable ? V::unusable() : V::absent();
    };

    p.versions = Value<std::int32_t>::known(static_cast<std::int32_t>(r.versions.size()));
    if (!r.mainSource.empty()) p.source = Value<std::string>::known(r.mainSource);

    fill(p.rating, main ? main->rating : std::nullopt);
    fill(p.rejected, main ? main->rejected : std::nullopt);
    fill(p.edited, main ? main->edited : std::nullopt);
    fill(p.picked, main ? main->picked : std::nullopt);

    // "Edited" over all versions: true if one is, false if some are and none is, unknown otherwise.
    std::optional<bool> any;
    std::optional<int> ratingMax;
    for (const LibraryVersion& v : r.versions) {
        if (v.edited) any = any.value_or(false) || *v.edited;
        if (v.rating) ratingMax = ratingMax ? std::max(*ratingMax, *v.rating) : *v.rating;
    }
    fill(p.editedAny, any);
    fill(p.ratingMax, ratingMax);
    std::vector<std::string> sidecarSources;
    for (const SidecarEntry& e : r.sidecars) sidecarSources.push_back(e.readable ? e.source : std::string());
    fill(p.developed, developedState(sidecarSources));

    // Labels and keywords are known only when the main version's provider carries them: an empty list
    // is a known "none", not an unknown.
    if (main && main->sources.count("color_labels")) {
        p.colorLabels = Value<std::vector<std::string>>::known(labelNames(main->labels));
    } else {
        p.colorLabels = unreadable ? Value<std::vector<std::string>>::unusable() : Value<std::vector<std::string>>::absent();
    }
    if (main && main->sources.count("keywords")) {
        std::vector<std::string> kw = main->keywords;
        std::sort(kw.begin(), kw.end());
        kw.erase(std::unique(kw.begin(), kw.end()), kw.end());
        p.keywords = Value<std::vector<std::string>>::known(std::move(kw));
    } else {
        p.keywords = unreadable ? Value<std::vector<std::string>>::unusable() : Value<std::vector<std::string>>::absent();
    }

    // Position: the image's own EXIF wins; a sidecar only fills a gap.
    if (p.latitude.isKnown() && p.longitude.isKnown()) {
        if (!p.gpsSource.isKnown()) p.gpsSource = Value<std::string>::known("file");
    } else if (r.latitude && r.longitude) {
        p.latitude = Value<double>::known(*r.latitude);
        p.longitude = Value<double>::known(*r.longitude);
        if (!r.gpsSource.empty()) p.gpsSource = Value<std::string>::known(r.gpsSource);
    }
}

}  // namespace sillage

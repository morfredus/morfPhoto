// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/exiftool.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>
#include <nlohmann/json.hpp>

#include "sillage/datetime.h"
#include "sillage/text.h"

namespace sillage {

using json = nlohmann::json;

namespace {

// Tags asked of ExifTool. The `#` suffix forces the raw NUMERIC value (not the readable conversion).
// Several aliases for the lens and the date: not every camera names them the same way.
const char* const kTags[] = {
    "-DateTimeOriginal", "-CreateDate", "-Make", "-Model", "-LensModel", "-LensID", "-Lens",
    // Serial numbers (read level 2): kept with the other raw tags, used to tell that two names are one lens.
    "-SerialNumber", "-LensSerialNumber",
    "-FocalLength#", "-FocalLengthIn35mmFormat#", "-FocalLength35efl#", "-ScaleFactor35efl#", "-FNumber#",
    // The focal length range a lens declares ("25 25 1.8 1.8"): the focal length of a manual prime, which writes none.
    "-LensInfo#",
    "-ExposureTime#",  // numeric shutter speed, in seconds
    "-ShutterSpeed",   // readable shutter speed, "1/250"
    // ISO: the standard EXIF tag, explicitly. A bare "-ISO#" lets ExifTool pick among duplicates, and on
    // Ricoh and Pentax it returns the maker note's raw index (9 for ISO 200) instead of the value.
    "-ExifIFD:ISO#", "-Kodak:ISO#", "-ExposureCompensation#", "-Rating#", "-GPSLatitude#", "-GPSLongitude#",
    // How the photo was shot: the exposure mode as a number (language independent), and the picture style, which
    // every make keeps under its own name. Explicit groups, so that a tag of the same name used for something else
    // by another make (PictureMode is an exposure mode on Fujifilm and Pentax) is not read as a style.
    "-ExifIFD:ExposureProgram#", "-FujiFilm:FilmMode", "-Nikon:PictureControlName", "-Sony:CreativeStyle",
    "-Panasonic:PhotoStyle", "-Olympus:PictureMode", "-Pentax:ImageTone", "-PictureStyle",
    // The size of the frame (read level 6): the crop of ART and RawTherapee is in pixels, so a share needs it.
    "-DefaultCropSize#", "-ExifImageWidth#", "-ExifImageHeight#", "-ImageWidth#", "-ImageHeight#",
    // What digiKam did to the file (read level 7): the crop is in this history, in the file it saved, not in a sidecar.
    "-XMP-digiKam:ImageHistory",
    // ExifTool's verdict on the file (read level 8). With a list of tags it says "Error" only when asked, and a text file
    // under a photo's extension has no error at all: only its type tells.
    "-Error", "-FileType",
};

// XMP tags of the library, read only when it is enabled. Explicit groups: without them "Title" or
// "Description" also exist in IPTC and EXIF and ExifTool would choose.
const char* const kLibraryTags[] = {
    "-XMP-xmp:Label", "-XMP-dc:Subject", "-XMP-lr:HierarchicalSubject", "-IPTC:Keywords",
    "-XMP-dc:Title", "-XMP-dc:Description", "-XMP-dc:Creator", "-XMP-dc:Rights",
};

constexpr const char* kDateFormat = "%Y-%m-%d %H:%M:%S";  // "2024-06-15 14:23:01"

// First alias that holds a non-empty text.
std::optional<std::string> firstStr(const json& o, std::initializer_list<const char*> keys) {
    for (const char* k : keys) {
        const auto it = o.find(k);
        if (it == o.end() || !it->is_string()) continue;
        std::string s = text::trim(it->get<std::string>());
        if (!s.empty()) return s;
    }
    return std::nullopt;
}

// First picture style that ExifTool could name. When it meets a code it has no name for, it prints "Unknown (47385)": that is
// the lack of a name, not a style (a Ricoh GR III writes one in the Pentax ImageTone tag), so it is not taken for one.
std::optional<std::string> firstStyle(const json& o, std::initializer_list<const char*> keys) {
    for (const char* k : keys) {
        const auto it = o.find(k);
        if (it == o.end() || !it->is_string()) continue;
        std::string s = text::trim(it->get<std::string>());
        if (!s.empty() && s.rfind("Unknown (", 0) != 0) return s;
    }
    return std::nullopt;
}

// A number: a JSON number, or a text that converts; anything else is not known.
std::optional<double> numVar(const json& o, const char* key) {
    const auto it = o.find(key);
    if (it == o.end()) return std::nullopt;
    if (it->is_number()) return it->get<double>();
    if (it->is_string()) return text::toDouble(text::trim(it->get<std::string>()));
    return std::nullopt;
}

std::optional<int> intVar(const json& o, const char* key) {
    const std::optional<double> n = numVar(o, key);
    if (!n || !std::isfinite(*n) || std::fabs(*n) > 2e9) return std::nullopt;
    return static_cast<int>(std::llround(*n));  // half away from zero, as the original
}

// The frame of the image: the default crop of a raw ("6000 4000"), else the EXIF size, else the size of the image. A size that is not
// two positive numbers is not a size.
void frameOf(const json& o, ExifRecord& r) {
    const auto positive = [](std::optional<double> w, std::optional<double> h) { return w && h && std::isfinite(*w) && std::isfinite(*h) && *w > 0 && *h > 0; };
    if (const auto it = o.find("DefaultCropSize"); it != o.end() && it->is_string()) {
        const std::vector<std::string> v = text::split(text::trim(it->get<std::string>()), ' ');
        if (v.size() == 2) {
            const std::optional<double> w = text::toDouble(v[0]), h = text::toDouble(v[1]);
            if (positive(w, h)) { r.frameWidth = w; r.frameHeight = h; return; }
        }
    }
    for (const auto& names : {std::pair<const char*, const char*>{"ExifImageWidth", "ExifImageHeight"}, {"ImageWidth", "ImageHeight"}}) {
        const std::optional<double> w = numVar(o, names.first), h = numVar(o, names.second);
        if (positive(w, h)) { r.frameWidth = w; r.frameHeight = h; return; }
    }
}

// digiKam's image editor saves a new file and writes what it did in `digiKam:ImageHistory`, an XML document: the file it started from (type
// "original", with its absolute path, which is dropped here) and the filters applied, in order, each with its parameters. Keeps in the raw tags
// the name of the original and the crop (`DigiKamOriginal`, `DigiKamCrop`: x y width height of the first crop and width height the last one
// left). A filter that changes the frame before the last crop (a resize, a free rotation, a perspective...) makes the pixels of the crop mean
// nothing against the frame of the original: no crop is kept then.
std::string xmlAttribute(const std::string& element, const std::string& name) {
    const std::string key = name + "=\"";
    for (std::size_t from = 0;;) {
        const std::size_t at = element.find(key, from);
        if (at == std::string::npos) return std::string();
        if (at > 0 && element[at - 1] != ' ' && element[at - 1] != '\n' && element[at - 1] != '\t') { from = at + 1; continue; }
        const std::size_t begin = at + key.size(), end = element.find('"', begin);
        if (end == std::string::npos) return std::string();
        std::string v = element.substr(begin, end - begin);
        for (const auto& entity : {std::pair<const char*, char>{"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}, {"&amp;", '&'}})
            for (std::size_t p = 0; (p = v.find(entity.first, p)) != std::string::npos; ++p) v.replace(p, std::string(entity.first).size(), 1, entity.second);
        return v;
    }
}

void foldDigiKamHistory(json& o) {
    const auto it = o.find("ImageHistory");
    if (it == o.end()) return;
    const std::string xml = it->is_string() ? it->get<std::string>() : std::string();
    o.erase(it);  // the absolute path of the original is in it
    if (xml.empty() || xml.size() > (1u << 20)) return;
    std::string original;
    bool inOriginal = false;
    struct Filter {
        std::string name;
        std::map<std::string, double> params;
    };
    std::vector<Filter> filters;
    for (std::size_t pos = 0; (pos = xml.find('<', pos)) != std::string::npos;) {
        const std::size_t end = xml.find('>', pos);
        if (end == std::string::npos) break;
        const std::string element = xml.substr(pos + 1, end - pos - 1);
        pos = end + 1;
        if (element.empty() || element[0] == '/' || element[0] == '?' || element[0] == '!') continue;
        const std::string tag = element.substr(0, element.find_first_of(" \t\n/"));
        if (tag == "file") {
            inOriginal = xmlAttribute(element, "type") == "original";
        } else if (tag == "fileParams" && inOriginal && original.empty()) {
            original = xmlAttribute(element, "fileName");
            const std::size_t slash = original.find_last_of("/\\");
            if (slash != std::string::npos) original.erase(0, slash + 1);  // a name only
        } else if (tag == "filter") {
            filters.push_back({xmlAttribute(element, "filterName"), {}});
        } else if (tag == "param" && !filters.empty()) {
            if (const std::optional<double> v = text::toDouble(xmlAttribute(element, "value")))
                filters.back().params[xmlAttribute(element, "name")] = *v;
        }
    }
    if (original.empty()) return;
    o["DigiKamOriginal"] = original;
    const auto lowered = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    int first = -1, last = -1, breaker = -1;  // the first and last crop, the first filter that changes the frame
    for (std::size_t i = 0; i < filters.size(); ++i) {
        const std::string name = lowered(filters[i].name);
        if (name.find("crop") != std::string::npos) {
            if (first < 0) first = static_cast<int>(i);
            last = static_cast<int>(i);
        } else if (name.find("resize") != std::string::npos || name.find("freerotation") != std::string::npos ||
                   name.find("perspective") != std::string::npos || name.find("shear") != std::string::npos ||
                   name.find("rescale") != std::string::npos || name.find("distortion") != std::string::npos) {
            if (breaker < 0) breaker = static_cast<int>(i);
        }
    }
    if (first < 0 || (breaker >= 0 && breaker < last)) return;  // no crop, or the frame changed before the last one
    const auto numbers = [&filters](int i, std::array<double, 4>& v) {
        const auto& p = filters[static_cast<std::size_t>(i)].params;
        const auto x = p.find("x"), y = p.find("y"), w = p.find("width"), h = p.find("height");
        if (x == p.end() || y == p.end() || w == p.end() || h == p.end()) return false;
        v = {x->second, y->second, w->second, h->second};
        return x->second >= 0 && y->second >= 0 && w->second > 0 && h->second > 0 && w->second < 1e6 && h->second < 1e6 && x->second < 1e6 && y->second < 1e6;
    };
    std::array<double, 4> a{}, b{};
    if (!numbers(first, a) || !numbers(last, b)) return;
    o["DigiKamCrop"] = json::array({a[0], a[1], a[2], a[3], b[2], b[3]});
}

// What a tag holds, as a list of texts: one text, or a list. A number is written with 6 significant digits,
// as morfPhoto does: exiftool prints a keyword such as 2024 as a number.
std::string numberText(double d) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%g", d);
    return buf;
}
std::vector<std::string> tagList(const json& o, const char* key) {
    std::vector<std::string> out;
    const auto it = o.find(key);
    if (it == o.end()) return out;
    if (it->is_string()) out.push_back(it->get<std::string>());
    else if (it->is_number()) out.push_back(numberText(it->get<double>()));
    else if (it->is_array())
        for (const json& x : *it) out.push_back(x.is_string() ? x.get<std::string>() : numberText(x.is_number() ? x.get<double>() : 0.0));
    return out;
}

// The exposure mode as a neutral key: the numbers are the EXIF standard's (0 is "not defined", so nothing is said).
std::optional<std::string> exposureProgramKey(int code) {
    switch (code) {
        case 1: return "manual";
        case 2: return "program";
        case 3: return "aperture_priority";
        case 4: return "shutter_priority";
        case 5: return "creative";
        case 6: return "action";
        case 7: return "portrait";
        case 8: return "landscape";
        default: return std::nullopt;
    }
}

}  // namespace

std::vector<std::string> exifArguments(const std::string& path, bool libraryTags, bool endOfOptions) {
    std::vector<std::string> args = {"-json", "-charset", "filename=UTF8", "-d", kDateFormat};
    for (const char* t : kTags) args.push_back(t);
    if (libraryTags)
        for (const char* t : kLibraryTags) args.push_back(t);
    if (endOfOptions) args.push_back("--");
    args.push_back(path);
    return args;
}

std::string exifPathProblem(const std::string& path, bool stayOpen) {
    if (path.find('\n') != std::string::npos || path.find('\r') != std::string::npos)
        return "file name with a line break refused";
    if (stayOpen && !path.empty() && path[0] == '-') return "file name starting with a dash refused";
    return std::string();
}

int exifMarkerPos(std::string_view buffer, std::string_view marker) {
    std::size_t from = 0;
    while ((from = buffer.find(marker, from)) != std::string_view::npos) {
        const bool lineStart = from == 0 || buffer[from - 1] == '\n';
        const std::size_t end = from + marker.size();
        const bool lineEnd = end < buffer.size() && (buffer[end] == '\n' || buffer[end] == '\r');
        if (lineStart && lineEnd) return static_cast<int>(from);
        ++from;
    }
    return -1;
}

ExifRecord parseExifOutput(std::string_view input) {
    ExifRecord r;
    const json doc = json::parse(input.begin(), input.end(), nullptr, /*allow_exceptions=*/false);
    if (doc.is_discarded() || !doc.is_array() || doc.empty() || !doc.front().is_object()) {
        r.error = "ExifTool: unreadable output";
        return r;
    }
    json o = doc.front();
    if (const auto e = o.find("Error"); e != o.end()) {
        r.error = "ExifTool: " + (e->is_string() ? e->get<std::string>() : std::string("error"));
        return r;
    }
    if (const auto t = o.find("FileType"); t != o.end() && *t == "TXT") {
        r.error = "ExifTool: not an image (text content)";
        return r;
    }
    r.ok = true;
    r.takenAt = firstStr(o, {"DateTimeOriginal", "CreateDate"});
    r.make = firstStr(o, {"Make"});
    r.model = firstStr(o, {"Model"});
    r.lens = firstStr(o, {"LensModel", "LensID", "Lens"});
    r.focalLength = numVar(o, "FocalLength");
    // Olympus and Fujifilm raws do not write the 35 mm focal length: ExifTool computes it (focal length times the crop factor of
    // the sensor). Without a crop factor it just repeats the real focal length, which is no equivalent at all, so it is not used.
    r.focalLength35 = numVar(o, "FocalLengthIn35mmFormat");
    if (!r.focalLength35 || *r.focalLength35 <= 0) {
        const auto efl = numVar(o, "FocalLength35efl"), scale = numVar(o, "ScaleFactor35efl");
        if (efl && *efl > 0 && scale && *scale > 0) r.focalLength35 = efl;
    }
    r.aperture = numVar(o, "FNumber");
    r.shutterText = firstStr(o, {"ShutterSpeed"});
    r.shutterSeconds = numVar(o, "ExposureTime");
    r.iso = intVar(o, "ISO");
    r.exposureCompensation = numVar(o, "ExposureCompensation");
    r.rating = intVar(o, "Rating");
    r.latitude = numVar(o, "GPSLatitude");
    r.longitude = numVar(o, "GPSLongitude");
    frameOf(o, r);
    foldDigiKamHistory(o);
    o.erase("SourceFile");
    r.rawJson = o.dump();
    return r;
}

ProviderRead readEmbedded(std::string_view rawJson) {
    ProviderRead r;
    r.version = 0;
    const json raw = json::parse(rawJson.begin(), rawJson.end(), nullptr, false);
    if (raw.is_discarded() || !raw.is_object()) return r;
    bool any = false;

    // Rating: -1 is a rejection, 0..5 the stars; anything else says nothing.
    bool ratingOk = false;
    if (const auto it = raw.find("Rating"); it != raw.end() && it->is_number()) {
        const long rating = std::lround(it->get<double>());
        ratingOk = true;
        if (rating < 0) r.rejected = true;
        else if (rating <= 5) r.rating = static_cast<int>(rating);
        else ratingOk = false;
    }
    any = any || ratingOk;

    const std::vector<std::string> label = tagList(raw, "Label");
    if (!label.empty()) {
        r.hasLabels = true;
        r.labels = labelMaskFromName(label.front());
        any = true;
    }

    // Keywords: hierarchical first, then the flat XMP list, then IPTC.
    std::vector<std::string> keywords;
    for (const char* key : {"HierarchicalSubject", "Subject", "Keywords"}) {
        if (!raw.contains(key)) continue;
        for (const std::string& v : tagList(raw, key)) keywords.push_back(normalizeKeyword(v, '|'));
        r.hasKeywords = true;
        break;
    }
    std::vector<std::string> seen;
    for (const std::string& k : keywords) {
        const std::string t = text::trim(k);
        if (t.empty() || t == "darktable" || text::startsWith(t, "darktable | ")) continue;
        bool dup = false;
        for (const std::string& s : seen) dup = dup || s == t;
        if (!dup) seen.push_back(t);
    }
    r.keywords = seen;
    any = any || r.hasKeywords;

    const auto first = [&raw](const char* key) { const auto l = tagList(raw, key); return l.empty() ? std::string() : l.front(); };
    r.title = text::nonEmpty(first("Title"));
    r.description = text::nonEmpty(first("Description"));
    std::string creator;
    for (const std::string& c : tagList(raw, "Creator")) {
        const std::string t = text::trim(c);
        if (!t.empty()) creator += (creator.empty() ? "" : ", ") + t;
    }
    r.creator = text::nonEmpty(creator);
    r.rights = text::nonEmpty(first("Rights"));
    any = any || r.title || r.description || r.creator || r.rights;

    if (any) r.source = embeddedProviderId();
    return r;
}

void applyShootingExtras(Photo& p, std::string_view rawJson) {
    if (rawJson.empty()) return;  // the file was never read: nothing is said, everything stays absent
    const json o = json::parse(rawJson.begin(), rawJson.end(), nullptr, /*allow_exceptions=*/false);
    if (o.is_discarded() || !o.is_object()) {
        p.exposureProgram = Value<std::string>::unusable();
        return;
    }
    if (const std::optional<int> program = intVar(o, "ExposureProgram")) {
        if (const std::optional<std::string> key = exposureProgramKey(*program)) p.exposureProgram = Value<std::string>::known(*key);
    }
    if (const std::optional<std::string> style = firstStyle(o, {"FilmMode", "PictureControlName", "CreativeStyle", "PhotoStyle",
                                                                 "PictureMode", "ImageTone", "PictureStyle"}))
        p.pictureStyle = Value<std::string>::known(*style);
    if (const std::optional<double> ev = numVar(o, "ExposureCompensation"))
        if (std::isfinite(*ev) && std::fabs(*ev) < 20) p.exposureCompensation = Value<double>::known(*ev);

    // Focal lengths the camera did not write as such. A body that does not talk to its lens (a manual or adapted prime) writes a
    // focal length of 0 or none, but the lens may declare its range: a prime declares one value, which is the focal length. And the
    // 35 mm equivalent may be computed by ExifTool from the focal length and the crop factor of the sensor.
    // Marked in `focalBasis`: 1 computed, 2 estimated (the estimate from the other photos of a camera is made by the dataset).
    if (!p.focalLength.isKnown() || p.focalLength.value <= 0) {
        if (const auto it = o.find("LensInfo"); it != o.end() && it->is_string()) {
            const std::vector<std::string> v = text::split(text::trim(it->get<std::string>()), ' ');
            const auto lo = v.size() >= 2 ? text::toDouble(v[0]) : std::nullopt, hi = v.size() >= 2 ? text::toDouble(v[1]) : std::nullopt;
            if (lo && hi && *lo > 0 && *lo == *hi) {
                p.focalLength = Value<double>::known(*lo);
                p.focalBasis = std::max(p.focalBasis, 2);
            }
        }
    }
    const std::optional<double> written = numVar(o, "FocalLengthIn35mmFormat");
    if (p.focalLength35.isKnown() && !(written && *written > 0) && numVar(o, "FocalLength35efl") && numVar(o, "ScaleFactor35efl"))
        p.focalBasis = std::max(p.focalBasis, 1);
}

std::optional<std::pair<double, double>> frameSize(std::string_view rawJson) {
    if (rawJson.empty()) return std::nullopt;
    const json o = json::parse(rawJson.begin(), rawJson.end(), nullptr, /*allow_exceptions=*/false);
    if (!o.is_object()) return std::nullopt;
    ExifRecord r;
    frameOf(o, r);
    if (!r.frameWidth || !r.frameHeight) return std::nullopt;
    return std::make_pair(*r.frameWidth, *r.frameHeight);
}

std::optional<DigiKamHistory> digikamHistory(std::string_view rawJson) {
    if (rawJson.empty()) return std::nullopt;
    const json o = json::parse(rawJson.begin(), rawJson.end(), nullptr, /*allow_exceptions=*/false);
    if (!o.is_object()) return std::nullopt;
    const auto name = o.find("DigiKamOriginal");
    if (name == o.end() || !name->is_string() || name->get<std::string>().empty()) return std::nullopt;
    DigiKamHistory h;
    h.original = name->get<std::string>();
    if (const auto c = o.find("DigiKamCrop"); c != o.end() && c->is_array() && c->size() == 6) {
        std::array<double, 6> v{};
        bool ok = true;
        for (std::size_t i = 0; i < 6; ++i) {
            ok = ok && (*c)[i].is_number();
            if ((*c)[i].is_number()) v[i] = (*c)[i].get<double>();
        }
        if (ok && v[2] > 0 && v[3] > 0 && v[4] > 0 && v[5] > 0) {
            h.crop = std::array<double, 4>{v[0], v[1], v[2], v[3]};
            h.size = std::make_pair(v[4], v[5]);
        }
    }
    return h;
}

void applyExif(Photo& p, const ExifRecord& r) {
    const auto text = [&r](const std::optional<std::string>& v) {
        return v ? Value<std::string>::known(*v) : (r.ok ? Value<std::string>::absent() : Value<std::string>::unusable());
    };
    const auto num = [&r](const std::optional<double>& v) {
        return v ? Value<double>::known(*v) : (r.ok ? Value<double>::absent() : Value<double>::unusable());
    };
    p.camera = text(r.model);
    p.lens = text(r.lens);
    // A focal length, an f-number, a shutter speed or an ISO of 0 is what a body writes when no lens talks to it (a manual or
    // adapted lens) or when it does not know: it was given but means nothing, so it is unusable, never a 0 in the medians.
    const auto positive = [&r](const std::optional<double>& v) {
        return v ? (*v > 0 ? Value<double>::known(*v) : Value<double>::unusable()) : (r.ok ? Value<double>::absent() : Value<double>::unusable());
    };
    p.focalLength = positive(r.focalLength);
    p.focalLength35 = positive(r.focalLength35);
    p.aperture = positive(r.aperture);
    p.shutterSpeedS = positive(r.shutterSeconds);
    p.iso = r.iso ? (*r.iso > 0 ? Value<double>::known(*r.iso) : Value<double>::unusable()) : (r.ok ? Value<double>::absent() : Value<double>::unusable());
    p.latitude = num(r.latitude);
    p.longitude = num(r.longitude);
    if (r.takenAt) {
        const std::optional<std::int64_t> t = parseLocalDateTime(*r.takenAt);
        p.takenAt = t ? Value<std::int64_t>::known(*t) : Value<std::int64_t>::unusable();
    } else {
        p.takenAt = r.ok ? Value<std::int64_t>::absent() : Value<std::int64_t>::unusable();
    }
    applyShootingExtras(p, r.rawJson);
}

}  // namespace sillage

// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// Turning an XMP document into what a provider knows (darktable, generic XMP, Lightcraft).
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "internal.h"
#include "sillage/sidecars.h"
#include "sillage/text.h"

namespace sillage {

using detail::cleaned;
using detail::isDarktableInternalKeyword;

namespace {

using json = nlohmann::json;

// Lightcraft keeps every tool in `lc:settings` (a JSON document) and writes all of them, at their default value, for a photo nobody
// touched, so the file alone is not enough: a photo is edited when a tool the person sets is away from its default. What the
// program fills in by itself is left out (the sharpening and the color noise reduction it proposes per camera, the white
// balance read from the file, the lens profile): they differ from one file to the next without anyone touching them.
// A tool this reader does not know is ignored, so a new version of Lightcraft cannot make a photo look edited.
const json* at(const json& root, std::initializer_list<const char*> path) {
    const json* node = &root;
    for (const char* key : path) {
        if (!node->is_object()) return nullptr;
        const auto it = node->find(key);
        if (it == node->end()) return nullptr;
        node = &*it;
    }
    return node;
}

bool awayFrom(const json* v, double neutral) { return v && v->is_number() && std::fabs(v->get<double>() - neutral) > 1e-9; }
bool on(const json* v) { return v && v->is_boolean() && v->get<bool>(); }
bool filled(const json* v) { return v && v->is_array() && !v->empty(); }
bool otherThan(const json* v, const char* neutral) { return v && v->is_string() && v->get<std::string>() != neutral; }

// Any number below `node` that is not zero (a group of tools that all rest at zero: light, color, mixer...).
bool anyMoved(const json* node) {
    if (!node) return false;
    if (node->is_number()) return awayFrom(node, 0.0);
    if (node->is_object() || node->is_array())
        for (const json& child : *node)
            if (anyMoved(&child)) return true;
    return false;
}

std::optional<bool> lightcraftEdited(const std::string& settings) {
    const json doc = json::parse(settings, nullptr, false);
    if (!doc.is_object() || !at(doc, {"light"})) return std::nullopt;   // not the document this reader knows
    for (const char* group : {"light", "color", "mixer", "bw_mix", "effects", "calibration"})
        if (anyMoved(at(doc, {group}))) return true;
    for (const char* tool : {"highlights", "lights", "darks", "shadows"})
        if (awayFrom(at(doc, {"curve", tool}), 0.0)) return true;
    for (const char* curve : {"master", "red", "green", "blue"})
        if (filled(at(doc, {"curve", curve}))) return true;
    for (const char* wheel : {"shadows", "midtones", "highlights", "global"})
        if (anyMoved(at(doc, {"grading", wheel})) ) return true;
    if (awayFrom(at(doc, {"grading", "balance"}), 0.0)) return true;
    for (const char* tool : {"distortion", "vignetting", "ca_red", "ca_blue", "defringe_purple_amount", "defringe_green_amount"})
        if (awayFrom(at(doc, {"optics", tool}), 0.0)) return true;
    for (const char* tool : {"vertical", "horizontal", "rotate", "offset_x", "offset_y"})
        if (awayFrom(at(doc, {"geometry", tool}), 0.0)) return true;
    if (awayFrom(at(doc, {"vignette", "amount"}), 0.0) || awayFrom(at(doc, {"grain", "amount"}), 0.0) ||
        awayFrom(at(doc, {"enhance", "denoise"}), 0.0) || awayFrom(at(doc, {"lens_blur", "amount"}), 0.0))
        return true;
    // The crop: a frame smaller than the picture, turned, or flipped.
    for (const char* edge : {"x0", "y0"})
        if (awayFrom(at(doc, {"crop", "geometry", "rect", edge}), 0.0)) return true;
    for (const char* edge : {"x1", "y1"})
        if (awayFrom(at(doc, {"crop", "geometry", "rect", edge}), 1.0)) return true;
    if (awayFrom(at(doc, {"crop", "geometry", "angle"}), 0.0) || on(at(doc, {"crop", "flip_h"})) || on(at(doc, {"crop", "flip_v"}))) return true;
    for (const char* list : {"masks", "spots", "red_eye", "point_colors"})
        if (filled(at(doc, {list}))) return true;
    return otherThan(at(doc, {"treatment"}), "color") || otherThan(at(doc, {"wb", "mode"}), "asShot") ||
           otherThan(at(doc, {"geometry", "upright"}), "off") || on(at(doc, {"optics", "remove_ca"})) ||
           on(at(doc, {"enhance", "raw_details"})) || on(at(doc, {"enhance", "super_resolution"})) || on(at(doc, {"lens_blur", "enabled"}));
}

// The crop of Lightcraft: `crop.geometry.rect`, the four edges as fractions of the image (`x0`, `y0`, `x1`, `y1`). Anything else
// (not the document this reader knows, an edge out of 0 to 1, an empty frame) leaves the crop unknown.
std::optional<CropKept> lightcraftCrop(const std::string& settings) {
    const json doc = json::parse(settings, nullptr, false);
    if (!doc.is_object() || !at(doc, {"light"})) return std::nullopt;
    double e[4];
    int i = 0;
    for (const char* edge : {"x0", "y0", "x1", "y1"}) {
        const json* v = at(doc, {"crop", "geometry", "rect", edge});
        if (!v || !v->is_number()) return std::nullopt;
        e[i++] = v->get<double>();
    }
    return detail::cropOfEdges(e[0], e[1], e[2], e[3]);
}

// XMP position: "48,51.123N", "48,51,7N" or a plain decimal.
std::optional<double> parseGps(const std::string& raw) {
    std::string s = text::trim(raw);
    if (s.empty()) return std::nullopt;
    int sign = 1;
    const char last = s.back();
    if (last == 'N' || last == 'E' || last == 'S' || last == 'W' || last == 'n' || last == 'e' || last == 's' || last == 'w') {
        if (last == 'S' || last == 's' || last == 'W' || last == 'w') sign = -1;
        s.pop_back();
    }
    double value = 0;
    double divisor = 1;
    for (const std::string& part : text::split(s, ',')) {
        const std::optional<double> n = text::toDouble(part);
        if (!n) return std::nullopt;
        value += *n / divisor;
        divisor *= 60;
    }
    return sign * value;
}

}  // namespace

std::optional<CropKept> cropFromEdges(double left, double top, double right, double bottom) {
    return detail::cropOfEdges(left, top, right, bottom);
}

// The crop of darktable: the last `crop` step of the history that is applied (before `history_end`, as the program does). Its
// parameters are 24 hexadecimal bytes: four little-endian floats (the left, top, RIGHT and BOTTOM edges as fractions of the image,
// not a width), then two integers for the ratio (verified on real files of darktable 5). A history without any crop step, or whose
// last crop step is switched off, is a known "no crop"; a crop step this reader cannot decode leaves the crop unknown.
std::optional<CropKept> darktableCrop(const XmpDocument& doc) {
    if (doc.history.empty()) return std::nullopt;
    const int end = text::toInt(doc.first("darktable:history_end")).value_or(INT_MAX);
    const XmpDocument::HistoryStep* last = nullptr;
    for (const XmpDocument::HistoryStep& step : doc.history)
        if (step.operation == "crop" && step.num >= 0 && step.num < end && (!last || step.num >= last->num)) last = &step;
    if (!last || !last->enabled) return CropKept{};
    const std::string& hex = last->params;
    if (hex.size() < 32) return std::nullopt;  // also a compressed block ("gz..."): not read
    float edge[4];
    for (int k = 0; k < 4; ++k) {
        std::uint32_t bits = 0;
        for (int b = 0; b < 4; ++b) {
            const std::size_t at = static_cast<std::size_t>(k * 8 + b * 2);
            const std::optional<int> v = detail::hexByte(hex[at], hex[at + 1]);
            if (!v) return std::nullopt;
            bits |= static_cast<std::uint32_t>(*v) << (8 * b);
        }
        std::memcpy(&edge[k], &bits, sizeof bits);
    }
    return detail::cropOfEdges(edge[0], edge[1], edge[2], edge[3]);
}

ProviderRead readSidecarXmp(const XmpDocument& doc, int version) {
    ProviderRead r;
    r.version = version;
    if (!doc.ok) return r;
    const bool dt = doc.has("darktable:xmp_version");
    r.source = dt ? "darktable" : "xmp";

    // Rating: -1 is "rejected" (darktable and XMP convention). A rejection says nothing about the stars.
    if (const std::optional<int> rating = text::toInt(doc.first("xmp:Rating"))) {
        if (*rating < 0) {
            r.rejected = true;
        } else if (*rating <= 5) {
            r.rating = *rating;
            if (dt) r.rejected = false;  // darktable codes a rejection in the rating: 0..5 means not rejected
        }
    }

    // Color labels: darktable:colorlabels (0..4) and/or xmp:Label (a name).
    r.hasLabels = dt || doc.has("darktable:colorlabels") || doc.has("xmp:Label");
    if (const auto it = doc.props.find("darktable:colorlabels"); it != doc.props.end()) {
        for (const std::string& v : it->second) {
            const std::optional<int> n = text::toInt(v);
            if (n && *n >= 0 && *n <= 4) r.labels |= (1 << *n);
        }
    }
    r.labels |= labelMaskFromName(doc.first("xmp:Label"));

    // Keywords: hierarchical first, then digiKam, then the flat list.
    std::vector<std::string> keywords;
    const auto gather = [&](const char* key, char separator) {
        for (const std::string& v : doc.props.at(key)) keywords.push_back(normalizeKeyword(v, separator));
        r.hasKeywords = true;
    };
    if (doc.has("lr:hierarchicalSubject")) gather("lr:hierarchicalSubject", '|');
    else if (doc.has("digiKam:TagsList")) gather("digiKam:TagsList", '/');
    else if (doc.has("dc:subject")) gather("dc:subject", '|');
    // A darktable sidecar is authoritative on its keywords, even when empty: a keyword removed there
    // must not come back from the image.
    if (dt) r.hasKeywords = true;
    for (const std::string& k : cleaned(keywords))
        if (!isDarktableInternalKeyword(k)) r.keywords.push_back(k);

    r.title = text::nonEmpty(doc.first("dc:title"));
    r.description = text::nonEmpty(doc.first("dc:description"));
    if (const auto it = doc.props.find("dc:creator"); it != doc.props.end()) {
        std::string joined;
        for (const std::string& c : cleaned(it->second)) joined += (joined.empty() ? "" : ", ") + c;
        r.creator = text::nonEmpty(joined);
    }
    r.rights = text::nonEmpty(doc.first("dc:rights"));
    r.name = text::nonEmpty(doc.first("darktable:version_name"));

    // Edited?
    if (dt) {
        const std::string current = doc.first("darktable:history_current_hash");
        if (!current.empty())
            r.edited = current != doc.first("darktable:history_basic_hash") && current != doc.first("darktable:history_auto_hash");
    } else if (doc.has("crs:HasSettings")) {
        const std::string v = text::lowerAscii(doc.first("crs:HasSettings"));
        if (v == "true") r.edited = true;
        else if (v == "false") r.edited = false;
    }

    if (dt) r.crop = darktableCrop(doc);

    r.latitude = parseGps(doc.first("exif:GPSLatitude"));
    r.longitude = parseGps(doc.first("exif:GPSLongitude"));
    if (!r.latitude || !r.longitude) {
        r.latitude.reset();
        r.longitude.reset();
    }
    return r;
}

std::optional<double> cropShare(const CropKept& crop, std::optional<double> frameWidth, std::optional<double> frameHeight) {
    if (!(crop.w > 0) || !(crop.h > 0)) return std::nullopt;
    if (!crop.pixels) return std::min(1.0, crop.w * crop.h);
    if (!frameWidth || !frameHeight || !(*frameWidth > 0) || !(*frameHeight > 0)) return std::nullopt;
    // The processed frame of a program is a few pixels off the one of the file (6012 x 4016 for a 6000 x 4000 raw): a crop that
    // keeps "more than all" keeps all.
    return std::min(1.0, crop.w * crop.h / (*frameWidth * *frameHeight));
}

double cropZoom(double share) { return share > 0 && share <= 1 ? 1.0 / std::sqrt(share) : 1.0; }

ProviderRead readSidecarLightcraft(const XmpDocument& doc, int version) {
    ProviderRead r;
    r.version = version;
    if (!doc.ok) return r;
    if (doc.has("lc:flag")) {
        const std::string flag = text::lowerAscii(text::trim(doc.first("lc:flag")));
        // The flag has three states, one at a time, so "picked" and "rejected" follow from each other.
        if (flag == "pick") {
            r.picked = true;
            r.rejected = false;
        } else if (flag == "none") {
            r.picked = false;
            r.rejected = false;
        } else if (flag == "reject") {
            r.picked = false;
            r.rejected = true;
        }  // another value: not guessed
    }
    if (doc.has("lc:settings")) {
        r.edited = lightcraftEdited(doc.first("lc:settings"));
        r.crop = lightcraftCrop(doc.first("lc:settings"));
    }
    if (r.picked || r.rejected || r.edited || r.crop) r.source = "lightcraft";
    return r;
}

}  // namespace sillage

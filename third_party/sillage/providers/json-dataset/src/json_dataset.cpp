// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/json_dataset.h"

#include <cmath>
#include <cstdint>
#include <exception>
#include <limits>
#include <optional>
#include <utility>

#include <nlohmann/json.hpp>

#include "sillage/datetime.h"

namespace sillage {

namespace {

using json = nlohmann::json;

// The columns the engine understands. Anything else is skipped with a warning.
const char* const kKnownColumns[] = {
    "taken_at", "camera", "lens", "file_type", "focal_length", "focal_length_35mm", "aperture",
    "iso", "shutter_speed_s", "folder_id", "context", "subject", "fingerprint", "rating",
    "rejected", "edited", "edited_any", "picked", "developed", "rating_max", "versions", "color_labels",
    "source", "keywords", "latitude", "longitude", "gps_source", "exposure_program", "picture_style", "file_kind",
    "exposure_compensation", "make", "crop_share", "unreadable"};

bool isKnownColumn(const std::string& name) {
    for (const char* k : kKnownColumns) {
        if (name == k) {
            return true;
        }
    }
    return false;
}

// Readers: one JSON value to one Value<T>
// `col` is null when the column is missing: every row is then Absent.

const json* element(const json* col, std::size_t i) {
    return col != nullptr ? &(*col)[i] : nullptr;
}

Value<double> readDouble(const json* v) {
    if (v == nullptr || v->is_null()) {
        return Value<double>::absent();
    }
    return v->is_number() ? Value<double>::known(v->get<double>()) : Value<double>::unusable();
}

// An integer that fits in 32 bits. A float is accepted when it is a whole number (4.0).
std::optional<std::int32_t> asInt32(const json& v) {
    constexpr std::int64_t kMax = std::numeric_limits<std::int32_t>::max();
    constexpr std::int64_t kMin = std::numeric_limits<std::int32_t>::min();
    if (v.is_number_unsigned()) {
        const std::uint64_t u = v.get<std::uint64_t>();
        if (u > static_cast<std::uint64_t>(kMax)) {
            return std::nullopt;
        }
        return static_cast<std::int32_t>(u);
    }
    if (v.is_number_integer()) {
        const std::int64_t n = v.get<std::int64_t>();
        if (n < kMin || n > kMax) {
            return std::nullopt;
        }
        return static_cast<std::int32_t>(n);
    }
    if (v.is_number_float()) {
        const double d = v.get<double>();
        if (std::floor(d) != d || d < static_cast<double>(kMin) || d > static_cast<double>(kMax)) {
            return std::nullopt;
        }
        return static_cast<std::int32_t>(d);
    }
    return std::nullopt;
}

Value<std::int32_t> readInt32(const json* v) {
    if (v == nullptr || v->is_null()) {
        return Value<std::int32_t>::absent();
    }
    const std::optional<std::int32_t> n = asInt32(*v);
    return n ? Value<std::int32_t>::known(*n) : Value<std::int32_t>::unusable();
}

Value<bool> readBool(const json* v) {
    if (v == nullptr || v->is_null()) {
        return Value<bool>::absent();
    }
    return v->is_boolean() ? Value<bool>::known(v->get<bool>()) : Value<bool>::unusable();
}

// The fingerprint is written in hexadecimal (up to 16 digits).
Value<std::uint64_t> readFingerprint(const json* v) {
    if (v == nullptr || v->is_null()) {
        return Value<std::uint64_t>::absent();
    }
    if (!v->is_string()) {
        return Value<std::uint64_t>::unusable();
    }
    const std::string& s = v->get_ref<const std::string&>();
    if (s.empty() || s.size() > 16) {
        return Value<std::uint64_t>::unusable();
    }
    std::uint64_t n = 0;
    for (const char c : s) {
        int digit = 0;
        if (c >= '0' && c <= '9') {
            digit = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            digit = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            digit = c - 'A' + 10;
        } else {
            return Value<std::uint64_t>::unusable();
        }
        n = n * 16 + static_cast<std::uint64_t>(digit);
    }
    return Value<std::uint64_t>::known(n);
}

Value<std::int64_t> readDateTime(const json* v) {
    if (v == nullptr || v->is_null()) {
        return Value<std::int64_t>::absent();
    }
    if (!v->is_string()) {
        return Value<std::int64_t>::unusable();
    }
    const std::optional<std::int64_t> t = parseLocalDateTime(v->get_ref<const std::string&>());
    return t ? Value<std::int64_t>::known(*t) : Value<std::int64_t>::unusable();
}

// The text a dictionary code stands for, or nothing when the code is not usable.
const std::string* lookup(const json* dict, const json& code) {
    if (dict == nullptr) {
        return nullptr;
    }
    const std::optional<std::int32_t> n = asInt32(code);
    if (!n || *n < 0 || static_cast<std::size_t>(*n) >= dict->size()) {
        return nullptr;
    }
    const json& entry = (*dict)[static_cast<std::size_t>(*n)];
    return entry.is_string() ? &entry.get_ref<const std::string&>() : nullptr;
}

Value<std::string> readDictText(const json* v, const json* dict) {
    if (v == nullptr || v->is_null()) {
        return Value<std::string>::absent();
    }
    const std::string* text = lookup(dict, *v);
    return text != nullptr ? Value<std::string>::known(*text) : Value<std::string>::unusable();
}

// A list of dictionary codes: one bad element makes the whole list unusable.
Value<std::vector<std::string>> readDictList(const json* v, const json* dict) {
    using List = Value<std::vector<std::string>>;
    if (v == nullptr || v->is_null()) {
        return List::absent();
    }
    if (!v->is_array()) {
        return List::unusable();
    }
    std::vector<std::string> items;
    items.reserve(v->size());
    for (const json& code : *v) {
        const std::string* text = lookup(dict, code);
        if (text == nullptr) {
            return List::unusable();
        }
        items.push_back(*text);
    }
    return List::known(std::move(items));
}

// Folder ids are JSON object keys, so they are decimal strings.
std::optional<std::int32_t> parseFolderId(const std::string& key) {
    if (key.empty() || key.size() > 9) {
        return std::nullopt;
    }
    std::int32_t n = 0;
    for (const char c : key) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        n = n * 10 + (c - '0');
    }
    return n;
}

void importInto(std::string_view text, ImportResult& r) {
    const json root = json::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded()) {
        r.error = "not valid JSON";
        return;
    }
    if (!root.is_object()) {
        r.error = "the document must be a JSON object";
        return;
    }
    const auto columnsIt = root.find("columns");
    if (columnsIt == root.end() || !columnsIt->is_object()) {
        r.error = "missing \"columns\" object";
        return;
    }
    const json& columns = *columnsIt;

    std::optional<std::size_t> rows;
    const auto countIt = root.find("count");
    if (countIt != root.end()) {
        if (!countIt->is_number_integer() || countIt->get<std::int64_t>() < 0) {
            r.error = "\"count\" must be a non-negative integer";
            return;
        }
        rows = static_cast<std::size_t>(countIt->get<std::int64_t>());
    }
    for (const auto& item : columns.items()) {
        if (!isKnownColumn(item.key())) {
            r.warnings.push_back("ignored column \"" + item.key() + "\"");
            continue;
        }
        if (!item.value().is_array()) {
            r.error = "column \"" + item.key() + "\" is not an array";
            return;
        }
        if (!rows) {
            rows = item.value().size();
        } else if (item.value().size() != *rows) {
            r.error = "column \"" + item.key() + "\" has " + std::to_string(item.value().size()) +
                      " entries, expected " + std::to_string(*rows);
            return;
        }
    }
    const std::size_t n = rows.value_or(0);

    const auto column = [&columns](const char* name) -> const json* {
        const auto it = columns.find(name);
        return it != columns.end() ? &*it : nullptr;
    };
    const json* dictionaries = nullptr;
    const auto dictsIt = root.find("dictionaries");
    if (dictsIt != root.end()) {
        if (dictsIt->is_object()) {
            dictionaries = &*dictsIt;
        } else {
            r.warnings.push_back("\"dictionaries\" is not an object: every coded value is unusable");
        }
    }
    const auto dictionary = [dictionaries](const char* name) -> const json* {
        if (dictionaries == nullptr) {
            return nullptr;
        }
        const auto it = dictionaries->find(name);
        return it != dictionaries->end() && it->is_array() ? &*it : nullptr;
    };

    const json* cTakenAt = column("taken_at");
    const json* cCamera = column("camera");
    const json* cMake = column("make");
    const json* cLens = column("lens");
    const json* cFileType = column("file_type");
    const json* cContext = column("context");
    const json* cSubject = column("subject");
    const json* cSource = column("source");
    const json* cGpsSource = column("gps_source");
    const json* cExposureProgram = column("exposure_program");
    const json* cPictureStyle = column("picture_style");
    const json* cFileKind = column("file_kind");
    const json* cCompensation = column("exposure_compensation");
    const json* cFocal = column("focal_length");
    const json* cFocal35 = column("focal_length_35mm");
    const json* cCropShare = column("crop_share");
    const json* cAperture = column("aperture");
    const json* cIso = column("iso");
    const json* cShutter = column("shutter_speed_s");
    const json* cLat = column("latitude");
    const json* cLon = column("longitude");
    const json* cFolder = column("folder_id");
    const json* cRating = column("rating");
    const json* cRatingMax = column("rating_max");
    const json* cVersions = column("versions");
    const json* cRejected = column("rejected");
    const json* cEdited = column("edited");
    const json* cEditedAny = column("edited_any");
    const json* cPicked = column("picked");
    const json* cDeveloped = column("developed");
    const json* cUnreadable = column("unreadable");
    const json* cFingerprint = column("fingerprint");
    const json* cKeywords = column("keywords");
    const json* cLabels = column("color_labels");

    const json* dCamera = dictionary("camera");
    const json* dMake = dictionary("make");
    const json* dLens = dictionary("lens");
    const json* dFileType = dictionary("file_type");
    const json* dContext = dictionary("context");
    const json* dSubject = dictionary("subject");
    const json* dSource = dictionary("source");
    const json* dGpsSource = dictionary("gps_source");
    const json* dExposureProgram = dictionary("exposure_program");
    const json* dPictureStyle = dictionary("picture_style");
    const json* dFileKind = dictionary("file_kind");
    const json* dKeyword = dictionary("keyword");
    const json* dLabel = dictionary("color_label");

    DatasetBuilder builder;
    for (std::size_t i = 0; i < n; ++i) {
        Photo p;
        p.takenAt = readDateTime(element(cTakenAt, i));
        p.camera = readDictText(element(cCamera, i), dCamera);
        p.make = readDictText(element(cMake, i), dMake);
        p.lens = readDictText(element(cLens, i), dLens);
        p.fileType = readDictText(element(cFileType, i), dFileType);
        p.context = readDictText(element(cContext, i), dContext);
        p.subject = readDictText(element(cSubject, i), dSubject);
        p.source = readDictText(element(cSource, i), dSource);
        p.gpsSource = readDictText(element(cGpsSource, i), dGpsSource);
        p.exposureProgram = readDictText(element(cExposureProgram, i), dExposureProgram);
        p.pictureStyle = readDictText(element(cPictureStyle, i), dPictureStyle);
        p.fileKind = readDictText(element(cFileKind, i), dFileKind);
        p.exposureCompensation = readDouble(element(cCompensation, i));
        p.focalLength = readDouble(element(cFocal, i));
        p.focalLength35 = readDouble(element(cFocal35, i));
        p.cropShare = readDouble(element(cCropShare, i));
        p.aperture = readDouble(element(cAperture, i));
        p.iso = readDouble(element(cIso, i));
        p.shutterSpeedS = readDouble(element(cShutter, i));
        p.latitude = readDouble(element(cLat, i));
        p.longitude = readDouble(element(cLon, i));
        p.folderId = readInt32(element(cFolder, i));
        p.rating = readInt32(element(cRating, i));
        p.ratingMax = readInt32(element(cRatingMax, i));
        p.versions = readInt32(element(cVersions, i));
        p.rejected = readBool(element(cRejected, i));
        p.edited = readBool(element(cEdited, i));
        p.editedAny = readBool(element(cEditedAny, i));
        p.picked = readBool(element(cPicked, i));
        p.developed = readBool(element(cDeveloped, i));
        p.unreadable = readBool(element(cUnreadable, i));
        p.fingerprint = readFingerprint(element(cFingerprint, i));
        p.keywords = readDictList(element(cKeywords, i), dKeyword);
        p.colorLabels = readDictList(element(cLabels, i), dLabel);
        builder.add(p);
    }

    const auto foldersIt = root.find("folders");
    if (foldersIt != root.end() && foldersIt->is_object()) {
        for (const auto& item : foldersIt->items()) {
            const std::optional<std::int32_t> id = parseFolderId(item.key());
            if (!id || !item.value().is_string()) {
                r.warnings.push_back("ignored folder entry \"" + item.key() + "\"");
                continue;
            }
            builder.setFolderLabel(*id, item.value().get<std::string>());
        }
    }
    r.dataset = builder.build();
}

}  // namespace

ImportResult importDatasetJson(std::string_view text) {
    ImportResult r;
    try {
        importInto(text, r);
    } catch (const std::exception& e) {  // out of memory, mostly: report it, never propagate
        r.dataset.reset();
        r.error = std::string("import failed: ") + e.what();
    }
    return r;
}

}  // namespace sillage

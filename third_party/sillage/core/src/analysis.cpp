// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/analysis.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <map>
#include <tuple>
#include <set>
#include <unordered_map>

#include "sillage/datetime.h"

namespace sillage {

namespace {

// Reading access to one dimension of a dataset, whatever the column behind it.
class DimView {
public:
    DimView(const Dataset& d, Dim dim) : d_(d), dim_(dim) {}

    bool multi() const { return dim_ == Dim::ColorLabel || dim_ == Dim::Keyword || dim_ == Dim::DevelopedIn || dim_ == Dim::EditedIn; }

    State state(std::size_t i) const {
        switch (dim_) {
            case Dim::Camera: return d_.camera.state(i);
            case Dim::Lens: return d_.lens.state(i);
            case Dim::FileType: return d_.fileType.state(i);
            case Dim::Folder: return d_.folderId.state(i);
            case Dim::Context: return d_.context.state(i);
            case Dim::Subject: return d_.subject.state(i);
            case Dim::Year: return d_.year.state(i);
            case Dim::Month: return d_.month.state(i);
            case Dim::Rating: return d_.rating.state(i);
            case Dim::Rejected: return d_.rejected.state(i);
            case Dim::Picked: return d_.picked.state(i);
            case Dim::Edited: return d_.editedAny.state(i);
            case Dim::Developed: return d_.developed.state(i);
            case Dim::Source: return d_.source.state(i);
            case Dim::ColorLabel: return d_.colorLabels.state(i);
            case Dim::Keyword: return d_.keywords.state(i);
            case Dim::DevelopedIn: return d_.developedIn.state(i);
            case Dim::EditedIn: return d_.editedIn.state(i);
            case Dim::ExposureProgram: return d_.exposureProgram.state(i);
            case Dim::PictureStyle: return d_.pictureStyle.state(i);
            case Dim::FileKind: return d_.fileKind.state(i);
            case Dim::LensKind: return d_.lensKind.state(i);
            case Dim::Make: return d_.make.state(i);
            case Dim::Unreadable: return d_.unreadable.state(i);
        }
        return State::Absent;
    }

    // The key of a single-valued dimension at row i (meaningful only when the state is Known):
    // a dictionary code, or the number itself.
    std::int64_t key(std::size_t i) const {
        switch (dim_) {
            case Dim::Camera: return d_.camera.code(i);
            case Dim::Lens: return d_.lens.code(i);
            case Dim::FileType: return d_.fileType.code(i);
            case Dim::Folder: return d_.folderId.value(i);
            case Dim::Context: return d_.context.code(i);
            case Dim::Subject: return d_.subject.code(i);
            case Dim::Year: return d_.year.value(i);
            case Dim::Month: return d_.month.value(i);
            case Dim::Rating: return d_.rating.value(i);
            case Dim::Rejected: return d_.rejected.value(i) ? 1 : 0;
            case Dim::Picked: return d_.picked.value(i) ? 1 : 0;
            case Dim::Edited: return d_.editedAny.value(i) ? 1 : 0;
            case Dim::Developed: return d_.developed.value(i) ? 1 : 0;
            case Dim::Source: return d_.source.code(i);
            case Dim::ExposureProgram: return d_.exposureProgram.code(i);
            case Dim::PictureStyle: return d_.pictureStyle.code(i);
            case Dim::FileKind: return d_.fileKind.code(i);
            case Dim::LensKind: return d_.lensKind.code(i);
            case Dim::Make: return d_.make.code(i);
            case Dim::Unreadable: return d_.unreadable.value(i) ? 1 : 0;
            default: return 0;
        }
    }

    // The keys of a multi-valued dimension at row i (empty unless Known).
    const std::vector<int>& keys(std::size_t i) const {
        switch (dim_) {
            case Dim::ColorLabel: return d_.colorLabels.codes(i);
            case Dim::DevelopedIn: return d_.developedIn.codes(i);
            case Dim::EditedIn: return d_.editedIn.codes(i);
            default: return d_.keywords.codes(i);
        }
    }

    std::string label(std::int64_t k) const {
        switch (dim_) {
            case Dim::Camera: return dictLabel(d_.camera.dictionary(), k);
            case Dim::Lens: return dictLabel(d_.lens.dictionary(), k);
            case Dim::FileType: return dictLabel(d_.fileType.dictionary(), k);
            case Dim::Context: return dictLabel(d_.context.dictionary(), k);
            case Dim::Subject: return dictLabel(d_.subject.dictionary(), k);
            case Dim::Source: return dictLabel(d_.source.dictionary(), k);
            case Dim::ColorLabel: return dictLabel(d_.colorLabels.dictionary(), k);
            case Dim::Keyword: return dictLabel(d_.keywords.dictionary(), k);
            case Dim::DevelopedIn: return dictLabel(d_.developedIn.dictionary(), k);
            case Dim::EditedIn: return dictLabel(d_.editedIn.dictionary(), k);
            case Dim::ExposureProgram: return dictLabel(d_.exposureProgram.dictionary(), k);
            case Dim::PictureStyle: return dictLabel(d_.pictureStyle.dictionary(), k);
            case Dim::FileKind: return dictLabel(d_.fileKind.dictionary(), k);
            case Dim::LensKind: return dictLabel(d_.lensKind.dictionary(), k);
            case Dim::Make: return dictLabel(d_.make.dictionary(), k);
            case Dim::Folder: {
                const auto it = d_.folderLabels.find(static_cast<std::int32_t>(k));
                return it != d_.folderLabels.end() ? it->second : "#" + std::to_string(k);
            }
            case Dim::Rejected:
            case Dim::Picked:
            case Dim::Developed:
            case Dim::Unreadable:
            case Dim::Edited: return k != 0 ? "true" : "false";
            default: return std::to_string(k);  // Year, Month, Rating
        }
    }

    // The keys a label stands for (several folders can share a label, none if it is unknown).
    std::vector<std::int64_t> keysForLabel(const std::string& text) const {
        std::vector<std::int64_t> out;
        switch (dim_) {
            case Dim::Camera: dictKeys(d_.camera.dictionary(), text, out); break;
            case Dim::Lens: dictKeys(d_.lens.dictionary(), text, out); break;
            case Dim::FileType: dictKeys(d_.fileType.dictionary(), text, out); break;
            case Dim::Context: dictKeys(d_.context.dictionary(), text, out); break;
            case Dim::Subject: dictKeys(d_.subject.dictionary(), text, out); break;
            case Dim::Source: dictKeys(d_.source.dictionary(), text, out); break;
            case Dim::ColorLabel: dictKeys(d_.colorLabels.dictionary(), text, out); break;
            case Dim::Keyword: dictKeys(d_.keywords.dictionary(), text, out); break;
            case Dim::DevelopedIn: dictKeys(d_.developedIn.dictionary(), text, out); break;
            case Dim::EditedIn: dictKeys(d_.editedIn.dictionary(), text, out); break;
            case Dim::ExposureProgram: dictKeys(d_.exposureProgram.dictionary(), text, out); break;
            case Dim::PictureStyle: dictKeys(d_.pictureStyle.dictionary(), text, out); break;
            case Dim::FileKind: dictKeys(d_.fileKind.dictionary(), text, out); break;
            case Dim::LensKind: dictKeys(d_.lensKind.dictionary(), text, out); break;
            case Dim::Make: dictKeys(d_.make.dictionary(), text, out); break;
            case Dim::Folder:
                for (const auto& entry : d_.folderLabels) {
                    if (entry.second == text) {
                        out.push_back(entry.first);
                    }
                }
                if (text.size() > 1 && text[0] == '#') {  // a folder without label is named "#<id>"
                    const std::int64_t id = std::atoll(text.c_str() + 1);
                    if (std::to_string(id) == text.substr(1) && d_.folderLabels.count(static_cast<std::int32_t>(id)) == 0) {
                        out.push_back(id);
                    }
                }
                break;
            case Dim::Rejected:
            case Dim::Picked:
            case Dim::Developed:
            case Dim::Unreadable:
            case Dim::Edited:
                if (text == "true") out.push_back(1);
                if (text == "false") out.push_back(0);
                break;
            default: {  // Year, Month, Rating: decimal digits
                char* end = nullptr;
                const long long n = std::strtoll(text.c_str(), &end, 10);
                if (!text.empty() && end != nullptr && *end == '\0') {
                    out.push_back(n);
                }
            }
        }
        return out;
    }

private:
    static std::string dictLabel(const std::vector<std::string>& dict, std::int64_t k) {
        return k >= 0 && static_cast<std::size_t>(k) < dict.size() ? dict[static_cast<std::size_t>(k)]
                                                                   : "#" + std::to_string(k);
    }
    static void dictKeys(const std::vector<std::string>& dict, const std::string& text,
                         std::vector<std::int64_t>& out) {
        for (std::size_t i = 0; i < dict.size(); ++i) {
            if (dict[i] == text) {
                out.push_back(static_cast<std::int64_t>(i));
            }
        }
    }

    const Dataset& d_;
    Dim dim_;
};

const Column<double>& column(const Dataset& d, NumDim dim) {
    switch (dim) {
        case NumDim::FocalLength: return d.focalLength;
        case NumDim::Aperture: return d.aperture;
        case NumDim::Iso: return d.iso;
        case NumDim::ShutterSpeed: return d.shutterSpeedS;
        case NumDim::ExposureCompensation: return d.exposureCompensation;
        case NumDim::FocalLengthEffective: return d.focalEffective;
    }
    return d.focalLength;
}

bool inAnyRange(double v, const std::vector<Range>& ranges) {
    return std::any_of(ranges.begin(), ranges.end(),
                       [v](const Range& r) { return v >= r.min && v <= r.max; });
}

// A camera name list turned into dictionary codes of this dataset.
std::set<std::int64_t> cameraCodes(const Dataset& d, const std::vector<std::string>& names) {
    std::set<std::int64_t> codes;
    const DimView cameras(d, Dim::Camera);
    for (const std::string& n : names) {
        for (const std::int64_t k : cameras.keysForLabel(n)) {
            codes.insert(k);
        }
    }
    return codes;
}

constexpr double kNoLimit = 1e9;

std::vector<Range> buildDefaultRanges(NumDim dim) {
    switch (dim) {
        case NumDim::FocalLength:
        case NumDim::FocalLengthEffective:
            return {{14, 15, "14 mm"},    {15.5, 17, "16 mm"},   {17.5, 19, "18 mm"},
                    {19, 22, "20 mm"},    {23, 25, "24 mm"},     {26, 30, "28 mm"},
                    {33, 37, "35 mm"},    {38, 42, "40 mm"},     {47, 53, "50 mm"},
                    {58, 62, "60 mm"},    {66, 72, "70 mm"},     {83, 90, "85 mm"},
                    {98, 105, "100 mm"},  {130, 140, "135 mm"},  {195, 210, "200 mm"},
                    {290, 310, "300 mm"}};
        case NumDim::Aperture:
            return {{0, 1.9, "< f/2"},     {1.9, 2.9, "f/2-2.8"},   {2.9, 4.1, "f/2.8-4"},
                    {4.1, 5.7, "f/4-5.6"}, {5.7, 8.1, "f/5.6-8"},   {8.1, 11.1, "f/8-11"},
                    {11.1, 16.1, "f/11-16"}, {16.1, kNoLimit, "> f/16"}};
        case NumDim::Iso:
            return {{0, 100, "≤100"},      {101, 200, "125-200"},     {201, 400, "250-400"},
                    {401, 800, "500-800"},      {801, 1600, "1000-1600"},  {1601, 3200, "2000-3200"},
                    {3201, 6400, "4000-6400"},  {6401, kNoLimit, "≥8000"}};
        case NumDim::ShutterSpeed:
            return {{0, 0.001, "≤1/1000"},      {0.001, 0.004, "1/1000-1/250"},
                    {0.004, 0.008, "1/250-1/125"},   {0.008, 0.0167, "1/125-1/60"},
                    {0.0167, 0.033, "1/60-1/30"},    {0.033, 0.125, "1/30-1/8"},
                    {0.125, 1, "1/8-1s"},            {1, kNoLimit, "> 1s"}};
        case NumDim::ExposureCompensation:
            return {{-kNoLimit, -0.84, "<= -1 EV"}, {-0.83, -0.2, "-2/3 to -1/3 EV"}, {-0.19, 0.19, "0 EV"},
                    {0.2, 0.83, "+1/3 to +2/3 EV"}, {0.84, kNoLimit, ">= +1 EV"}};
    }
    return {};
}

}  // namespace

const std::vector<Range>& defaultRanges(NumDim dim) {
    static const std::vector<Range> focal = buildDefaultRanges(NumDim::FocalLength);
    static const std::vector<Range> aperture = buildDefaultRanges(NumDim::Aperture);
    static const std::vector<Range> iso = buildDefaultRanges(NumDim::Iso);
    static const std::vector<Range> shutter = buildDefaultRanges(NumDim::ShutterSpeed);
    static const std::vector<Range> compensation = buildDefaultRanges(NumDim::ExposureCompensation);
    switch (dim) {
        case NumDim::FocalLength:
        case NumDim::FocalLengthEffective: return focal;
        case NumDim::Aperture: return aperture;
        case NumDim::Iso: return iso;
        case NumDim::ShutterSpeed: return shutter;
        case NumDim::ExposureCompensation: return compensation;
    }
    return focal;
}

Selection selectAll(const Dataset& data) {
    Selection all(data.rows());
    for (std::size_t i = 0; i < all.size(); ++i) {
        all[i] = static_cast<std::uint32_t>(i);
    }
    return all;
}

Selection select(const Dataset& data, const Filter& filter) {
    // Everything that depends only on the filter is resolved once, before walking the rows.
    struct CategoryTest {
        DimView view;
        std::set<std::int64_t> keys;
    };
    std::vector<CategoryTest> categoryTests;
    for (const auto& entry : filter.categories) {
        if (entry.second.empty()) {
            continue;  // no choice made in this dimension: no filter
        }
        CategoryTest t{DimView(data, entry.first), {}};
        for (const std::string& label : entry.second) {
            for (const std::int64_t k : t.view.keysForLabel(label)) {
                t.keys.insert(k);
            }
        }
        categoryTests.push_back(std::move(t));  // possibly with no key: then nothing passes
    }
    std::vector<std::pair<const Column<double>*, const std::vector<Range>*>> rangeTests;
    for (const auto& entry : filter.ranges) {
        if (!entry.second.empty()) {
            rangeTests.emplace_back(&column(data, entry.first), &entry.second);
        }
    }
    const std::set<std::int64_t> excluded = cameraCodes(data, filter.excludedCameras);
    const std::set<std::int64_t> owned = cameraCodes(data, filter.ownedCameras);
    const bool hasOwned = !filter.ownedCameras.empty();
    const bool hasPeriod = filter.yearFrom.has_value() || filter.yearTo.has_value();
    const std::set<std::pair<std::int64_t, std::int64_t>> placeSet(filter.placeCells.begin(), filter.placeCells.end());
    const double placeStep = filter.placeStep > 0 ? filter.placeStep : 0.1;

    Selection out;
    for (std::size_t i = 0; i < data.rows(); ++i) {
        bool pass = true;
        for (const CategoryTest& t : categoryTests) {
            if (t.view.state(i) != State::Known) {
                pass = false;
            } else if (t.view.multi()) {
                const std::vector<int>& keys = t.view.keys(i);
                pass = std::any_of(keys.begin(), keys.end(), [&t](int k) { return t.keys.count(k) != 0; });
            } else {
                pass = t.keys.count(t.view.key(i)) != 0;
            }
            if (!pass) {
                break;
            }
        }
        if (pass && data.camera.known(i)) {
            const std::int64_t camera = data.camera.code(i);
            if (excluded.count(camera) != 0 || (hasOwned && owned.count(camera) == 0)) {
                pass = false;
            }
        } else if (pass && hasOwned && filter.dropUnknownCamera) {
            pass = false;
        }
        for (std::size_t r = 0; pass && r < rangeTests.size(); ++r) {
            const Column<double>& col = *rangeTests[r].first;
            pass = col.known(i) && inAnyRange(col.value(i), *rangeTests[r].second);
        }
        if (pass && !placeSet.empty()) {
            pass = data.latitude.known(i) && data.longitude.known(i) &&
                   placeSet.count({static_cast<std::int64_t>(std::floor(data.latitude.value(i) / placeStep)),
                                   static_cast<std::int64_t>(std::floor(data.longitude.value(i) / placeStep))}) != 0;
        }
        if (pass && hasPeriod) {
            pass = data.year.known(i);
            if (pass && filter.yearFrom && data.year.value(i) < *filter.yearFrom) pass = false;
            if (pass && filter.yearTo && data.year.value(i) > *filter.yearTo) pass = false;
        }
        if (pass) {
            out.push_back(static_cast<std::uint32_t>(i));
        }
    }
    return out;
}

Counts countBy(const Dataset& data, const Selection& selection, Dim dim) {
    const DimView view(data, dim);
    Counts result;
    result.total = selection.size();
    std::unordered_map<std::int64_t, std::size_t> perKey;
    for (const std::uint32_t i : selection) {
        const State s = view.state(i);
        if (s == State::Absent) {
            ++result.absent;
        } else if (s == State::Unusable) {
            ++result.unusable;
        } else {
            ++result.known;
            if (view.multi()) {  // once per value; an empty list is known and adds nothing
                for (const int k : view.keys(i)) {
                    ++perKey[k];
                }
            } else {
                ++perKey[view.key(i)];
            }
        }
    }
    result.rows.reserve(perKey.size());
    for (const auto& entry : perKey) {
        result.rows.push_back({view.label(entry.first), entry.second, std::nullopt});
    }
    std::sort(result.rows.begin(), result.rows.end(), [](const CountRow& a, const CountRow& b) {
        return a.count != b.count ? a.count > b.count : a.label < b.label;
    });
    return result;
}

Counts histogram(const Dataset& data, const Selection& selection, NumDim dim,
                 const std::vector<Range>& ranges) {
    const std::vector<Range>& buckets = ranges.empty() ? defaultRanges(dim) : ranges;
    const Column<double>& col = column(data, dim);
    Counts result;
    result.total = selection.size();
    std::vector<std::size_t> perBucket(buckets.size(), 0);
    for (const std::uint32_t i : selection) {
        const State s = col.state(i);
        if (s == State::Absent) {
            ++result.absent;
        } else if (s == State::Unusable) {
            ++result.unusable;
        } else {
            ++result.known;
            const double v = col.value(i);
            std::size_t b = 0;
            while (b < buckets.size() && !(v >= buckets[b].min && v <= buckets[b].max)) ++b;
            if (b < buckets.size()) ++perBucket[b];
            else ++result.outside;
        }
    }
    for (std::size_t b = 0; b < buckets.size(); ++b) {
        if (perBucket[b] > 0) {
            result.rows.push_back({buckets[b].label, perBucket[b], buckets[b]});
        }
    }
    return result;
}

// Measures

namespace {

double medianOf(std::vector<double>& v) {
    std::sort(v.begin(), v.end());
    const std::size_t m = v.size() / 2;
    return v.size() % 2 != 0 ? v[m] : (v[m - 1] + v[m]) / 2.0;
}

Stat medianStat(const Column<double>& col, const Selection& sel) {
    Stat out;
    out.total = sel.size();
    std::vector<double> values;
    for (const std::uint32_t i : sel) {
        if (col.known(i)) {
            values.push_back(col.value(i));
        }
    }
    out.known = values.size();
    if (!values.empty()) {
        out.value = medianOf(values);
    }
    return out;
}

Stat rateStat(const Column<bool>& col, const Selection& sel) {
    Stat out;
    out.total = sel.size();
    std::size_t yes = 0;
    for (const std::uint32_t i : sel) {
        if (col.known(i)) {
            ++out.known;
            yes += col.value(i) ? 1 : 0;
        }
    }
    if (out.known > 0) {
        out.value = static_cast<double>(yes) / static_cast<double>(out.known);
    }
    return out;
}

}  // namespace

Stat measure(const Dataset& data, const Selection& sel, Measure what) {
    switch (what) {
        case Measure::Count: {
            Stat s;
            s.total = s.known = sel.size();
            s.value = static_cast<double>(sel.size());
            return s;
        }
        case Measure::MedianFocalLength: return medianStat(data.focalLength, sel);
        case Measure::MedianAperture: return medianStat(data.aperture, sel);
        case Measure::MedianIso: return medianStat(data.iso, sel);
        case Measure::MedianShutterSpeed: return medianStat(data.shutterSpeedS, sel);
        case Measure::MedianFocalLength35: return medianStat(data.focalLength35, sel);
        case Measure::MedianFocalLengthEffective: return medianStat(data.focalEffective, sel);
        case Measure::MedianFocalLength35Effective: return medianStat(data.focalEffective35, sel);
        case Measure::MedianExposureCompensation: return medianStat(data.exposureCompensation, sel);
        case Measure::AverageRating: {
            Stat s;
            s.total = sel.size();
            double sum = 0;
            for (const std::uint32_t i : sel) {
                if (data.rating.known(i)) {
                    ++s.known;
                    sum += data.rating.value(i);
                }
            }
            if (s.known > 0) {
                s.value = sum / static_cast<double>(s.known);
            }
            return s;
        }
        case Measure::EditedRate: return rateStat(data.editedAny, sel);
        case Measure::RejectedRate: return rateStat(data.rejected, sel);
        case Measure::PickedRate: return rateStat(data.picked, sel);
        case Measure::DevelopedRate: return rateStat(data.developed, sel);
        case Measure::KeywordRate: {
            Stat s;
            s.total = sel.size();
            std::size_t withKeyword = 0;
            for (const std::uint32_t i : sel) {
                if (data.keywords.known(i)) {
                    ++s.known;
                    withKeyword += data.keywords.codes(i).empty() ? 0 : 1;
                }
            }
            if (s.known > 0) {
                s.value = static_cast<double>(withKeyword) / static_cast<double>(s.known);
            }
            return s;
        }
    }
    return {};
}

// Matrix

namespace {

// The label of a photo on one axis, and where it sorts (rank), or nothing when the value is not Known.
struct Placed {
    bool ok = false;
    std::string label;
    double rank = 0;
};

Placed place(const Dataset& d, const Axis& axis, const std::vector<Range>& ranges, std::size_t i) {
    Placed p;
    if (axis.numeric) {
        const Column<double>& col = column(d, axis.num);
        if (!col.known(i)) {
            return p;
        }
        const double v = col.value(i);
        for (std::size_t b = 0; b < ranges.size(); ++b) {
            if (v >= ranges[b].min && v <= ranges[b].max) {
                p.ok = true;
                p.label = ranges[b].label;
                p.rank = static_cast<double>(b);
                break;
            }
        }
        return p;  // a known value outside every bucket is not classifiable
    }
    const DimView view(d, axis.dim);
    if (view.state(i) != State::Known) {
        return p;
    }
    const std::int64_t k = view.key(i);
    p.ok = true;
    p.label = view.label(k);
    p.rank = static_cast<double>(k);
    return p;
}

bool numericOrder(const Axis& a) {
    return !a.numeric && (a.dim == Dim::Year || a.dim == Dim::Month || a.dim == Dim::Rating);
}

}  // namespace

Matrix crossTab(const Dataset& data, const Selection& sel, const Axis& rows, const Axis& cols,
                Measure what) {
    Matrix m;
    for (const Axis* a : {&rows, &cols}) {
        if (!a->numeric && (a->dim == Dim::Keyword || a->dim == Dim::ColorLabel || a->dim == Dim::DevelopedIn || a->dim == Dim::EditedIn)) {
            m.error = "keyword and color label cannot be a matrix axis";
            return m;
        }
    }
    const std::vector<Range> rowRanges =
        rows.numeric ? (rows.ranges.empty() ? defaultRanges(rows.num) : rows.ranges) : std::vector<Range>{};
    const std::vector<Range> colRanges =
        cols.numeric ? (cols.ranges.empty() ? defaultRanges(cols.num) : cols.ranges) : std::vector<Range>{};

    struct Key {
        double rank;
        std::string label;
        bool operator<(const Key& o) const { return rank != o.rank ? rank < o.rank : label < o.label; }
    };
    std::map<std::string, Key> rowKeys, colKeys;
    std::map<std::pair<std::string, std::string>, Selection> perCell;
    for (const std::uint32_t i : sel) {
        const Placed r = place(data, rows, rowRanges, i);
        const Placed c = place(data, cols, colRanges, i);
        if (!r.ok || !c.ok) {
            ++m.unclassified;
            continue;
        }
        ++m.classified;
        rowKeys.emplace(r.label, Key{r.rank, r.label});
        colKeys.emplace(c.label, Key{c.rank, c.label});
        perCell[{r.label, c.label}].push_back(i);
    }
    const auto order = [](const std::map<std::string, Key>& keys, bool byRank) {
        std::vector<Key> v;
        for (const auto& e : keys) {
            v.push_back(e.second);
        }
        if (byRank) {
            std::sort(v.begin(), v.end());
        } else {
            std::sort(v.begin(), v.end(), [](const Key& a, const Key& b) { return a.label < b.label; });
        }
        return v;
    };
    // Rank orders buckets and the integer dimensions; for text dictionaries it is only an arbitrary
    // code, so those are put in label order.
    const std::vector<Key> rk = order(rowKeys, rows.numeric || numericOrder(rows));
    const std::vector<Key> ck = order(colKeys, cols.numeric || numericOrder(cols));
    for (const Key& k : rk) m.rowLabels.push_back(k.label);
    for (const Key& k : ck) m.colLabels.push_back(k.label);
    m.cells.resize(rk.size() * ck.size());
    for (std::size_t r = 0; r < rk.size(); ++r) {
        for (std::size_t c = 0; c < ck.size(); ++c) {
            const auto it = perCell.find({rk[r].label, ck[c].label});
            if (it == perCell.end()) {
                continue;
            }
            Cell& cell = m.cells[r * ck.size() + c];
            cell.photos = it->second.size();
            cell.stat = measure(data, it->second, what);
        }
    }
    return m;
}

// Group summary

namespace {

std::vector<CountRow> head(std::vector<CountRow> rows, std::size_t n) {
    if (rows.size() > n) {
        rows.resize(n);
    }
    return rows;
}

std::vector<CountRow> topWholeFocalLengths(const Dataset& d, const Selection& sel, std::size_t n) {
    std::map<long long, std::size_t> perMm;
    for (const std::uint32_t i : sel) {
        if (d.focalLength.known(i)) {
            ++perMm[std::llround(d.focalLength.value(i))];
        }
    }
    std::vector<std::pair<long long, std::size_t>> v(perMm.begin(), perMm.end());
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::vector<CountRow> out;
    for (std::size_t k = 0; k < v.size() && k < n; ++k) {
        CountRow row;
        row.label = std::to_string(v[k].first) + " mm";
        row.count = v[k].second;
        row.range = Range{static_cast<double>(v[k].first) - 0.5, static_cast<double>(v[k].first) + 0.5, row.label};
        out.push_back(row);
    }
    return out;
}

}  // namespace

Summary summarize(const Dataset& data, const Selection& sel) {
    Summary s;
    s.photos = sel.size();
    s.focalLength = measure(data, sel, Measure::MedianFocalLength);
    s.aperture = measure(data, sel, Measure::MedianAperture);
    s.iso = measure(data, sel, Measure::MedianIso);
    s.shutterSpeed = measure(data, sel, Measure::MedianShutterSpeed);
    s.rating = measure(data, sel, Measure::AverageRating);
    s.edited = measure(data, sel, Measure::EditedRate);
    s.rejected = measure(data, sel, Measure::RejectedRate);
    s.picked = measure(data, sel, Measure::PickedRate);
    s.keyword = measure(data, sel, Measure::KeywordRate);
    s.topFocalLengths = topWholeFocalLengths(data, sel, 3);
    s.topLenses = head(countBy(data, sel, Dim::Lens).rows, 3);
    s.topKeywords = head(countBy(data, sel, Dim::Keyword).rows, 3);
    s.topSources = head(countBy(data, sel, Dim::Source).rows, 3);
    s.topColorLabels = head(countBy(data, sel, Dim::ColorLabel).rows, 3);
    return s;
}

// The photographer's profile

namespace {

std::vector<CountRow> topWholeFocalLengths35(const Dataset& d, const Selection& sel, std::size_t n) {
    std::map<long long, std::size_t> perMm;
    for (const std::uint32_t i : sel) {
        if (d.focalLength35.known(i)) {
            ++perMm[std::llround(d.focalLength35.value(i))];
        }
    }
    std::vector<std::pair<long long, std::size_t>> v(perMm.begin(), perMm.end());
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::vector<CountRow> out;
    for (std::size_t k = 0; k < v.size() && k < n; ++k) {
        CountRow row;
        row.label = std::to_string(v[k].first) + " mm";
        row.count = v[k].second;
        row.range = Range{static_cast<double>(v[k].first) - 0.5, static_cast<double>(v[k].first) + 0.5, row.label};
        out.push_back(row);
    }
    return out;
}

// Buckets that hold nothing say nothing: a profile shows where the photographer is, not where they never go.
Counts withoutEmptyBuckets(Counts c) {
    c.rows.erase(std::remove_if(c.rows.begin(), c.rows.end(), [](const CountRow& r) { return r.count == 0; }),
                 c.rows.end());
    return c;
}

// The cameras with the most shots, each with its most used picture styles. A style is only worth reading next to
// its camera: "Standard" does not mean the same on two makes.
std::vector<CameraStyles> stylesOfCameras(const Dataset& d, const Selection& shots, std::size_t cameras) {
    std::map<int, std::map<int, std::size_t>> perCamera;  // camera code -> style code -> shots
    std::map<int, std::size_t> total;
    for (const std::uint32_t i : shots) {
        if (!d.camera.known(i)) continue;
        ++total[d.camera.code(i)];
        if (d.pictureStyle.known(i)) ++perCamera[d.camera.code(i)][d.pictureStyle.code(i)];
    }
    std::vector<std::pair<int, std::size_t>> order(total.begin(), total.end());
    std::stable_sort(order.begin(), order.end(), [&d](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : d.camera.dictionary()[static_cast<std::size_t>(a.first)] <
                                                               d.camera.dictionary()[static_cast<std::size_t>(b.first)];
    });
    std::vector<CameraStyles> out;
    for (std::size_t k = 0; k < order.size() && k < cameras; ++k) {
        CameraStyles cs;
        cs.camera = d.camera.dictionary()[static_cast<std::size_t>(order[k].first)];
        cs.shots = order[k].second;
        std::vector<std::pair<int, std::size_t>> styles(perCamera[order[k].first].begin(), perCamera[order[k].first].end());
        std::stable_sort(styles.begin(), styles.end(), [&d](const auto& a, const auto& b) {
            return a.second != b.second ? a.second > b.second : d.pictureStyle.dictionary()[static_cast<std::size_t>(a.first)] <
                                                                   d.pictureStyle.dictionary()[static_cast<std::size_t>(b.first)];
        });
        for (std::size_t s = 0; s < styles.size() && s < 3; ++s) {
            CountRow row;
            row.label = d.pictureStyle.dictionary()[static_cast<std::size_t>(styles[s].first)];
            row.count = styles[s].second;
            cs.styles.push_back(row);
        }
        out.push_back(std::move(cs));
    }
    return out;
}

const char* const kWeekdays[7] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};

Counts calendarCounts(const std::vector<std::string>& labels, const std::vector<std::size_t>& counts, std::size_t total,
                      std::size_t known, std::size_t absent, std::size_t unusable, bool keepEmpty) {
    Counts c;
    c.total = total;
    c.known = known;
    c.absent = absent;
    c.unusable = unusable;
    for (std::size_t k = 0; k < labels.size(); ++k) {
        if (keepEmpty || counts[k] > 0) {
            CountRow row;
            row.label = labels[k];
            row.count = counts[k];
            c.rows.push_back(row);
        }
    }
    return c;
}

// Rhythm of the shots: years, calendar months, weekdays and hours, and the days the photographer shot on.
void fillRhythm(const Dataset& d, const Selection& shots, Profile& p) {
    std::map<int, std::size_t> perYear;
    std::vector<std::size_t> perMonth(12, 0), perWeekday(7, 0), perHour(24, 0);
    std::map<std::int64_t, std::size_t> perDay;
    std::size_t known = 0, absent = 0, unusable = 0;
    for (const std::uint32_t i : shots) {
        if (!d.takenAt.known(i)) {
            ++(d.takenAt.state(i) == State::Unusable ? unusable : absent);
            continue;
        }
        ++known;
        const std::int64_t seconds = d.takenAt.value(i);
        const std::int64_t day = seconds >= 0 ? seconds / 86400 : -((-seconds + 86399) / 86400);
        const CivilTime t = civilFromLocalSeconds(seconds);
        ++perYear[t.year];
        ++perMonth[static_cast<std::size_t>(t.month - 1)];
        ++perWeekday[static_cast<std::size_t>(((day + 3) % 7 + 7) % 7)];  // 1970-01-01 was a Thursday; Monday is 0
        ++perHour[static_cast<std::size_t>(t.hour)];
        ++perDay[day];
    }
    std::vector<std::string> labels;
    std::vector<std::size_t> counts;
    for (const auto& y : perYear) {
        labels.push_back(std::to_string(y.first));
        counts.push_back(y.second);
    }
    p.byYear = calendarCounts(labels, counts, shots.size(), known, absent, unusable, false);
    labels.clear();
    for (int m = 1; m <= 12; ++m) labels.push_back(std::to_string(m));
    p.byMonth = calendarCounts(labels, perMonth, shots.size(), known, absent, unusable, true);
    labels.assign(kWeekdays, kWeekdays + 7);
    p.byWeekday = calendarCounts(labels, perWeekday, shots.size(), known, absent, unusable, true);
    labels.clear();
    for (int h = 0; h < 24; ++h) labels.push_back((h < 10 ? "0" : "") + std::to_string(h));
    p.byHour = calendarCounts(labels, perHour, shots.size(), known, absent, unusable, true);
    p.activeDays = perDay.size();
    p.shotsPerActiveDay.total = shots.size();
    p.shotsPerActiveDay.known = known;
    if (!perDay.empty()) {
        std::vector<double> v;
        for (const auto& day : perDay) v.push_back(static_cast<double>(day.second));
        p.shotsPerActiveDay.value = medianOf(v);
    }
}

// How concentrated the focal lengths are, in 35 mm equivalent whole millimetres.
void fillConcentration(const Dataset& d, const Selection& shots, Profile& p) {
    std::map<long long, std::size_t> perMm;
    std::size_t known = 0;
    for (const std::uint32_t i : shots) {
        if (d.focalLength35.known(i)) {
            ++perMm[std::llround(d.focalLength35.value(i))];
            ++known;
            p.focalComputed += d.focalBasis.value(i) == 1 ? 1 : 0;
            p.focalEstimated += d.focalBasis.value(i) == 2 ? 1 : 0;
        }
    }
    p.topFocalShare.total = shots.size();
    p.topFocalShare.known = known;
    if (known == 0) return;
    std::vector<std::size_t> v;
    for (const auto& e : perMm) v.push_back(e.second);
    std::sort(v.begin(), v.end(), std::greater<std::size_t>());
    std::size_t top = 0;
    for (std::size_t k = 0; k < v.size() && k < 3; ++k) top += v[k];
    p.topFocalShare.value = static_cast<double>(top) / static_cast<double>(known);
    for (const std::size_t c : v) {
        if (static_cast<double>(c) >= 0.02 * static_cast<double>(known)) ++p.focalLengthsUsed;
    }
}

// Each camera or lens with its number of shots and the first and last year it appears in.
std::vector<GearSpan> gearSpans(const Dataset& d, const Selection& shots, const DictColumn& gear, std::size_t most) {
    struct Acc {
        std::size_t shots = 0;
        int first = 0, last = 0;
    };
    std::map<int, Acc> acc;
    for (const std::uint32_t i : shots) {
        if (!gear.known(i)) continue;
        Acc& a = acc[gear.code(i)];
        ++a.shots;
        if (d.year.known(i)) {
            const int y = d.year.value(i);
            a.first = a.first == 0 ? y : std::min(a.first, y);
            a.last = std::max(a.last, y);
        }
    }
    std::vector<std::pair<int, Acc>> order(acc.begin(), acc.end());
    std::stable_sort(order.begin(), order.end(), [&gear](const auto& a, const auto& b) {
        return a.second.shots != b.second.shots ? a.second.shots > b.second.shots
                                                : gear.dictionary()[static_cast<std::size_t>(a.first)] <
                                                      gear.dictionary()[static_cast<std::size_t>(b.first)];
    });
    std::vector<GearSpan> out;
    for (std::size_t k = 0; k < order.size() && k < most; ++k) {
        out.push_back({gear.dictionary()[static_cast<std::size_t>(order[k].first)], order[k].second.shots,
                       order[k].second.first, order[k].second.last});
    }
    return out;
}

// The whole millimetres most used among some focal lengths, most used first (ties: the shorter first).
std::vector<CountRow> topWholeMm(const std::vector<double>& focals, std::size_t n) {
    std::map<long long, std::size_t> perMm;
    for (const double v : focals) ++perMm[std::llround(v)];
    std::vector<std::pair<long long, std::size_t>> mm(perMm.begin(), perMm.end());
    std::stable_sort(mm.begin(), mm.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::vector<CountRow> out;
    for (std::size_t j = 0; j < mm.size() && j < n; ++j) {
        const std::string label = std::to_string(mm[j].first) + " mm";
        out.push_back({label, mm[j].second, Range{static_cast<double>(mm[j].first) - 0.5, static_cast<double>(mm[j].first) + 0.5, label}});
    }
    return out;
}

// The focal lengths (35 mm equivalent) each lens or camera was used at, the gear with most shots first.
std::vector<FocalUsage> focalUsage(const Dataset& d, const Selection& shots, const DictColumn& gear, std::size_t most) {
    struct Acc {
        std::size_t shots = 0, computed = 0, estimated = 0;
        std::vector<double> focals;
    };
    std::map<int, Acc> acc;
    for (const std::uint32_t i : shots) {
        if (!gear.known(i)) continue;
        Acc& a = acc[gear.code(i)];
        ++a.shots;
        if (d.focalLength35.known(i) && d.focalLength35.value(i) > 0) {
            a.focals.push_back(d.focalLength35.value(i));
            a.computed += d.focalBasis.value(i) == 1 ? 1 : 0;
            a.estimated += d.focalBasis.value(i) == 2 ? 1 : 0;
        }
    }
    std::vector<std::pair<int, Acc>> order(acc.begin(), acc.end());
    std::stable_sort(order.begin(), order.end(), [&gear](const auto& a, const auto& b) {
        return a.second.shots != b.second.shots ? a.second.shots > b.second.shots
                                                : gear.dictionary()[static_cast<std::size_t>(a.first)] <
                                                      gear.dictionary()[static_cast<std::size_t>(b.first)];
    });
    std::vector<FocalUsage> out;
    for (std::size_t k = 0; k < order.size() && k < most; ++k) {
        std::vector<double>& f = order[k].second.focals;
        FocalUsage u;
        u.label = gear.dictionary()[static_cast<std::size_t>(order[k].first)];
        u.shots = order[k].second.shots;
        u.known = f.size();
        u.computed = order[k].second.computed;
        u.estimated = order[k].second.estimated;
        u.ranges.total = u.shots;
        u.ranges.known = u.known;
        u.ranges.absent = u.shots - u.known;
        if (!f.empty()) {
            const auto [lo, hi] = std::minmax_element(f.begin(), f.end());
            u.lowest = *lo;
            u.highest = *hi;
            u.top = topWholeMm(f, 5);
            const std::vector<Range>& buckets = defaultRanges(NumDim::FocalLength);
            std::vector<std::size_t> n(buckets.size(), 0);
            for (const double v : f) {
                const auto b = std::find_if(buckets.begin(), buckets.end(), [v](const Range& r) { return v >= r.min && v <= r.max; });
                if (b == buckets.end()) ++u.ranges.outside;
                else ++n[static_cast<std::size_t>(b - buckets.begin())];
            }
            for (std::size_t b = 0; b < buckets.size(); ++b)
                if (n[b] > 0) u.ranges.rows.push_back({buckets[b].label, n[b], buckets[b]});
            u.median = medianOf(f);
        }
        out.push_back(std::move(u));
    }
    return out;
}

// Which focal lengths each camera is used at with each lens, make by make. Shots without a camera or a lens say nothing here.
std::vector<FocalPairing> focalPairings(const Dataset& d, const Selection& shots, std::size_t makes, std::size_t pairsPerMake) {
    struct Key {
        std::string make, camera, lens;
        bool operator<(const Key& o) const { return std::tie(make, camera, lens) < std::tie(o.make, o.camera, o.lens); }
    };
    struct Acc {
        std::size_t shots = 0, computed = 0, estimated = 0;
        std::vector<double> focals;
    };
    std::map<Key, Acc> acc;
    std::map<std::string, std::size_t> makeShots;
    std::map<std::pair<std::string, std::string>, std::size_t> cameraShots;
    for (const std::uint32_t i : shots) {
        if (!d.camera.known(i) || !d.lens.known(i)) continue;
        Key k{d.make.known(i) ? d.make.text(i) : std::string(), d.camera.text(i), d.lens.text(i)};
        Acc& a = acc[k];
        ++a.shots;
        ++makeShots[k.make];
        ++cameraShots[{k.make, k.camera}];
        if (d.focalLength35.known(i) && d.focalLength35.value(i) > 0) {
            a.focals.push_back(d.focalLength35.value(i));
            a.computed += d.focalBasis.value(i) == 1 ? 1 : 0;
            a.estimated += d.focalBasis.value(i) == 2 ? 1 : 0;
        }
    }
    std::vector<std::pair<std::string, std::size_t>> order(makeShots.begin(), makeShots.end());
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    if (order.size() > makes) order.resize(makes);
    std::vector<FocalPairing> out;
    for (const auto& m : order) {
        std::vector<std::pair<const Key*, Acc*>> pairs;
        for (auto& e : acc)
            if (e.first.make == m.first) pairs.push_back({&e.first, &e.second});
        std::stable_sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) { return a.second->shots > b.second->shots; });
        if (pairs.size() > pairsPerMake) pairs.resize(pairsPerMake);
        std::stable_sort(pairs.begin(), pairs.end(), [&](const auto& a, const auto& b) {
            const std::size_t ca = cameraShots[{m.first, a.first->camera}], cb = cameraShots[{m.first, b.first->camera}];
            return ca != cb ? ca > cb : a.first->camera < b.first->camera;
        });
        for (const auto& pr : pairs) {
            FocalPairing f;
            f.make = pr.first->make;
            f.camera = pr.first->camera;
            f.lens = pr.first->lens;
            f.shots = pr.second->shots;
            f.known = pr.second->focals.size();
            f.computed = pr.second->computed;
            f.estimated = pr.second->estimated;
            if (!pr.second->focals.empty()) {
                const auto [lo, hi] = std::minmax_element(pr.second->focals.begin(), pr.second->focals.end());
                f.lowest = *lo;
                f.highest = *hi;
                f.top = topWholeMm(pr.second->focals, 3);
                f.median = medianOf(pr.second->focals);
            }
            out.push_back(std::move(f));
        }
    }
    return out;
}

// Below this many shots a figure is not stated: a share on a handful of photos is an anecdote.
constexpr std::size_t kMinObserved = 30;

double ratio(std::size_t part, std::size_t whole) { return static_cast<double>(part) / static_cast<double>(whole); }

// The figures of `Observation`, each from the counts the profile already holds or from one pass over the shots.
void fillObservations(const Dataset& d, const Selection& shots, Profile& p) {
    const auto add = [&p](const char* kind, std::string subject, double value, double share, double expected, std::size_t n) {
        p.observations.push_back({kind, std::move(subject), value, share, expected, n});
    };

    // The aperture most often used, at the precision the camera writes (tenths of an f-number).
    const Column<double>& aperture = column(d, NumDim::Aperture);
    std::map<long long, std::size_t> perAperture;
    std::size_t withAperture = 0;
    for (const std::uint32_t i : shots) {
        if (!aperture.known(i)) continue;
        ++perAperture[std::llround(aperture.value(i) * 10)];
        ++withAperture;
    }
    if (withAperture >= kMinObserved) {
        const auto top = std::max_element(perAperture.begin(), perAperture.end(),
                                          [](const auto& a, const auto& b) { return a.second < b.second; });
        add("aperture", {}, static_cast<double>(top->first) / 10, ratio(top->second, withAperture), 0, withAperture);
    }

    // The zoom with most shots, and how many of them sit at the two ends of the range it was used at.
    std::map<int, std::vector<double>> perZoom;
    for (const std::uint32_t i : shots) {
        if (d.lens.known(i) && d.lensKind.known(i) && d.lensKind.text(i) == "zoom" && d.focalLength.known(i) && d.focalLength.value(i) > 0)
            perZoom[d.lens.code(i)].push_back(d.focalLength.value(i));
    }
    const auto zoom = std::max_element(perZoom.begin(), perZoom.end(), [](const auto& a, const auto& b) { return a.second.size() < b.second.size(); });
    if (zoom != perZoom.end() && zoom->second.size() >= kMinObserved) {
        const auto [lo, hi] = std::minmax_element(zoom->second.begin(), zoom->second.end());
        const double span = std::log(*hi / *lo);  // positive: a lens is a zoom only when its range is wider than the ratio
        std::size_t ends = 0;
        for (const double f : zoom->second) {
            const double t = std::log(f / *lo) / span;
            if (t <= 0.15 || t >= 0.85) ++ends;
        }
        add("zoom_ends", d.lens.dictionary()[static_cast<std::size_t>(zoom->first)], 0, ratio(ends, zoom->second.size()), 0.30, zoom->second.size());
    }

    // The three months in a row with most shots (the year wraps), and the share of Saturdays and Sundays.
    if (p.byMonth.known >= kMinObserved && p.byMonth.rows.size() == 12) {
        std::size_t best = 0, first = 0;
        for (std::size_t m = 0; m < 12; ++m) {
            const std::size_t inside = p.byMonth.rows[m].count + p.byMonth.rows[(m + 1) % 12].count + p.byMonth.rows[(m + 2) % 12].count;
            if (inside > best) {
                best = inside;
                first = m;
            }
        }
        add("season", {}, static_cast<double>(first + 1), ratio(best, p.byMonth.known), 0.25, p.byMonth.known);
    }
    if (p.byWeekday.known >= kMinObserved && p.byWeekday.rows.size() == 7)
        add("weekend", {}, 0, ratio(p.byWeekday.rows[5].count + p.byWeekday.rows[6].count, p.byWeekday.known), 2.0 / 7.0, p.byWeekday.known);

    // The camera with most shots, and how many cameras hold at least 5% of them.
    const Counts cameras = countBy(d, shots, Dim::Camera);
    if (cameras.known >= kMinObserved && !cameras.rows.empty()) {
        std::size_t holding = 0;
        for (const CountRow& r : cameras.rows) {
            if (static_cast<double>(r.count) >= 0.05 * static_cast<double>(cameras.known)) ++holding;
        }
        add("main_camera", cameras.rows[0].label, static_cast<double>(holding), ratio(cameras.rows[0].count, cameras.known), 0, cameras.known);
    }
}

}  // namespace

Profile profile(const Dataset& data, const Selection& sel) {
    Profile p;
    p.photos = sel.size();
    Selection shots;
    shots.reserve(sel.size());
    for (const std::uint32_t i : sel) {
        const bool twin = data.fileKind.known(i) && (data.fileKind.text(i) == "jpeg_of_pair" || data.fileKind.text(i) == "derived");
        if (!twin) shots.push_back(i);
    }
    p.shots = shots.size();
    p.edited = measure(data, shots, Measure::EditedRate);
    p.rejected = measure(data, shots, Measure::RejectedRate);
    p.picked = measure(data, shots, Measure::PickedRate);
    p.developed = measure(data, shots, Measure::DevelopedRate);
    p.rating = measure(data, shots, Measure::AverageRating);
    p.focalLength = measure(data, shots, Measure::MedianFocalLength);
    p.focalLength35 = measure(data, shots, Measure::MedianFocalLength35);
    p.focalLengthEffective = measure(data, shots, Measure::MedianFocalLengthEffective);
    p.focalLength35Effective = measure(data, shots, Measure::MedianFocalLength35Effective);
    for (const std::uint32_t i : shots) {
        if (!data.cropShare.known(i)) continue;
        ++p.cropKnown;
        p.cropped += data.cropShare.value(i) < 1 ? 1 : 0;
    }
    p.aperture = measure(data, shots, Measure::MedianAperture);
    p.shutterSpeed = measure(data, shots, Measure::MedianShutterSpeed);
    p.iso = measure(data, shots, Measure::MedianIso);
    p.exposureCompensation = measure(data, shots, Measure::MedianExposureCompensation);
    p.topFocalLengths35 = topWholeFocalLengths35(data, shots, 5);
    p.focalLengths = withoutEmptyBuckets(histogram(data, shots, NumDim::FocalLength));
    p.focalLengthsEffective = withoutEmptyBuckets(histogram(data, shots, NumDim::FocalLengthEffective));
    p.apertures = withoutEmptyBuckets(histogram(data, shots, NumDim::Aperture));
    p.shutterSpeeds = withoutEmptyBuckets(histogram(data, shots, NumDim::ShutterSpeed));
    p.isos = withoutEmptyBuckets(histogram(data, shots, NumDim::Iso));
    p.compensations = withoutEmptyBuckets(histogram(data, shots, NumDim::ExposureCompensation));
    p.exposureProgram = countBy(data, shots, Dim::ExposureProgram);
    p.lensKind = countBy(data, shots, Dim::LensKind);
    p.fileKind = countBy(data, shots, Dim::FileKind);
    p.pictureStyle = countBy(data, shots, Dim::PictureStyle);
    p.stylesByCamera = stylesOfCameras(data, shots, 6);
    fillRhythm(data, shots, p);
    fillConcentration(data, shots, p);
    p.cameras = gearSpans(data, shots, data.camera, 8);
    p.makes = gearSpans(data, shots, data.make, 8);
    p.lenses = gearSpans(data, shots, data.lens, 8);
    p.focalByLens = focalUsage(data, shots, data.lens, 8);
    p.focalByCamera = focalUsage(data, shots, data.camera, 8);
    p.focalByMake = focalPairings(data, shots, 8, 12);
    p.contexts = countBy(data, shots, Dim::Context);
    p.subjects = countBy(data, shots, Dim::Subject);
    fillObservations(data, shots, p);
    return p;
}

namespace {
// A median that moved: both sides known on enough shots, and the two values differ.
void medianChange(std::vector<ProfileChange>& out, const char* kind, const Stat& before, const Stat& after) {
    if (!before.value || !after.value || before.known < kMinObserved || after.known < kMinObserved || *before.value == *after.value) return;
    out.push_back({kind, *before.value, *after.value, {}, {}, before.known, after.known});
}

// The most used item changed: it stands on enough shots on each side, and it is not the same one.
void leaderChange(std::vector<ProfileChange>& out, const char* kind, const std::string& before, std::size_t shotsBefore,
                  const std::string& after, std::size_t shotsAfter) {
    if (before.empty() || after.empty() || before == after || shotsBefore < kMinObserved || shotsAfter < kMinObserved) return;
    out.push_back({kind, 0, 0, before, after, shotsBefore, shotsAfter});
}

std::string leader(const Counts& c) { return c.rows.empty() ? std::string() : c.rows.front().label; }
std::size_t leaderShots(const Counts& c) { return c.rows.empty() ? 0 : c.rows.front().count; }
}  // namespace

std::vector<ProfileChange> compareProfiles(const Profile& before, const Profile& after) {
    std::vector<ProfileChange> out;
    medianChange(out, "focal_length", before.focalLength35, after.focalLength35);
    medianChange(out, "aperture", before.aperture, after.aperture);
    medianChange(out, "iso", before.iso, after.iso);
    if (!before.cameras.empty() && !after.cameras.empty())
        leaderChange(out, "main_camera", before.cameras.front().label, before.cameras.front().shots, after.cameras.front().label, after.cameras.front().shots);
    if (!before.lenses.empty() && !after.lenses.empty())
        leaderChange(out, "main_lens", before.lenses.front().label, before.lenses.front().shots, after.lenses.front().label, after.lenses.front().shots);
    leaderChange(out, "exposure_mode", leader(before.exposureProgram), leaderShots(before.exposureProgram), leader(after.exposureProgram),
                 leaderShots(after.exposureProgram));
    if (before.edited.value && after.edited.value && before.edited.known >= kMinObserved && after.edited.known >= kMinObserved &&
        std::fabs(*before.edited.value - *after.edited.value) >= 0.05)
        out.push_back({"edited", *before.edited.value, *after.edited.value, {}, {}, before.edited.known, after.edited.known});
    // "Developed" and "edited" are two states and two figures: a photo can be developed and not touched.
    if (before.developed.value && after.developed.value && before.developed.known >= kMinObserved && after.developed.known >= kMinObserved &&
        std::fabs(*before.developed.value - *after.developed.value) >= 0.05)
        out.push_back({"developed", *before.developed.value, *after.developed.value, {}, {}, before.developed.known, after.developed.known});
    return out;
}

ProfilesByContext profilesByContext(const Dataset& data, const Selection& sel) {
    ProfilesByContext out;
    out.all = profile(data, sel);
    std::map<int, Selection> rowsOf;
    for (const std::uint32_t i : sel) {
        switch (data.context.state(i)) {
            case State::Known:
                ++out.withContext;
                rowsOf[data.context.code(i)].push_back(i);
                break;
            case State::Absent: ++out.withoutContext; break;
            case State::Unusable: ++out.unreadableContext; break;
        }
        if (data.keywordRules && data.keywordAmbiguous.known(i) && data.keywordAmbiguous.value(i)) ++out.ambiguous;   // the column exists only with rules
    }
    for (const auto& [code, rows] : rowsOf) {
        // A selection and its parts are both in dataset order, so the rest is what the two have not in common.
        Selection rest;
        std::set_difference(sel.begin(), sel.end(), rows.begin(), rows.end(), std::back_inserter(rest));
        ContextProfile c;
        c.context = data.context.dictionary()[static_cast<std::size_t>(code)];
        c.profile = profile(data, rows);
        c.againstRest = compareProfiles(profile(data, rest), c.profile);
        out.contexts.push_back(std::move(c));
    }
    std::sort(out.contexts.begin(), out.contexts.end(), [](const ContextProfile& a, const ContextProfile& b) {
        return a.profile.shots != b.profile.shots ? a.profile.shots > b.profile.shots : a.context < b.context;
    });
    return out;
}

Quality quality(const Dataset& data, const Selection& sel) {
    // One entry per field: its name, its group and how to read its state on a row. The order is part of
    // the contract (a report is compared from one day to the next).
    struct Probe {
        const char* field;
        const char* group;
        std::function<State(std::size_t)> state;
    };
    const Dataset& d = data;
    const std::vector<Probe> probes = {
        {"taken_at", "shooting", [&d](std::size_t i) { return d.takenAt.state(i); }},
        {"camera", "shooting", [&d](std::size_t i) { return d.camera.state(i); }},
        {"lens", "shooting", [&d](std::size_t i) { return d.lens.state(i); }},
        {"focal_length", "shooting", [&d](std::size_t i) { return d.focalLength.state(i); }},
        {"aperture", "shooting", [&d](std::size_t i) { return d.aperture.state(i); }},
        {"iso", "shooting", [&d](std::size_t i) { return d.iso.state(i); }},
        {"shutter_speed_s", "shooting", [&d](std::size_t i) { return d.shutterSpeedS.state(i); }},
        {"latitude", "place", [&d](std::size_t i) { return d.latitude.state(i); }},
        {"longitude", "place", [&d](std::size_t i) { return d.longitude.state(i); }},
        {"rating", "development", [&d](std::size_t i) { return d.rating.state(i); }},
        {"rejected", "development", [&d](std::size_t i) { return d.rejected.state(i); }},
        {"edited_any", "development", [&d](std::size_t i) { return d.editedAny.state(i); }},
        {"picked", "development", [&d](std::size_t i) { return d.picked.state(i); }},
        {"developed", "development", [&d](std::size_t i) { return d.developed.state(i); }},
        {"keywords", "development", [&d](std::size_t i) { return d.keywords.state(i); }},
        {"color_labels", "development", [&d](std::size_t i) { return d.colorLabels.state(i); }},
        {"developed_in", "development", [&d](std::size_t i) { return d.developedIn.state(i); }},
        {"edited_in", "development", [&d](std::size_t i) { return d.editedIn.state(i); }},
        {"source", "development", [&d](std::size_t i) { return d.source.state(i); }},
    };

    Quality q;
    q.photos = sel.size();
    q.fields.resize(probes.size());
    for (std::size_t p = 0; p < probes.size(); ++p) {
        q.fields[p].field = probes[p].field;
        q.fields[p].group = probes[p].group;
    }
    // Groups in order of first appearance, each with its own counters.
    std::vector<std::vector<std::size_t>> members;
    for (std::size_t p = 0; p < probes.size(); ++p) {
        std::size_t g = 0;
        while (g < q.groups.size() && q.groups[g].group != probes[p].group) ++g;
        if (g == q.groups.size()) {
            q.groups.push_back({probes[p].group, {}, 0, 0});
            members.emplace_back();
        }
        q.groups[g].fields.push_back(probes[p].field);
        members[g].push_back(p);
    }
    for (const std::uint32_t row : sel) {
        std::vector<bool> known(probes.size());
        for (std::size_t p = 0; p < probes.size(); ++p) {
            const State s = probes[p].state(row);
            known[p] = s == State::Known;
            if (s == State::Known) ++q.fields[p].known;
            else if (s == State::Absent) ++q.fields[p].absent;
            else ++q.fields[p].unusable;
        }
        for (std::size_t g = 0; g < members.size(); ++g) {
            std::size_t have = 0;
            for (const std::size_t p : members[g]) have += known[p] ? 1 : 0;
            if (have == members[g].size()) ++q.groups[g].complete;
            if (have == 0) ++q.groups[g].empty;
        }
    }
    for (FieldQuality& f : q.fields) f.knownRate = q.photos > 0 ? static_cast<double>(f.known) / static_cast<double>(q.photos) : 0.0;
    q.keywordRules = d.keywordRules;
    if (d.keywordRules) {
        for (const std::uint32_t row : sel) {
            if (!d.keywords.known(row) || d.keywords.codes(row).empty()) continue;
            ++q.photosWithKeywords;
            if (!d.keywordContext.known(row)) ++q.keywordsUnassociated;
            if (d.keywordAmbiguous.known(row) && d.keywordAmbiguous.value(row)) ++q.keywordsAmbiguous;
        }
    }
    return q;
}


Overview overviewOf(const Dataset& d, const Selection& sel) {
    Overview o;
    o.photos = sel.size();
    std::set<int> cameras, lenses;
    std::set<long long> focals;   // distinct focal lengths as written (not rounded): what the page counted
    bool dated = false;
    std::int64_t first = 0, last = 0;
    for (const std::uint32_t i : sel) {
        if (d.takenAt.known(i)) {
            const std::int64_t t = d.takenAt.value(i);
            first = dated ? std::min(first, t) : t;
            last = dated ? std::max(last, t) : t;
            dated = true;
        }
        if (d.camera.known(i)) cameras.insert(d.camera.code(i));
        if (d.lens.known(i)) lenses.insert(d.lens.code(i));
        if (d.focalLength.known(i)) focals.insert(static_cast<long long>(std::llround(d.focalLength.value(i) * 1000.0)));
        const bool hasExposure = d.focalLength.known(i) || d.aperture.known(i) || d.iso.known(i);
        if (d.camera.known(i) && hasExposure) ++o.exifUsable;
        if (!d.focalLength.known(i) || !d.aperture.known(i) || !d.iso.known(i)) ++o.incomplete;
        if (d.versions.known(i) && d.versions.value(i) > 0) ++o.withLibrary;
    }
    o.cameras = cameras.size();
    o.lenses = lenses.size();
    o.focalLengths = focals.size();
    if (dated) {
        const auto day = [](std::int64_t seconds) {
            const CivilTime t = civilFromLocalSeconds(seconds);
            char buf[16];
            std::snprintf(buf, sizeof buf, "%04d-%02d-%02d", t.year, t.month, t.day);
            return std::string(buf);
        };
        o.first = day(first);
        o.last = day(last);
    }
    return o;
}

std::vector<CountRow> topFocalLengths(const Dataset& d, const Selection& sel, std::size_t limit) {
    std::map<long long, std::size_t> per;
    for (const std::uint32_t i : sel)
        if (d.focalLength.known(i)) ++per[std::llround(d.focalLength.value(i))];
    std::vector<std::pair<long long, std::size_t>> order(per.begin(), per.end());
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::vector<CountRow> out;
    for (std::size_t k = 0; k < order.size() && k < limit; ++k) {
        CountRow r;
        r.label = std::to_string(order[k].first) + " mm";
        r.count = order[k].second;
        r.range = Range{static_cast<double>(order[k].first) - 0.5, static_cast<double>(order[k].first) + 0.5, r.label};
        out.push_back(std::move(r));
    }
    return out;
}

Breakdown breakdownOf(const Dataset& d, const Selection& sel, Dim dim, std::size_t limit) {
    const DimView view(d, dim);
    std::map<std::int64_t, Selection> perKey;
    for (const std::uint32_t i : sel) {
        if (view.state(i) != State::Known) continue;
        if (view.multi()) {
            for (const int k : view.keys(i)) perKey[k].push_back(i);
        } else {
            perKey[view.key(i)].push_back(i);
        }
    }
    std::vector<std::pair<std::string, const Selection*>> order;
    for (const auto& kv : perKey) order.emplace_back(view.label(kv.first), &kv.second);
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) {
        return a.second->size() != b.second->size() ? a.second->size() > b.second->size() : a.first < b.first;
    });
    Breakdown out;
    out.total = order.size();
    for (std::size_t k = 0; k < order.size() && k < limit; ++k) {
        BreakdownRow r;
        r.label = order[k].first;
        r.photos = order[k].second->size();
        r.rating = measure(d, *order[k].second, Measure::AverageRating);
        r.edited = measure(d, *order[k].second, Measure::EditedRate);
        r.rejected = measure(d, *order[k].second, Measure::RejectedRate);
        out.rows.push_back(std::move(r));
    }
    return out;
}

Places placesOf(const Dataset& d, const Selection& sel, double step) {
    Places out;
    out.step = step;
    out.total = sel.size();
    std::map<std::pair<std::int64_t, std::int64_t>, std::size_t> grid;
    for (const std::uint32_t i : sel) {
        if (!d.latitude.known(i) || !d.longitude.known(i)) continue;
        ++out.located;
        ++grid[{static_cast<std::int64_t>(std::floor(d.latitude.value(i) / step)),
                static_cast<std::int64_t>(std::floor(d.longitude.value(i) / step))}];
    }
    for (const auto& kv : grid) out.cells.push_back({kv.first.first, kv.first.second, kv.second});
    std::stable_sort(out.cells.begin(), out.cells.end(),
                     [](const PlaceCell& a, const PlaceCell& b) { return a.photos > b.photos; });
    return out;
}

Drift driftOf(const Dataset& d, const Selection& sel, std::size_t topKeywords) {
    Drift out;
    std::map<int, Selection> byYear;
    for (const std::uint32_t i : sel)
        if (d.year.known(i)) byYear[d.year.value(i)].push_back(i);
    std::map<int, std::size_t> position;
    for (const auto& kv : byYear) {
        YearFigures y;
        y.year = kv.first;
        y.photos = kv.second.size();
        y.rating = measure(d, kv.second, Measure::AverageRating);
        y.edited = measure(d, kv.second, Measure::EditedRate);
        y.rejected = measure(d, kv.second, Measure::RejectedRate);
        for (const std::uint32_t i : kv.second) y.keywordKnown += d.keywords.known(i) ? 1 : 0;
        position[y.year] = out.years.size();
        out.years.push_back(y);
    }
    std::map<int, std::size_t> total;                       // keyword code -> photos
    std::map<int, std::vector<std::size_t>> perYear;        // keyword code -> photos per year (aligned with out.years)
    for (const auto& kv : byYear) {
        for (const std::uint32_t i : kv.second) {
            if (!d.keywords.known(i)) continue;
            for (const int code : d.keywords.codes(i)) {
                ++total[code];
                std::vector<std::size_t>& v = perYear[code];
                if (v.empty()) v.assign(out.years.size(), 0);
                ++v[position[kv.first]];
            }
        }
    }
    std::vector<std::pair<int, std::size_t>> order(total.begin(), total.end());
    std::stable_sort(order.begin(), order.end(), [&d](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second
                                    : d.keywords.dictionary()[static_cast<std::size_t>(a.first)] <
                                          d.keywords.dictionary()[static_cast<std::size_t>(b.first)];
    });
    for (std::size_t k = 0; k < order.size() && k < topKeywords; ++k) {
        KeywordYears w;
        w.keyword = d.keywords.dictionary()[static_cast<std::size_t>(order[k].first)];
        w.photos = order[k].second;
        w.perYear = perYear[order[k].first];
        out.keywords.push_back(std::move(w));
    }
    return out;
}

Timeline cameraTimeline(const Dataset& d, const Selection& sel) {
    Timeline out;
    struct Acc {
        std::size_t shots = 0;
        std::set<int> years;
        std::int64_t first = 0, last = 0;
        bool dated = false;
    };
    std::map<int, Acc> acc;
    for (const std::uint32_t i : sel) {
        if (!d.camera.known(i)) continue;
        Acc& a = acc[d.camera.code(i)];
        ++a.shots;
        if (!d.takenAt.known(i)) continue;
        const std::int64_t t = d.takenAt.value(i);
        a.first = a.dated ? std::min(a.first, t) : t;
        a.last = a.dated ? std::max(a.last, t) : t;
        a.dated = true;
        if (d.year.known(i)) {
            const int y = d.year.value(i);
            a.years.insert(y);
            out.firstYear = out.firstYear == 0 ? y : std::min(out.firstYear, y);
            out.lastYear = std::max(out.lastYear, y);
        }
    }
    const auto month = [](std::int64_t seconds) {
        const CivilTime t = civilFromLocalSeconds(seconds);
        char buf[16];
        std::snprintf(buf, sizeof buf, "%04d-%02d", t.year, t.month);
        return std::string(buf);
    };
    std::vector<std::pair<int, Acc>> order(acc.begin(), acc.end());
    std::stable_sort(order.begin(), order.end(), [&d](const auto& a, const auto& b) {
        return a.second.shots != b.second.shots ? a.second.shots > b.second.shots
                                                : d.camera.dictionary()[static_cast<std::size_t>(a.first)] <
                                                      d.camera.dictionary()[static_cast<std::size_t>(b.first)];
    });
    for (const auto& kv : order) {
        CameraSpanYears c;
        c.camera = d.camera.dictionary()[static_cast<std::size_t>(kv.first)];
        c.shots = kv.second.shots;
        c.years.assign(kv.second.years.begin(), kv.second.years.end());
        if (kv.second.dated) {
            c.first = month(kv.second.first);
            c.last = month(kv.second.last);
        }
        out.cameras.push_back(std::move(c));
    }
    return out;
}

}  // namespace sillage

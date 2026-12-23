// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/dataset.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "sillage/datetime.h"

namespace sillage {

namespace {

// Index of `text` in the dictionary, added at the end the first time it is seen.
int intern(const std::string& text, std::vector<std::string>& dict,
           std::unordered_map<std::string, int>& index) {
    const auto it = index.find(text);
    if (it != index.end()) {
        return it->second;
    }
    const int code = static_cast<int>(dict.size());
    dict.push_back(text);
    index.emplace(text, code);
    return code;
}

std::size_t countState(const std::vector<State>& states, State s) noexcept {
    std::size_t n = 0;
    for (State x : states) {
        n += x == s ? 1 : 0;
    }
    return n;
}

}  // namespace

void DictColumn::push(const Value<std::string>& v) {
    states_.push_back(v.state);
    codes_.push_back(v.isKnown() ? intern(v.value, dict_, index_) : 0);
}

std::size_t DictColumn::count(State s) const noexcept {
    return countState(states_, s);
}

void SetColumn::push(const Value<std::vector<std::string>>& v) {
    states_.push_back(v.state);
    std::vector<int> codes;
    if (v.isKnown()) {
        codes.reserve(v.value.size());
        for (const std::string& item : v.value) {
            codes.push_back(intern(item, dict_, index_));
        }
    }
    codes_.push_back(std::move(codes));
}

std::size_t SetColumn::count(State s) const noexcept {
    return countState(states_, s);
}

void DatasetBuilder::add(const Photo& p) {
    Dataset& d = *data_;
    d.takenAt.push(p.takenAt);
    if (p.takenAt.isKnown()) {
        const CivilTime t = civilFromLocalSeconds(p.takenAt.value);
        d.year.push(Value<std::int32_t>::known(t.year));
        d.month.push(Value<std::int32_t>::known(t.month));
    } else {
        Value<std::int32_t> none;  // the state of the date: absent stays absent, unusable stays unusable
        none.state = p.takenAt.state;
        d.year.push(none);
        d.month.push(none);
    }
    d.camera.push(p.camera);
    d.make.push(p.make);
    d.lens.push(p.lens);
    d.fileType.push(p.fileType);
    d.context.push(p.context);
    d.folderContext.push(p.context);
    d.subject.push(p.subject);
    d.source.push(p.source);
    d.gpsSource.push(p.gpsSource);
    d.exposureProgram.push(p.exposureProgram);
    d.pictureStyle.push(p.pictureStyle);
    d.fileKind.push(p.fileKind);
    d.exposureCompensation.push(p.exposureCompensation);
    // A focal length, an f-number, a shutter speed or an ISO of 0 or less is what a body writes when it does not know (no lens talks
    // to it): given, but no value, so unusable and never a 0 in a median.
    const auto positive = [](const Value<double>& v) { return v.isKnown() && v.value <= 0 ? Value<double>::unusable() : v; };
    d.focalLength.push(positive(p.focalLength));
    d.focalLength35.push(positive(p.focalLength35));
    d.focalBasis.push(Value<std::int32_t>::known(p.focalBasis));
    // A share outside 0 to 1 is no crop this engine can use.
    d.cropShare.push(p.cropShare.isKnown() && !(p.cropShare.value > 0 && p.cropShare.value <= 1) ? Value<double>::unusable() : p.cropShare);
    d.focalEffective.push(Value<double>::absent());    // filled by build()
    d.focalEffective35.push(Value<double>::absent());
    d.aperture.push(positive(p.aperture));
    d.iso.push(positive(p.iso));
    d.shutterSpeedS.push(positive(p.shutterSpeedS));
    d.latitude.push(p.latitude);
    d.longitude.push(p.longitude);
    d.folderId.push(p.folderId);
    // A catalog or an XMP file writes 0 for "not rated": that is no rating at all, so it is absent here and never
    // counts as a rating of zero in an average or a distribution.
    const bool unrated = p.rating.isKnown() && p.rating.value == 0;
    d.rating.push(unrated ? Value<std::int32_t>::absent() : p.rating);
    d.ratingMax.push(p.ratingMax);
    d.versions.push(p.versions);
    d.rejected.push(p.rejected);
    d.edited.push(p.edited);
    d.editedAny.push(p.editedAny);
    d.picked.push(p.picked);
    d.developed.push(p.developed);
    d.unreadable.push(p.unreadable);
    d.fingerprint.push(p.fingerprint);
    d.keywords.push(p.keywords);
    d.colorLabels.push(p.colorLabels);
    d.developedIn.push(p.developedIn);
    d.editedIn.push(p.editedIn);
}

void DatasetBuilder::setFolderLabel(std::int32_t folderId, std::string label) {
    data_->folderLabels[folderId] = std::move(label);
}

namespace {

// A lens is a zoom when the focal lengths it was used at spread by more than this ratio. A prime read by EXIF
// still varies a little (49, 50 and 51 mm are the same lens), so a strict equality would make every lens a zoom.
constexpr double kZoomRatio = 1.15;
// Fewer shots than this cannot tell a prime from a zoom used at one setting.
constexpr std::size_t kMinShotsToTell = 3;

// Fills the "lens kind" column: every photo gets the kind of its lens ("prime" or "zoom"), or nothing when the
// lens is unknown or too rarely seen to tell. The kind belongs to the lens, so a photo without a focal length of
// its own still gets it.
void deriveLensKind(Dataset& d) {
    struct Span {
        double lo = 0, hi = 0;
        std::size_t shots = 0;
    };
    std::vector<Span> spans(d.lens.dictionary().size());
    for (std::size_t i = 0; i < d.lens.size(); ++i) {
        if (!d.lens.known(i) || !d.focalLength.known(i) || d.focalLength.value(i) <= 0) continue;
        Span& s = spans[static_cast<std::size_t>(d.lens.code(i))];
        const double f = d.focalLength.value(i);
        s.lo = s.shots == 0 ? f : std::min(s.lo, f);
        s.hi = s.shots == 0 ? f : std::max(s.hi, f);
        ++s.shots;
    }
    for (std::size_t i = 0; i < d.lens.size(); ++i) {
        Value<std::string> kind;
        if (d.lens.known(i)) {
            const Span& s = spans[static_cast<std::size_t>(d.lens.code(i))];
            if (s.shots >= kMinShotsToTell) kind = Value<std::string>::known(s.hi > s.lo * kZoomRatio ? "zoom" : "prime");
        }
        d.lensKind.push(kind);
    }
}

// The 35 mm equivalent of a shot that has a focal length but no equivalent, estimated from the other shots of the same camera:
// the crop factor belongs to the sensor, so it is the same for every lens. Only for cameras with interchangeable lenses (a factor
// up to 2.8; a phone or a compact has several sensors or lenses behind one model name) and only when the camera's own shots agree
// on one factor, so a body with a crop mode is left alone. The estimate is marked in `focalBasis`.
constexpr std::size_t kMinShotsForCrop = 10;
constexpr double kMaxCropFactor = 2.8, kCropAgreement = 0.03, kCropAgreeingShare = 0.97;

void deriveCropEstimates(Dataset& d) {
    std::vector<std::vector<double>> ratios(d.camera.dictionary().size());
    for (std::size_t i = 0; i < d.camera.size(); ++i) {
        if (d.camera.known(i) && d.focalLength.known(i) && d.focalLength35.known(i) && d.focalBasis.value(i) < 2)
            ratios[static_cast<std::size_t>(d.camera.code(i))].push_back(d.focalLength35.value(i) / d.focalLength.value(i));
    }
    std::vector<double> factor(ratios.size(), 0.0);
    for (std::size_t c = 0; c < ratios.size(); ++c) {
        std::vector<double>& r = ratios[c];
        if (r.size() < kMinShotsForCrop) continue;
        std::sort(r.begin(), r.end());
        const double median = r[r.size() / 2];
        std::size_t agree = 0;
        for (const double v : r) agree += std::fabs(v / median - 1) <= kCropAgreement ? 1 : 0;
        if (median > 0 && median <= kMaxCropFactor && static_cast<double>(agree) >= kCropAgreeingShare * static_cast<double>(r.size())) factor[c] = median;
    }
    for (std::size_t i = 0; i < d.camera.size(); ++i) {
        if (!d.camera.known(i) || !d.focalLength.known(i) || d.focalLength35.known(i)) continue;
        const double f = factor[static_cast<std::size_t>(d.camera.code(i))];
        if (f <= 0) continue;
        d.focalLength35.set(i, Value<double>::known(d.focalLength.value(i) * f));
        d.focalBasis.set(i, Value<std::int32_t>::known(2));
    }
}

}  // namespace

// The focal lengths a shot really frames once the person's crop is applied: the real one and the 35 mm equivalent, times the zoom of the
// crop. Made after the estimates, so an estimated equivalent is zoomed too.
void deriveEffectiveFocal(Dataset& d) {
    for (std::size_t i = 0; i < d.focalLength.size(); ++i) {
        const double zoom = d.cropShare.known(i) ? 1.0 / std::sqrt(d.cropShare.value(i)) : 1.0;
        if (d.focalLength.known(i)) d.focalEffective.set(i, Value<double>::known(d.focalLength.value(i) * zoom));
        else d.focalEffective.set(i, Value<double>{d.focalLength.state(i), 0.0});
        if (d.focalLength35.known(i)) d.focalEffective35.set(i, Value<double>::known(d.focalLength35.value(i) * zoom));
        else d.focalEffective35.set(i, Value<double>{d.focalLength35.state(i), 0.0});
    }
}

DatasetPtr DatasetBuilder::build() {
    deriveCropEstimates(*data_);
    deriveEffectiveFocal(*data_);
    deriveLensKind(*data_);
    DatasetPtr result(data_.release());
    data_ = std::make_unique<Dataset>();
    return result;
}

}  // namespace sillage

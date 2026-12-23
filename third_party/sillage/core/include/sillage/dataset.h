// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "sillage/value.h"

namespace sillage {

// Columns
// The dataset is columnar: one array per field, one entry per photo, so a calculation walks the
// rows with plain indices and the memory stays compact. Every column carries one State per row.

// Numbers, booleans and other small values. Unknown rows hold a default value that must not be read.
template <class T>
class Column {
    // std::vector<bool> is a bit set whose elements cannot be referenced: store bytes instead.
    using Stored = std::conditional_t<std::is_same_v<T, bool>, std::uint8_t, T>;

public:
    void push(const Value<T>& v) {
        states_.push_back(v.state);
        values_.push_back(v.isKnown() ? static_cast<Stored>(v.value) : Stored{});
    }
    std::size_t size() const noexcept { return states_.size(); }
    State state(std::size_t i) const { return states_[i]; }
    bool known(std::size_t i) const { return states_[i] == State::Known; }
    T value(std::size_t i) const { return static_cast<T>(values_[i]); }  // only if known(i)
    void set(std::size_t i, const Value<T>& v) {
        states_[i] = v.state;
        values_[i] = v.isKnown() ? static_cast<Stored>(v.value) : Stored{};
    }
    std::size_t count(State s) const noexcept {
        std::size_t n = 0;
        for (State x : states_) {
            n += x == s ? 1 : 0;
        }
        return n;
    }

private:
    std::vector<Stored> values_;
    std::vector<State> states_;
};

// Text with few distinct values (camera, lens...): each string is stored once in a dictionary,
// the rows only hold its index.
class DictColumn {
public:
    void push(const Value<std::string>& v);
    std::size_t size() const noexcept { return states_.size(); }
    State state(std::size_t i) const { return states_[i]; }
    bool known(std::size_t i) const { return states_[i] == State::Known; }
    int code(std::size_t i) const { return codes_[i]; }  // only if known(i)
    const std::string& text(std::size_t i) const { return dict_[static_cast<std::size_t>(codes_[i])]; }
    const std::vector<std::string>& dictionary() const noexcept { return dict_; }
    std::size_t count(State s) const noexcept;

private:
    std::vector<int> codes_;
    std::vector<State> states_;
    std::vector<std::string> dict_;
    std::unordered_map<std::string, int> index_;
};

// A list of dictionary entries per photo (keywords, color labels). An empty list is a known value:
// "no keyword" is not "keywords unknown".
class SetColumn {
public:
    void push(const Value<std::vector<std::string>>& v);
    std::size_t size() const noexcept { return states_.size(); }
    State state(std::size_t i) const { return states_[i]; }
    bool known(std::size_t i) const { return states_[i] == State::Known; }
    const std::vector<int>& codes(std::size_t i) const { return codes_[i]; }  // empty unless known(i)
    const std::vector<std::string>& dictionary() const noexcept { return dict_; }
    std::size_t count(State s) const noexcept;

private:
    std::vector<std::vector<int>> codes_;
    std::vector<State> states_;
    std::vector<std::string> dict_;
    std::unordered_map<std::string, int> index_;
};

// One photo, as a host describes it
// Every field is optional: a host sends what it knows, the rest stays Absent. There is no file
// path here on purpose: the engine analyses information about photos, it does not locate them.
struct Photo {
    Value<std::int64_t> takenAt;  // wall-clock seconds, see datetime.h
    Value<std::string> camera, make, lens, fileType, context, subject, source, gpsSource;
    // How the photographer shot it: the exposure mode in a neutral key (manual, program, aperture_priority,
    // shutter_priority, creative, action, portrait, landscape), the picture style or profile as the camera names it,
    // and what the files of the shot are (raw, jpeg, raw+jpeg for a raw with its jpeg twin, jpeg_of_pair for the twin, derived for a copy digiKam saved from another file).
    Value<std::string> exposureProgram, pictureStyle, fileKind;
    Value<double> focalLength, focalLength35, aperture, iso, shutterSpeedS, latitude, longitude;
    Value<double> exposureCompensation;  // EV
    // Where the focal lengths of this shot come from: 0 as the camera wrote them, 1 computed by ExifTool (the focal length times the
    // crop factor of the sensor), 2 estimated (from the focal length the lens declares, or from the crop factor of the camera seen on
    // its other photos). The higher one wins when a shot has both.
    int focalBasis = 0;
    // The share of the frame the person's crop keeps in a development program (0 to 1, 1 = no crop): absent when no sidecar says (or a crop
    // in pixels came with no frame size). Not the crop factor of the sensor, which `focalLength35` already holds.
    Value<double> cropShare;
    Value<std::int32_t> folderId, rating, ratingMax, versions;
    // `developed`: a sidecar of a program that develops raw files exists (demosaiced); `edited`: the person changed settings.
    Value<bool> rejected, edited, editedAny, picked, developed;
    Value<bool> unreadable;  // the file behind the photo could not be read at all: it is damaged or is not an image
    Value<std::uint64_t> fingerprint;  // identity of the shot across copies (name, size, date)
    Value<std::vector<std::string>> keywords, colorLabels;
    // The programs that developed (demosaiced) or edited the shot, each named once ("darktable", "digikam", "dxo"...); "none" when the
    // library says no or cannot say with certainty (a doubt counts as no). Absent when the library was not read.
    Value<std::vector<std::string>> developedIn, editedIn;
};

// The dataset
// Immutable once built. Hold it through a DatasetPtr: a calculation in progress keeps reading
// its snapshot while a host builds the next one, with no lock.
struct Dataset {
    Column<std::int64_t> takenAt;
    // Derived from takenAt when the builder adds a photo: same state, never set by a host.
    Column<std::int32_t> year, month;
    DictColumn camera, make, lens, fileType, context, subject, source, gpsSource;
    // `context` is the one every calculation reads. It starts as what the folder context files say (`folderContext`) and
    // changes when keyword rules are applied (`applyContextRules`): `keywordContext` is what the rules alone give, and
    // `context` is the one of the two the rules' priority puts first, the other filling the gaps.
    DictColumn folderContext, keywordContext;
    bool keywordRules = false;  // keyword rules were applied: `keywordContext` means something
    Column<bool> keywordAmbiguous;  // with rules: the keywords of the photo match more than one rule (the first one won)
    DictColumn exposureProgram, pictureStyle, fileKind;
    // Derived by build(), never set by a host: "prime" or "zoom", told from the focal lengths the lens was used at.
    DictColumn lensKind;
    Column<double> focalLength, focalLength35, aperture, iso, shutterSpeedS, latitude, longitude, exposureCompensation;
    // The crop the person made (`Photo::cropShare`), and the focal lengths it really frames: the real one and the 35 mm equivalent times
    // the zoom of the crop (1 / sqrt(share)). Derived by build(): a shot with no known crop keeps its focal length; one with no focal length has none.
    Column<double> cropShare, focalEffective, focalEffective35;
    Column<std::int32_t> folderId, rating, ratingMax, versions;
    Column<std::int32_t> focalBasis;  // 0 written, 1 computed, 2 estimated (see `Photo::focalBasis`); `build()` adds the estimates
    Column<bool> rejected, edited, editedAny, picked, developed, unreadable;
    Column<std::uint64_t> fingerprint;
    SetColumn keywords, colorLabels, developedIn, editedIn;
    // Display labels of the folders, by folder id (an application shows them, the engine never reads them).
    std::map<std::int32_t, std::string> folderLabels;

    std::size_t rows() const noexcept { return takenAt.size(); }
};

using DatasetPtr = std::shared_ptr<const Dataset>;

class DatasetBuilder {
public:
    void add(const Photo& p);
    void setFolderLabel(std::int32_t folderId, std::string label);
    std::size_t rows() const noexcept { return data_->rows(); }
    // Hands the dataset over; the builder is empty afterwards.
    DatasetPtr build();

private:
    std::unique_ptr<Dataset> data_ = std::make_unique<Dataset>();
};

}  // namespace sillage

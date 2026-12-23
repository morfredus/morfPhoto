// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "sillage/dataset.h"

namespace sillage {

// What a photo can be grouped or filtered by (text and small integers).
enum class Dim {
    Camera, Lens, FileType, Folder, Context, Subject, Year, Month,
    Rating, Rejected, Picked, Edited, Developed, Source,
    ColorLabel,  // a photo may carry several: it counts once per label
    DevelopedIn, EditedIn,  // the programs that developed or edited it ("none" when no one did): once per program
    Keyword,     // same
    ExposureProgram,  // manual, program, aperture_priority, shutter_priority, creative, action, portrait, landscape
    PictureStyle,     // the camera's own style or film simulation, as it names it
    FileKind,         // raw, jpeg, raw+jpeg (a raw with its jpeg twin), jpeg_of_pair (the twin itself), derived (a copy an editor saved)
    LensKind,         // prime or zoom, told by the engine from the focal lengths the lens was used at
    Make,             // the make of the camera ("Nikon", "Fujifilm"): the camera stays the model
    Unreadable        // the whole file could not be read (not an unreadable field): "true" or "false"
};

// What a photo can be measured or bucketed by (real numbers).
// `FocalLengthEffective`: the real focal length times the zoom of the crop the person made in a development program (a shot with no known
// crop keeps its real focal length).
enum class NumDim { FocalLength, Aperture, Iso, ShutterSpeed, ExposureCompensation, FocalLengthEffective };

// A bucket of values, both ends included.
struct Range {
    double min = 0;
    double max = 0;
    std::string label;
};

// The buckets used when a caller gives none: usual focal lengths of the 24x36 format, ISO stops,
// aperture and shutter-speed steps. They read the raw values, they never replace them.
const std::vector<Range>& defaultRanges(NumDim dim);

// A filter keeps a photo when it passes every part: several choices inside a dimension are an OR,
// the dimensions together are an AND. A dimension whose value is not Known never passes a filter
// on that dimension.
//
// Categories are chosen by label, so a filter written for one dataset reads the same on another:
// the text for text dimensions, decimal digits for Year, Month and Rating, "true" or "false" for
// Rejected, Picked, Edited and Developed, the folder label (or "#<id>" without a label) for Folder.
struct Filter {
    std::map<Dim, std::vector<std::string>> categories;
    std::map<NumDim, std::vector<Range>> ranges;
    std::optional<int> yearFrom, yearTo;
    // Cameras left out of the practice, and cameras the photographer owns. A photo without a known
    // camera is never removed by either (it is often the photographer's own), unless `dropUnknownCamera`
    // asks for the owned cameras alone: then only photos of an owned camera stay.
    std::vector<std::string> excludedCameras;
    std::vector<std::string> ownedCameras;
    bool dropUnknownCamera = false;
    // Places: grid squares of `placeStep` degrees (see `placesOf`), named by the index of their south-west corner. A photo
    // passes when its position is known and falls in one of them. No cell: no filter.
    double placeStep = 0.1;
    std::vector<std::pair<std::int64_t, std::int64_t>> placeCells;
};

// The rows (indices into the dataset) that pass a filter, in dataset order.
using Selection = std::vector<std::uint32_t>;
Selection selectAll(const Dataset& data);
Selection select(const Dataset& data, const Filter& filter);

struct CountRow {
    std::string label;
    std::size_t count = 0;
    std::optional<Range> range;  // set for histograms: the bucket the row stands for
};

// How many photos of the selection have the information, and why the others do not. The three
// numbers add up to `total`, so "computed on 24 000 of 26 000 photos" can say what is missing.
struct Counts {
    std::vector<CountRow> rows;
    std::size_t total = 0;
    std::size_t known = 0;
    std::size_t absent = 0;
    std::size_t unusable = 0;
    std::size_t outside = 0;  // histograms only: known values that fall in no bucket, so in no row
};

// One row per value, most frequent first, equal counts in label order (byte order, not locale).
Counts countBy(const Dataset& data, const Selection& selection, Dim dim);

// One row per non-empty bucket, in bucket order. Empty `ranges` means defaultRanges(dim). A value is
// counted in the first bucket that holds it; a known value outside every bucket is counted in `known` and
// in `outside`, and in no row.
Counts histogram(const Dataset& data, const Selection& selection, NumDim dim,
                 const std::vector<Range>& ranges = {});

// Measures, matrix and group summary

// A number computed over a set of photos, with the denominator it was computed on. `value` is
// empty when no photo of the set has the information (never a 0 standing for "unknown").
struct Stat {
    std::optional<double> value;
    std::size_t known = 0;  // photos that had the information
    std::size_t total = 0;  // photos in the set
};

enum class Measure {
    Count,                // number of photos (every photo counts)
    MedianFocalLength,    // mm
    MedianAperture,       // f-number
    MedianIso,
    MedianShutterSpeed,   // seconds
    MedianFocalLength35,  // mm, 35 mm equivalent
    MedianFocalLengthEffective,    // mm, real, after the crop the person made
    MedianFocalLength35Effective,  // mm, 35 mm equivalent, after the crop the person made
    MedianExposureCompensation,  // EV
    AverageRating,        // over the rated photos
    EditedRate,           // 0..1, over the photos where the edited state is known
    DevelopedRate,        // 0..1, over the photos where the developed state is known (a sidecar of a developing program)
    RejectedRate,
    PickedRate,
    KeywordRate           // share of the known keyword lists that are not empty
};

Stat measure(const Dataset& data, const Selection& selection, Measure what);

// Where the photos were taken: the photos with a known position (both coordinates) cut into a grid of `step` degrees. A cell is named
// by the index of its south-west corner (floor(coordinate / step)), so a host draws it without any rounding of its own.
struct PlaceCell {
    std::int64_t latIndex = 0, lonIndex = 0;
    std::size_t photos = 0;
};
struct Places {
    double step = 0.1;
    std::size_t total = 0;    // photos of the selection
    std::size_t located = 0;  // of which with a known position
    std::vector<PlaceCell> cells;  // most photos first, equal counts in grid order
};
// What the first tiles of a page say about a selection: the period it covers (first and last day, "YYYY-MM-DD", empty without a known
// date), how many different cameras, lenses and focal lengths (whole millimetres) it holds, the shots whose camera is known along with
// at least one exposure setting, and the shots missing a focal length, an aperture or an ISO.
struct Overview {
    std::size_t photos = 0;
    std::string first, last;
    std::size_t cameras = 0, lenses = 0, focalLengths = 0;
    std::size_t exifUsable = 0, incomplete = 0;
    std::size_t withLibrary = 0;  // shots a sidecar or an XMP speaks of (at least one version)
};
Overview overviewOf(const Dataset& data, const Selection& selection);

// One row per value of a dimension, with what the people who sort their photos read there: the photos, the average rating, the share edited
// and the share rejected (each with the photos it stands on). The most frequent first, at most `limit` rows; `total` is how many values exist.
// A keyword or a color label counts the photo once per value.
struct BreakdownRow {
    std::string label;
    std::size_t photos = 0;
    Stat rating, edited, rejected;
};
struct Breakdown {
    std::size_t total = 0;
    std::vector<BreakdownRow> rows;
};
Breakdown breakdownOf(const Dataset& data, const Selection& selection, Dim dim, std::size_t limit);

// The focal lengths most used, in whole millimetres (real focal length, as the camera wrote it), the most used first.
std::vector<CountRow> topFocalLengths(const Dataset& data, const Selection& selection, std::size_t limit);

Places placesOf(const Dataset& data, const Selection& selection, double step);

// How the photos of each year differ: the figures a person reads as a curve (average rating, share edited, share rejected, each with the
// photos it stands on) and the keywords that mark the years. A photo without a known date is in no year.
struct YearFigures {
    int year = 0;
    std::size_t photos = 0;
    Stat rating, edited, rejected;  // average rating, then two shares (0 to 1)
    std::size_t keywordKnown = 0;   // photos of the year with a known keyword list (empty or not)
};
struct KeywordYears {
    std::string keyword;
    std::size_t photos = 0;                // over every year
    std::vector<std::size_t> perYear;      // aligned with Drift::years: photos of that year carrying the keyword
};
struct Drift {
    std::vector<YearFigures> years;        // ascending
    std::vector<KeywordYears> keywords;    // the most used first, at most `topKeywords`
};
Drift driftOf(const Dataset& data, const Selection& selection, std::size_t topKeywords);

// Each camera with its shots, the years it was used in and its first and last month ("YYYY-MM", empty without a known date), the most
// used first. The years run from the first to the last of the selection, so a host can draw the empty ones as gaps.
struct CameraSpanYears {
    std::string camera;
    std::size_t shots = 0;
    std::vector<int> years;  // ascending, only the years with a shot
    std::string first, last;
};
struct Timeline {
    int firstYear = 0, lastYear = 0;  // 0 when no photo of the selection has a known date
    std::vector<CameraSpanYears> cameras;
};
Timeline cameraTimeline(const Dataset& data, const Selection& selection);

// One side of a matrix: a text or integer dimension, or a numeric one cut into buckets
// (empty `ranges` means defaultRanges). Keyword and ColorLabel cannot be an axis: a photo would
// land in several cells.
struct Axis {
    bool numeric = false;
    Dim dim = Dim::Camera;
    NumDim num = NumDim::FocalLength;
    std::vector<Range> ranges;

    static Axis category(Dim d) { Axis a; a.dim = d; return a; }
    static Axis buckets(NumDim n, std::vector<Range> r = {}) {
        Axis a; a.numeric = true; a.num = n; a.ranges = std::move(r); return a;
    }
};

struct Cell {
    std::size_t photos = 0;
    Stat stat;  // the measure asked for, over the photos of the cell
};

// Every cell holds the photos whose row and column values are both known. Rows and columns come in
// a natural order: numeric for Year, Month and Rating, bucket order for ranges, label order (bytes,
// not locale) for the rest. The caller decides how many to display.
struct Matrix {
    std::string error;  // set instead of a result when an axis is not usable
    std::vector<std::string> rowLabels, colLabels;
    std::vector<Cell> cells;  // row-major: cells[row * colLabels.size() + col]
    std::size_t classified = 0;    // photos placed in a cell
    std::size_t unclassified = 0;  // photos left out: an axis value was missing or unusable
};

Matrix crossTab(const Dataset& data, const Selection& selection, const Axis& rows, const Axis& cols,
                Measure what);

// What the page shows to compare two groups of photos, in one pass over each: the same numbers for
// both, so a difference cannot come from two different ways of counting.
struct Summary {
    std::size_t photos = 0;
    Stat focalLength, aperture, iso, shutterSpeed;  // medians
    Stat rating, edited, rejected, picked, keyword;
    std::vector<CountRow> topFocalLengths;  // whole millimetres, at most 3
    std::vector<CountRow> topLenses;        // at most 3
    std::vector<CountRow> topKeywords, topSources, topColorLabels;
};

Summary summarize(const Dataset& data, const Selection& selection);

// The photographer's profile
// What a set of photos says about the habits of the person who shot them: the focal length they reach for, the
// aperture, shutter speed and ISO they settle on, how often they bend the exposure, which mode they shoot in, prime
// or zoom, raw or jpeg, which picture style, and how much of it they develop afterwards. One pass, the same counting
// as everywhere else, every number with the denominator it stands on.
//
// A raw and its jpeg twin are one shot: the twin (file kind "jpeg_of_pair"), like a copy digiKam saved ("derived"), is left out of every number here, so a
// shot is never counted twice. `photos` is the size of the selection, `shots` what is left.
struct CameraStyles {
    std::string camera;
    std::size_t shots = 0;
    std::vector<CountRow> styles;  // the most used picture styles of this camera, at most 3
};

// One piece of equipment and the years it was used in.
struct GearSpan {
    std::string label;
    std::size_t shots = 0;
    int firstYear = 0, lastYear = 0;  // 0 when no shot of it has a known date
};

// The focal lengths a lens or a camera was really used at, 35 mm equivalent, over its shots with a known one.
// `lowest`, `median` and `highest` are empty when none is known. `top` is the whole millimetres most used (at most 5),
// `ranges` the usual focal lengths of the format (the default buckets, empty ones left out).
struct FocalUsage {
    std::string label;
    std::size_t shots = 0;  // the shots of this lens or camera
    std::size_t known = 0;  // of which with a known 35 mm equivalent focal length
    // Of those, the shots whose focal length the camera did not write as such: computed by ExifTool from the crop factor of the
    // sensor, or estimated (from the focal length the lens declares, or from the crop factor of the camera's other photos).
    std::size_t computed = 0, estimated = 0;
    std::optional<double> lowest, median, highest;
    std::vector<CountRow> top;
    Counts ranges;
};

// What one camera is used at with one lens: the focal lengths (35 mm equivalent) of their shared shots. `top` is the
// three whole millimetres most used. `make` is empty when the make is unknown.
struct FocalPairing {
    std::string make, camera, lens;
    std::size_t shots = 0, known = 0;
    std::size_t computed = 0, estimated = 0;  // as in `FocalUsage`
    std::optional<double> lowest, median, highest;
    std::vector<CountRow> top;
};

// A figure of the practice the page can state in one sentence. It is neutral: what it is about, how many of the shots it
// stands on, and the share the same shots would give if they were spread evenly, where that reference means
// something. The engine never words it, and a figure on fewer than 30 shots is not stated at all.
//   kind "aperture":    the f-number used most (`value`, to the tenth); `share` of the shots with a known aperture.
//   kind "zoom_ends":   `subject` is the zoom with most shots; `share` of them made in the outer 15% of the range of focal
//                       lengths it was used at, at each end (30% if the use were even, on a log scale).
//   kind "season":      `value` is the first of the three consecutive months (1 to 12, December wraps to January) that
//                       hold the most shots; `expected` is 25%.
//   kind "weekend":     `share` of the shots made on a Saturday or a Sunday; `expected` is 2/7.
//   kind "main_camera": `subject` is the camera with most shots; `value` is how many cameras hold at least 5% of them.
struct Observation {
    std::string kind;
    std::string subject;
    double value = 0;
    double share = 0;       // 0 to 1
    double expected = 0;    // 0 when there is no reference
    std::size_t shots = 0;  // the shots the share is counted on
};

// The profile describes a practice, never a person: it reports what the metadata shows (how often, when, with
// what, how concentrated) and leaves the reading to the photographer. It never names a temperament.
struct Profile {
    std::size_t photos = 0;
    std::size_t shots = 0;
    Stat developed, edited, rejected, picked, rating;  // development habits
    Stat focalLength, focalLength35, aperture, shutterSpeed, iso, exposureCompensation;  // medians
    // After the crop the person made in a development program: the same two medians, and the real focal lengths by range, with the crop
    // counted. `cropKnown`: shots whose crop state is known (a sidecar says); `cropped`: of those, the ones that keep less than the frame.
    Stat focalLengthEffective, focalLength35Effective;
    Counts focalLengthsEffective;
    std::size_t cropKnown = 0, cropped = 0;
    std::vector<CountRow> topFocalLengths35;  // whole millimetres, 35 mm equivalent, at most 5
    Counts focalLengths, apertures, shutterSpeeds, isos, compensations;  // default buckets, empty ones left out
    Counts exposureProgram, lensKind, fileKind, pictureStyle;
    std::vector<CameraStyles> stylesByCamera;  // the cameras with most shots, at most 6

    // Rhythm. Rows come in calendar order and keep their empty buckets, so a quiet month reads as a gap, not as
    // a missing row: years (ascending, those with shots), months ("1".."12", all years together), weekdays
    // ("mon".."sun") and hours ("00".."23"). Only shots with a known date are counted in these.
    Counts byYear, byMonth, byWeekday, byHour;
    std::size_t activeDays = 0;  // distinct days with at least one shot
    Stat shotsPerActiveDay;      // the median, over the days with a shot

    // How concentrated the practice is: the share of shots made at the three most used focal lengths (35 mm
    // equivalent), and how many focal lengths each hold at least 2 % of the shots. Few and high is a habit,
    // many and low is a wide use of the range; neither is better.
    Stat topFocalShare;
    std::size_t focalLengthsUsed = 0;

    // Of the shots with a known 35 mm equivalent, those whose focal length the camera did not write as such (see `FocalUsage`).
    std::size_t focalComputed = 0, focalEstimated = 0;

    // Equipment and the years it was used in, the most used first, at most 8 each.
    // `makes` is the cameras with their models confused ("Nikon", not "D700" and "D850").
    std::vector<GearSpan> cameras, lenses, makes;

    // The focal lengths really used (35 mm equivalent) by each of the eight lenses and cameras with most shots.
    std::vector<FocalUsage> focalByLens, focalByCamera;

    // The same, camera with lens, make by make: the eight makes with most shots, each with its twelve most used
    // pairings, grouped by camera (the camera with most shots first).
    std::vector<FocalPairing> focalByMake;

    // What the figures say, in a fixed order, only where there are enough shots to say it (see `Observation`).
    std::vector<Observation> observations;

    // The subjects and the contexts the shots were filed under, most frequent first.
    Counts contexts, subjects;
};

Profile profile(const Dataset& data, const Selection& selection);

// How the practice moved between two sets of shots, usually two periods. The engine states a figure only when both
// sides stand on at least 30 shots and the figure moved: a median that differs, a most used item that changed, a share
// that moved by five points or more. It gives the figures, the window words them.
//   kind "focal_length" (35 mm equivalent), "aperture", "iso": the median, `before` and `after`.
//   kind "main_camera", "main_lens", "exposure_mode": the most used one, `subjectBefore` and `subjectAfter`.
//   kind "edited": the share of edited shots, 0 to 1, `before` and `after`.
// `shotsBefore` and `shotsAfter` are the shots each figure is counted on.
struct ProfileChange {
    std::string kind;
    double before = 0, after = 0;
    std::string subjectBefore, subjectAfter;
    std::size_t shotsBefore = 0, shotsAfter = 0;
};

std::vector<ProfileChange> compareProfiles(const Profile& before, const Profile& after);

// One profile per context
// A library may hold several practices side by side, and one profile for all of them describes none. This gives the profile of
// the whole selection and one per context, with what sets each context apart from the rest of the selection. The engine
// never says what a context is (professional, personal): the names are the person's, from folder files or keyword rules.
// The three cases are kept apart so that no figure looks more exact than the data: shots with a context, shots with none
// (absent), and shots whose context could not be read (unusable). `ambiguous` counts the photos whose keywords match more
// than one rule (they carry the context of the first), and is 0 when no rules were applied.
struct ContextProfile {
    std::string context;
    Profile profile;
    // What moved from the rest of the selection (`before`) to this context (`after`), stated like `compareProfiles`.
    std::vector<ProfileChange> againstRest;
};

struct ProfilesByContext {
    Profile all;
    std::size_t withContext = 0, withoutContext = 0, unreadableContext = 0, ambiguous = 0;  // photos
    std::vector<ContextProfile> contexts;  // most shots first, equal counts in name order
};

ProfilesByContext profilesByContext(const Dataset& data, const Selection& selection);

// Data quality
// How much of each field a set of photos really has, told in the three states of a value: Known,
// Absent (nobody gave it) and Unusable (given, but not readable). A statistic that uses a field
// can say on how many photos it stands, and a missing field is never read as a zero.
struct FieldQuality {
    std::string field;  // same name as the dataset column ("taken_at", "focal_length", ...)
    std::string group;  // "shooting", "place" or "development"
    std::size_t known = 0, absent = 0, unusable = 0;
    double knownRate = 0;  // known / photos, 0 to 1 (0 when there is no photo)
};
// For one group: photos that have every field of the group, and photos that have none of them.
// "Development" is rarely complete (a photo has few of its fields), "empty" there means that no
// sidecar or catalog said anything about the photo.
struct GroupQuality {
    std::string group;
    std::vector<std::string> fields;
    std::size_t complete = 0, empty = 0;
};
struct Quality {
    std::size_t photos = 0;
    std::vector<FieldQuality> fields;  // fixed order, so a report can be compared from a day to the next
    std::vector<GroupQuality> groups;
    // Keyword rules (see context_rules.h): when they are applied, how many photos carry keywords and how many of those
    // have none that a rule lists. Such a photo has no context from the keywords, and that is not an error: it keeps its
    // keywords. Both are 0 while no rule is applied.
    bool keywordRules = false;
    // `keywordsAmbiguous`: photos whose keywords match more than one rule; the first rule gave them their context.
    std::size_t photosWithKeywords = 0, keywordsUnassociated = 0, keywordsAmbiguous = 0;
};
Quality quality(const Dataset& data, const Selection& selection);

}  // namespace sillage

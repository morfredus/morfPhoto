// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// The JSON form of the engine: parses a request into the typed calls of Engine and writes the
// result back. Nothing is calculated here.
#include <nlohmann/json.hpp>

#include "sillage/engine.h"
#include "sillage/version.h"

namespace sillage {

namespace {

using json = nlohmann::json;

struct RequestError {
    std::string code;
    std::string message;
};

// Names used on the wire

struct DimName { const char* name; Dim dim; };
constexpr DimName kDims[] = {
    {"camera", Dim::Camera},   {"lens", Dim::Lens},       {"file_type", Dim::FileType},
    {"folder", Dim::Folder},   {"context", Dim::Context}, {"subject", Dim::Subject},
    {"year", Dim::Year},       {"month", Dim::Month},     {"rating", Dim::Rating},
    {"rejected", Dim::Rejected}, {"picked", Dim::Picked}, {"edited", Dim::Edited},
    {"developed", Dim::Developed}, {"source", Dim::Source},   {"color_label", Dim::ColorLabel}, {"keyword", Dim::Keyword},
    {"developed_in", Dim::DevelopedIn}, {"edited_in", Dim::EditedIn},
    {"exposure_program", Dim::ExposureProgram}, {"picture_style", Dim::PictureStyle},
    {"file_kind", Dim::FileKind}, {"lens_kind", Dim::LensKind}, {"make", Dim::Make},
    {"unreadable", Dim::Unreadable}};

struct NumName { const char* name; NumDim dim; };
constexpr NumName kNums[] = {{"focal_length", NumDim::FocalLength}, {"focal_length_effective", NumDim::FocalLengthEffective},
                             {"aperture", NumDim::Aperture},
                             {"iso", NumDim::Iso}, {"shutter_speed", NumDim::ShutterSpeed},
                             {"exposure_compensation", NumDim::ExposureCompensation}};

struct MeasureName { const char* name; Measure what; };
constexpr MeasureName kMeasures[] = {
    {"count", Measure::Count},
    {"median_focal_length", Measure::MedianFocalLength},
    {"median_aperture", Measure::MedianAperture},
    {"median_iso", Measure::MedianIso},
    {"median_shutter_speed", Measure::MedianShutterSpeed},
    {"median_focal_length_35", Measure::MedianFocalLength35},
    {"median_focal_length_effective", Measure::MedianFocalLengthEffective},
    {"median_focal_length_35_effective", Measure::MedianFocalLength35Effective},
    {"median_exposure_compensation", Measure::MedianExposureCompensation},
    {"average_rating", Measure::AverageRating},
    {"edited_rate", Measure::EditedRate},
    {"developed_rate", Measure::DevelopedRate},
    {"rejected_rate", Measure::RejectedRate},
    {"picked_rate", Measure::PickedRate},
    {"keyword_rate", Measure::KeywordRate}};

constexpr const char* kOperations[] = {"describe", "load", "count", "histogram", "matrix", "summary", "compare", "profile", "profile_changes", "profile_by_context", "quality", "places", "drift", "timeline", "overview", "breakdown", "top_focals", "set_context_rules", "context_rules", "keyword_usage"};

const Dim* dimByName(const std::string& n) {
    for (const DimName& e : kDims) if (n == e.name) return &e.dim;
    return nullptr;
}
const NumDim* numByName(const std::string& n) {
    for (const NumName& e : kNums) if (n == e.name) return &e.dim;
    return nullptr;
}

[[noreturn]] void fail(const char* code, const std::string& message) { throw RequestError{code, message}; }

// Reading a request

std::vector<std::string> readStrings(const json& v, const std::string& where) {
    if (!v.is_array()) fail("bad_request", where + " must be an array");
    std::vector<std::string> out;
    for (const json& e : v) {
        if (e.is_string()) out.push_back(e.get<std::string>());
        else if (e.is_boolean()) out.push_back(e.get<bool>() ? "true" : "false");
        else if (e.is_number_integer()) out.push_back(std::to_string(e.get<long long>()));
        else fail("bad_request", where + " holds a value that is not a text, a whole number or a boolean");
    }
    return out;
}

std::vector<Range> readRanges(const json& v, const std::string& where) {
    if (!v.is_array()) fail("bad_request", where + " must be an array of {min, max, label}");
    std::vector<Range> out;
    for (const json& e : v) {
        if (!e.is_object() || !e.contains("min") || !e.contains("max") || !e["min"].is_number() || !e["max"].is_number())
            fail("bad_request", where + " holds a range without numeric min and max");
        Range r;
        r.min = e["min"].get<double>();
        r.max = e["max"].get<double>();
        r.label = e.value("label", std::string());
        out.push_back(r);
    }
    return out;
}

Filter readQuery(const json& q) {
    Filter f;
    if (q.is_null()) return f;  // no query: every photo
    if (!q.is_object()) fail("bad_request", "query must be an object");
    for (const auto& entry : q.items()) {
        const std::string& key = entry.key();
        const json& v = entry.value();
        if (key == "excluded_cameras") f.excludedCameras = readStrings(v, key);
        else if (key == "owned_cameras") f.ownedCameras = readStrings(v, key);
        else if (key == "drop_unknown_camera") {
            if (!v.is_boolean()) fail("bad_request", key + " must be true or false");
            f.dropUnknownCamera = v.get<bool>();
        }
        else if (key == "filters") {
            if (!v.is_object()) fail("bad_request", "filters must be an object");
            for (const auto& fe : v.items()) {
                const std::string& name = fe.key();
                if (name == "place") {  // grid squares: {"step":0.1,"cells":[[lat_index,lon_index],...]}
                    const json& pv = fe.value();
                    if (!pv.is_object() || !pv.contains("cells") || !pv["cells"].is_array()) fail("bad_request", "filters.place must be {step, cells}");
                    if (pv.contains("step")) {
                        if (!pv["step"].is_number() || pv["step"].get<double>() < 0.0001 || pv["step"].get<double>() > 90)
                            fail("bad_request", "filters.place.step must be a number of degrees between 0.0001 and 90");
                        f.placeStep = pv["step"].get<double>();
                    }
                    for (const json& c : pv["cells"]) {
                        if (!c.is_array() || c.size() != 2 || !c[0].is_number_integer() || !c[1].is_number_integer())
                            fail("bad_request", "filters.place.cells holds [lat_index, lon_index] pairs of whole numbers");
                        f.placeCells.emplace_back(c[0].get<std::int64_t>(), c[1].get<std::int64_t>());
                    }
                } else if (name == "year" && fe.value().is_object()) {  // a period rather than a list of years
                    const json& p = fe.value();
                    if (p.contains("from")) f.yearFrom = p["from"].get<int>();
                    if (p.contains("to")) f.yearTo = p["to"].get<int>();
                } else if (const Dim* d = dimByName(name)) {
                    f.categories[*d] = readStrings(fe.value(), "filters." + name);
                } else if (const NumDim* n = numByName(name)) {
                    f.ranges[*n] = readRanges(fe.value(), "filters." + name);
                } else {
                    fail("bad_request", "unknown filter: " + name);
                }
            }
        } else {
            fail("bad_request", "unknown query field: " + key);
        }
    }
    return f;
}

json writeQuery(const Filter& f) {
    json q = json::object();
    if (!f.excludedCameras.empty()) q["excluded_cameras"] = f.excludedCameras;
    if (!f.ownedCameras.empty()) q["owned_cameras"] = f.ownedCameras;
    if (f.dropUnknownCamera) q["drop_unknown_camera"] = true;
    json filters = json::object();
    for (const auto& entry : f.categories) {
        if (entry.second.empty()) continue;
        for (const DimName& e : kDims)
            if (e.dim == entry.first) filters[e.name] = entry.second;
    }
    for (const auto& entry : f.ranges) {
        if (entry.second.empty()) continue;
        json list = json::array();
        for (const Range& r : entry.second) list.push_back({{"min", r.min}, {"max", r.max}, {"label", r.label}});
        for (const NumName& e : kNums)
            if (e.dim == entry.first) filters[e.name] = list;
    }
    if (!f.placeCells.empty()) {
        json cells = json::array();
        for (const auto& c : f.placeCells) cells.push_back({c.first, c.second});
        filters["place"] = {{"step", f.placeStep}, {"cells", cells}};
    }
    if (f.yearFrom || f.yearTo) {
        json period = json::object();
        if (f.yearFrom) period["from"] = *f.yearFrom;
        if (f.yearTo) period["to"] = *f.yearTo;
        filters["year"] = period;  // a period wins over a list of years: the UI offers only one of the two
    }
    if (!filters.empty()) q["filters"] = filters;
    return q;
}

ContextRules readContextRules(const json& v) {
    if (!v.is_object()) fail("bad_request", "rules must be an object");
    ContextRules out;
    if (v.contains("version")) {
        if (!v["version"].is_number_integer() || v["version"].get<int>() < 1) fail("bad_request", "rules.version must be a whole number from 1");
        out.version = v["version"].get<int>();  // a newer one is read as well as possible: unknown fields are ignored
    }
    if (v.contains("priority")) {
        const std::string p = v["priority"].is_string() ? v["priority"].get<std::string>() : std::string();
        if (p != "keywords" && p != "folder") fail("bad_request", "rules.priority must be \"keywords\" or \"folder\"");
        out.keywordsFirst = p == "keywords";
    }
    if (!v.contains("rules")) return out;
    if (!v["rules"].is_array()) fail("bad_request", "rules.rules must be an array");
    for (const json& r : v["rules"]) {
        if (!r.is_object() || !r.contains("context") || !r["context"].is_string() || r["context"].get<std::string>().empty())
            fail("bad_request", "a rule needs a non-empty context");
        ContextRule rule;
        rule.context = r["context"].get<std::string>();
        if (r.contains("keywords")) rule.keywords = readStrings(r["keywords"], "rules.rules[].keywords");
        out.rules.push_back(std::move(rule));
    }
    return out;
}

json writeContextRules(const ContextRules& rules) {
    json list = json::array();
    for (const ContextRule& r : rules.rules) list.push_back({{"context", r.context}, {"keywords", r.keywords}});
    return {{"version", rules.version}, {"priority", rules.keywordsFirst ? "keywords" : "folder"}, {"rules", list}};
}

Axis readAxis(const json& req, const char* field) {
    if (!req.contains(field) || !req[field].is_string()) fail("bad_request", std::string(field) + " is required (a dimension name)");
    const std::string name = req[field].get<std::string>();
    if (const Dim* d = dimByName(name)) return Axis::category(*d);
    if (const NumDim* n = numByName(name)) {
        // The caller's own buckets (a host that groups focal lengths its own way), else the engine's.
        const std::string key = std::string(field) + "_ranges";
        return Axis::buckets(*n, req.contains(key) ? readRanges(req[key], key) : std::vector<Range>{});
    }
    fail("bad_request", "unknown dimension: " + name);
}

// Writing a result

json statJson(const Stat& s) {
    return {{"value", s.value ? json(*s.value) : json(nullptr)}, {"known", s.known}, {"total", s.total}};
}

json rowsJson(const std::vector<CountRow>& rows) {
    json a = json::array();
    for (const CountRow& r : rows) {
        json o = {{"key", r.label}, {"count", r.count}};
        if (r.range) { o["min"] = r.range->min; o["max"] = r.range->max; }
        a.push_back(o);
    }
    return a;
}

json countsJson(const Counts& c) {
    return {{"total", c.total}, {"known", c.known}, {"absent", c.absent}, {"unusable", c.unusable}, {"outside", c.outside}, {"rows", rowsJson(c.rows)}};
}

json summaryJson(const Summary& s) {
    return {{"photos", s.photos},
            {"median_focal_length", statJson(s.focalLength)}, {"median_aperture", statJson(s.aperture)},
            {"median_iso", statJson(s.iso)}, {"median_shutter_speed", statJson(s.shutterSpeed)},
            {"average_rating", statJson(s.rating)}, {"edited_rate", statJson(s.edited)},
            {"rejected_rate", statJson(s.rejected)}, {"picked_rate", statJson(s.picked)},
            {"keyword_rate", statJson(s.keyword)},
            {"top_focal_lengths", rowsJson(s.topFocalLengths)}, {"top_lenses", rowsJson(s.topLenses)},
            {"top_keywords", rowsJson(s.topKeywords)}, {"top_sources", rowsJson(s.topSources)},
            {"top_color_labels", rowsJson(s.topColorLabels)}};
}

json gearJson(const std::vector<GearSpan>& gear) {
    json a = json::array();
    for (const GearSpan& g : gear)
        a.push_back({{"key", g.label}, {"shots", g.shots}, {"first_year", g.firstYear ? json(g.firstYear) : json(nullptr)},
                     {"last_year", g.lastYear ? json(g.lastYear) : json(nullptr)}});
    return a;
}

json observationsJson(const std::vector<Observation>& observations) {
    json a = json::array();
    for (const Observation& o : observations)
        a.push_back({{"kind", o.kind}, {"subject", o.subject}, {"value", o.value}, {"share", o.share}, {"expected", o.expected}, {"shots", o.shots}});
    return a;
}

json profileChangesJson(const std::vector<ProfileChange>& changes) {
    json a = json::array();
    for (const ProfileChange& c : changes)
        a.push_back({{"kind", c.kind}, {"before", c.before}, {"after", c.after}, {"subject_before", c.subjectBefore},
                     {"subject_after", c.subjectAfter}, {"shots_before", c.shotsBefore}, {"shots_after", c.shotsAfter}});
    return a;
}

json focalUsageJson(const std::vector<FocalUsage>& usage) {
    json a = json::array();
    for (const FocalUsage& u : usage) {
        const auto num = [](const std::optional<double>& v) { return v ? json(*v) : json(nullptr); };
        a.push_back({{"label", u.label}, {"shots", u.shots}, {"known", u.known}, {"computed", u.computed}, {"estimated", u.estimated}, {"lowest", num(u.lowest)}, {"median", num(u.median)},
                     {"highest", num(u.highest)}, {"top", rowsJson(u.top)}, {"ranges", countsJson(u.ranges)}});
    }
    return a;
}

json focalPairingsJson(const std::vector<FocalPairing>& pairings) {
    json a = json::array();
    for (const FocalPairing& f : pairings) {
        const auto num = [](const std::optional<double>& v) { return v ? json(*v) : json(nullptr); };
        a.push_back({{"make", f.make}, {"camera", f.camera}, {"lens", f.lens}, {"shots", f.shots}, {"known", f.known}, {"computed", f.computed}, {"estimated", f.estimated},
                     {"lowest", num(f.lowest)}, {"median", num(f.median)}, {"highest", num(f.highest)}, {"top", rowsJson(f.top)}});
    }
    return a;
}

json profileJson(const Profile& p) {
    json styles = json::array();
    for (const CameraStyles& c : p.stylesByCamera) styles.push_back({{"camera", c.camera}, {"shots", c.shots}, {"styles", rowsJson(c.styles)}});
    return {{"photos", p.photos}, {"shots", p.shots},
            {"developed_rate", statJson(p.developed)}, {"edited_rate", statJson(p.edited)}, {"rejected_rate", statJson(p.rejected)}, {"picked_rate", statJson(p.picked)},
            {"average_rating", statJson(p.rating)},
            {"median_focal_length", statJson(p.focalLength)}, {"median_focal_length_35", statJson(p.focalLength35)},
            {"median_focal_length_effective", statJson(p.focalLengthEffective)},
            {"median_focal_length_35_effective", statJson(p.focalLength35Effective)},
            {"focal_lengths_effective", countsJson(p.focalLengthsEffective)},
            {"crop_known", p.cropKnown}, {"cropped", p.cropped},
            {"median_aperture", statJson(p.aperture)}, {"median_shutter_speed", statJson(p.shutterSpeed)},
            {"median_iso", statJson(p.iso)}, {"median_exposure_compensation", statJson(p.exposureCompensation)},
            {"top_focal_lengths_35", rowsJson(p.topFocalLengths35)},
            {"focal_lengths", countsJson(p.focalLengths)}, {"apertures", countsJson(p.apertures)},
            {"shutter_speeds", countsJson(p.shutterSpeeds)}, {"isos", countsJson(p.isos)},
            {"exposure_compensations", countsJson(p.compensations)},
            {"exposure_program", countsJson(p.exposureProgram)}, {"lens_kind", countsJson(p.lensKind)},
            {"file_kind", countsJson(p.fileKind)}, {"picture_style", countsJson(p.pictureStyle)},
            {"styles_by_camera", styles},
            {"by_year", countsJson(p.byYear)}, {"by_month", countsJson(p.byMonth)},
            {"by_weekday", countsJson(p.byWeekday)}, {"by_hour", countsJson(p.byHour)},
            {"active_days", p.activeDays}, {"shots_per_active_day", statJson(p.shotsPerActiveDay)},
            {"top_focal_share", statJson(p.topFocalShare)}, {"focal_lengths_used", p.focalLengthsUsed},
            {"focal_computed", p.focalComputed}, {"focal_estimated", p.focalEstimated},
            {"cameras", gearJson(p.cameras)}, {"makes", gearJson(p.makes)}, {"lenses", gearJson(p.lenses)},
            {"focal_by_lens", focalUsageJson(p.focalByLens)}, {"focal_by_camera", focalUsageJson(p.focalByCamera)},
            {"focal_by_make", focalPairingsJson(p.focalByMake)},
            {"observations", observationsJson(p.observations)},
            {"contexts", countsJson(p.contexts)}, {"subjects", countsJson(p.subjects)}};
}

json profilesByContextJson(const ProfilesByContext& r) {
    json contexts = json::array();
    for (const ContextProfile& c : r.contexts)
        contexts.push_back({{"context", c.context}, {"profile", profileJson(c.profile)}, {"against_rest", profileChangesJson(c.againstRest)}});
    return {{"all", profileJson(r.all)}, {"with_context", r.withContext}, {"without_context", r.withoutContext},
            {"unreadable_context", r.unreadableContext}, {"ambiguous", r.ambiguous}, {"contexts", contexts}};
}

json qualityJson(const Quality& q) {
    json fields = json::array(), groups = json::array();
    for (const FieldQuality& f : q.fields)
        fields.push_back({{"field", f.field}, {"group", f.group}, {"known", f.known}, {"absent", f.absent}, {"unusable", f.unusable}, {"known_rate", f.knownRate}});
    for (const GroupQuality& g : q.groups)
        groups.push_back({{"group", g.group}, {"fields", g.fields}, {"complete", g.complete}, {"empty", g.empty}});
    return {{"photos", q.photos}, {"fields", fields}, {"groups", groups},
            {"keyword_rules", {{"active", q.keywordRules}, {"with_keywords", q.photosWithKeywords}, {"unassociated", q.keywordsUnassociated},
                              {"ambiguous", q.keywordsAmbiguous}}}};
}

json matrixJson(const Matrix& m) {
    json cells = json::array();
    const std::size_t cols = m.colLabels.size();
    for (std::size_t r = 0; r < m.rowLabels.size(); ++r) {
        json line = json::array();
        for (std::size_t c = 0; c < cols; ++c) {
            const Cell& cell = m.cells[r * cols + c];
            json o = statJson(cell.stat);
            o["photos"] = cell.photos;
            line.push_back(o);
        }
        cells.push_back(line);
    }
    return {{"rows", m.rowLabels}, {"cols", m.colLabels}, {"cells", cells},
            {"classified", m.classified}, {"unclassified", m.unclassified}};
}

}  // namespace

std::string Engine::call(std::string_view text) {
    json id = nullptr;
    const auto reply = [&id](bool ok, json body) {
        json r = {{"v", kApiVersion}, {"id", id}, {"ok", ok}};
        r[ok ? "result" : "error"] = std::move(body);
        return r.dump();
    };
    try {
        const json req = json::parse(text.begin(), text.end(), nullptr, false);
        if (req.is_discarded()) fail("bad_json", "the request is not valid JSON");
        if (!req.is_object()) fail("bad_request", "the request must be an object");
        if (req.contains("id")) id = req["id"];
        if (req.contains("v") && (!req["v"].is_number_integer() || req["v"].get<int>() != kApiVersion))
            fail("unsupported_version", "this engine speaks version " + std::to_string(kApiVersion));
        if (!req.contains("op") || !req["op"].is_string()) fail("bad_request", "op is required");
        const std::string op = req["op"].get<std::string>();
        const json noQuery = nullptr;
        const auto query = [&](const char* field) { return readQuery(req.contains(field) ? req[field] : noQuery); };

        if (op == "describe") {
            json dims = json::array(), nums = json::array(), meas = json::array(), ops = json::array();
            for (const DimName& e : kDims) dims.push_back(e.name);
            for (const NumName& e : kNums) nums.push_back(e.name);
            for (const MeasureName& e : kMeasures) meas.push_back(e.name);
            for (const char* e : kOperations) ops.push_back(e);
            return reply(true, {{"api_version", kApiVersion}, {"engine_version", version()},
                                {"loaded", data_ != nullptr}, {"rows", data_ ? data_->rows() : 0},
                                {"dimensions", dims}, {"numeric_dimensions", nums},
                                {"measures", meas}, {"operations", ops}});
        }
        if (op == "load") {
            if (!req.contains("dataset")) fail("bad_request", "dataset is required");
            const LoadReport rep = loadDatasetJson(req["dataset"].dump());
            if (!rep.ok) fail("bad_dataset", rep.error);
            return reply(true, {{"rows", rep.rows}, {"warnings", rep.warnings}});
        }
        if (op == "set_context_rules") {
            if (!req.contains("rules")) fail("bad_request", "rules is required");
            setContextRules(readContextRules(req["rules"]));
            return reply(true, {{"rules", rules_.rules.size()}});
        }
        if (op == "context_rules") return reply(true, writeContextRules(rules_));
        if (!data_) fail("no_dataset", "load a dataset first");

        if (op == "count") {
            const Filter f = query("query");
            json known = json::object();
            std::size_t total = 0;
            for (const DimName& e : kDims) {
                const Counts c = count(f, e.dim);
                known[e.name] = c.known;
                total = c.total;
            }
            return reply(true, {{"total", total}, {"known", known}});
        }
        if (op == "histogram") {
            const Filter f = query("query");
            if (!req.contains("dim") || !req["dim"].is_string()) fail("bad_request", "dim is required");
            const std::string name = req["dim"].get<std::string>();
            if (const NumDim* n = numByName(name))
                return reply(true, countsJson(histogram(f, *n, req.contains("ranges") ? readRanges(req["ranges"], "ranges") : std::vector<Range>{})));
            if (const Dim* d = dimByName(name)) return reply(true, countsJson(count(f, *d)));
            fail("bad_request", "unknown dimension: " + name);
        }
        if (op == "matrix") {
            const Filter f = query("query");
            Measure what = Measure::Count;
            if (req.contains("measure")) {
                bool found = false;
                for (const MeasureName& e : kMeasures)
                    if (req["measure"] == e.name) { what = e.what; found = true; }
                if (!found) fail("bad_request", "unknown measure");
            }
            const Matrix m = matrix(f, readAxis(req, "rows"), readAxis(req, "cols"), what);
            if (!m.error.empty()) fail("bad_request", m.error);
            return reply(true, matrixJson(m));
        }
        if (op == "places") {
            double step = 0.1;
            if (req.contains("step")) {
                if (!req["step"].is_number() || req["step"].get<double>() < 0.0001 || req["step"].get<double>() > 90)
                    fail("bad_request", "step must be a number of degrees between 0.0001 and 90");
                step = req["step"].get<double>();
            }
            const Places pl = places(query("query"), step);
            json cells = json::array();
            for (const PlaceCell& c : pl.cells) cells.push_back({{"lat_index", c.latIndex}, {"lon_index", c.lonIndex}, {"photos", c.photos}});
            return reply(true, {{"step", pl.step}, {"total", pl.total}, {"located", pl.located}, {"cells", cells}});
        }
        if (op == "drift") {
            const Drift dr = drift(query("query"));
            json years = json::array(), words = json::array();
            for (const YearFigures& y : dr.years)
                years.push_back({{"year", y.year}, {"photos", y.photos}, {"average_rating", statJson(y.rating)},
                                 {"edited_rate", statJson(y.edited)}, {"rejected_rate", statJson(y.rejected)}, {"keyword_known", y.keywordKnown}});
            for (const KeywordYears& k : dr.keywords) words.push_back({{"keyword", k.keyword}, {"photos", k.photos}, {"per_year", k.perYear}});
            return reply(true, {{"years", years}, {"keywords", words}});
        }
        if (op == "overview") {
            const Overview o = overview(query("query"));
            return reply(true, {{"photos", o.photos}, {"first", o.first}, {"last", o.last}, {"cameras", o.cameras}, {"lenses", o.lenses},
                                {"focal_lengths", o.focalLengths}, {"exif_usable", o.exifUsable}, {"incomplete", o.incomplete}, {"with_library", o.withLibrary}});
        }
        if (op == "breakdown") {
            if (!req.contains("dim") || !req["dim"].is_string()) fail("bad_request", "dim is required");
            const Dim* dm = dimByName(req["dim"].get<std::string>());
            if (!dm) fail("bad_request", "unknown dimension: " + req["dim"].get<std::string>());
            std::size_t limit = 15;
            if (req.contains("limit")) {
                if (!req["limit"].is_number_integer() || req["limit"].get<int>() < 1 || req["limit"].get<int>() > 500)
                    fail("bad_request", "limit must be a whole number from 1 to 500");
                limit = static_cast<std::size_t>(req["limit"].get<int>());
            }
            const Breakdown b = breakdown(query("query"), *dm, limit);
            json rows = json::array();
            for (const BreakdownRow& r : b.rows)
                rows.push_back({{"key", r.label}, {"photos", r.photos}, {"average_rating", statJson(r.rating)},
                                {"edited_rate", statJson(r.edited)}, {"rejected_rate", statJson(r.rejected)}});
            return reply(true, {{"total", b.total}, {"rows", rows}});
        }
        if (op == "top_focals") {
            std::size_t limit = 12;
            if (req.contains("limit")) {
                if (!req["limit"].is_number_integer() || req["limit"].get<int>() < 1 || req["limit"].get<int>() > 200)
                    fail("bad_request", "limit must be a whole number from 1 to 200");
                limit = static_cast<std::size_t>(req["limit"].get<int>());
            }
            return reply(true, {{"rows", rowsJson(topFocals(query("query"), limit))}});
        }
        if (op == "timeline") {
            const Timeline tl = timeline(query("query"));
            json cams = json::array();
            for (const CameraSpanYears& c : tl.cameras)
                cams.push_back({{"camera", c.camera}, {"shots", c.shots}, {"years", c.years}, {"first", c.first}, {"last", c.last}});
            return reply(true, {{"first_year", tl.firstYear}, {"last_year", tl.lastYear}, {"cameras", cams}});
        }
        if (op == "keyword_usage") {
            json rows = json::array();
            for (const KeywordUse& k : keywordUsage(query("query"))) rows.push_back({{"keyword", k.keyword}, {"photos", k.photos}, {"context", k.context}});
            return reply(true, {{"rows", rows}});
        }
        if (op == "summary") return reply(true, summaryJson(summary(query("query"))));
        if (op == "profile") return reply(true, profileJson(profile(query("query"))));
        if (op == "profile_changes") return reply(true, {{"changes", profileChangesJson(profileChanges(query("query_a"), query("query_b")))}});
        if (op == "profile_by_context") return reply(true, profilesByContextJson(profilesByContext(query("query"))));
        if (op == "quality") return reply(true, qualityJson(quality(query("query"))));
        if (op == "compare")
            return reply(true, {{"a", summaryJson(summary(query("query_a")))}, {"b", summaryJson(summary(query("query_b")))}});
        fail("unknown_op", "unknown operation: " + op);
    } catch (const RequestError& e) {
        return reply(false, {{"code", e.code}, {"message", e.message}});
    } catch (const std::exception& e) {  // for instance a number of the wrong type inside a valid request
        return reply(false, {{"code", "bad_request"}, {"message", e.what()}});
    }
}

std::string contextRulesToJson(const ContextRules& rules) { return writeContextRules(rules).dump(); }

bool contextRulesFromJson(const std::string& text, ContextRules& out, std::string* error) {
    try {
        out = readContextRules(json::parse(text));
        return true;
    } catch (const RequestError& e) {
        if (error) *error = e.message;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
    }
    return false;
}

std::string filterToJson(const Filter& filter) { return writeQuery(filter).dump(); }

bool filterFromJson(const std::string& text, Filter& out, std::string* error) {
    try {
        out = readQuery(json::parse(text));
        return true;
    } catch (const RequestError& e) {
        if (error) *error = e.message;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
    }
    return false;
}

}  // namespace sillage

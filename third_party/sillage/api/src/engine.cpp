// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/engine.h"

#include <algorithm>

#include "sillage/json_dataset.h"
#include "sillage/text.h"

namespace sillage {

namespace {
const Dataset& emptyDataset() {
    static const Dataset none;
    return none;
}
}  // namespace

void Engine::derive() { data_ = rules_.rules.empty() ? source_ : applyContextRules(source_, rules_); }

void Engine::load(DatasetPtr data) {
    source_ = std::move(data);
    derive();
}

void Engine::setContextRules(ContextRules rules) {
    rules_ = std::move(rules);
    derive();
}

std::vector<KeywordUse> Engine::keywordUsage(const Filter& f) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return sillage::keywordUsage(d, select(d, f), rules_);
}

LoadReport Engine::loadDatasetJson(std::string_view text) {
    LoadReport report;
    ImportResult r = importDatasetJson(text);
    report.warnings = std::move(r.warnings);
    if (!r.dataset) {
        report.error = r.error;  // the previous dataset stays in place
        return report;
    }
    report.ok = true;
    report.rows = r.dataset->rows();
    load(std::move(r.dataset));
    return report;
}

Counts Engine::count(const Filter& f, Dim dim) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return countBy(d, select(d, f), dim);
}

Counts Engine::histogram(const Filter& f, NumDim dim, const std::vector<Range>& ranges) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return sillage::histogram(d, select(d, f), dim, ranges);
}

Matrix Engine::matrix(const Filter& f, const Axis& rows, const Axis& cols, Measure what) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return crossTab(d, select(d, f), rows, cols, what);
}

Summary Engine::summary(const Filter& f) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return summarize(d, select(d, f));
}

Breakdown Engine::breakdown(const Filter& f, Dim dim, std::size_t limit) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return breakdownOf(d, select(d, f), dim, limit);
}

Overview Engine::overview(const Filter& f) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return overviewOf(d, select(d, f));
}

std::vector<CountRow> Engine::topFocals(const Filter& f, std::size_t limit) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return topFocalLengths(d, select(d, f), limit);
}

Places Engine::places(const Filter& f, double step) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return placesOf(d, select(d, f), step);
}

Drift Engine::drift(const Filter& f, std::size_t topKeywords) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return driftOf(d, select(d, f), topKeywords);
}

Timeline Engine::timeline(const Filter& f) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return cameraTimeline(d, select(d, f));
}

Quality Engine::quality(const Filter& f) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return sillage::quality(d, select(d, f));
}

Profile Engine::profile(const Filter& f) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return sillage::profile(d, select(d, f));
}

ProfilesByContext Engine::profilesByContext(const Filter& f) const {
    const Dataset& d = data_ ? *data_ : emptyDataset();
    return sillage::profilesByContext(d, select(d, f));
}

std::vector<int> Engine::years() const {
    std::vector<int> out;
    for (const CountRow& r : count(Filter{}, Dim::Year).rows)
        if (const auto year = text::toInt(r.label)) out.push_back(*year);
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<ProfileChange> Engine::profileChanges(const Filter& before, const Filter& after) const {
    return compareProfiles(profile(before), profile(after));
}

}  // namespace sillage

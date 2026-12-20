// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// The engine as a host sees it: one dataset in, typed calculations out, and the same operations
// behind a JSON dispatcher (`call`). The JSON form is built on the typed form, never beside it.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "sillage/analysis.h"
#include "sillage/context_rules.h"

namespace sillage {

struct LoadReport {
    bool ok = false;
    std::string error;                  // set when ok is false
    std::size_t rows = 0;
    std::vector<std::string> warnings;  // skipped columns or folders
};

// A filter as the JSON `query` of the requests (see docs/en/API.md): what a program keeps to apply it again later, such as
// "my cameras". `filterFromJson` returns false and a message when the text is not a valid query; `out` is then untouched.
std::string filterToJson(const Filter& filter);
bool filterFromJson(const std::string& text, Filter& out, std::string* error = nullptr);

// The keyword rules as JSON (see docs/en/API.md): what a program keeps in its configuration. `contextRulesFromJson` returns
// false and a message when the text is not valid; `out` is then untouched.
std::string contextRulesToJson(const ContextRules& rules);
bool contextRulesFromJson(const std::string& text, ContextRules& out, std::string* error = nullptr);

class Engine {
public:
    // Incremented only when the JSON contract breaks; additions keep the same version.
    static constexpr int kApiVersion = 1;

    void load(DatasetPtr data);
    // The keyword rules that give the `context` dimension (see context_rules.h). They are kept across loads: set them
    // before or after a dataset, every calculation reads the context they give.
    void setContextRules(ContextRules rules);
    const ContextRules& contextRules() const { return rules_; }
    // The keywords of the photos, with the context each one gives, most used first.
    std::vector<KeywordUse> keywordUsage(const Filter& filter) const;
    LoadReport loadDatasetJson(std::string_view text);
    DatasetPtr dataset() const { return data_; }

    // Typed operations. Without a dataset they answer as if it were empty.
    Counts count(const Filter& filter, Dim dim) const;
    // The years the loaded photos were taken in, oldest first (empty when none has a date).
    std::vector<int> years() const;
    Counts histogram(const Filter& filter, NumDim dim, const std::vector<Range>& ranges = {}) const;
    Matrix matrix(const Filter& filter, const Axis& rows, const Axis& cols, Measure what) const;
    Summary summary(const Filter& filter) const;
    // Where, how the years differ, and which cameras were used when (see analysis.h).
    Places places(const Filter& filter, double step) const;
    Overview overview(const Filter& filter) const;
    Breakdown breakdown(const Filter& filter, Dim dim, std::size_t limit) const;
    std::vector<CountRow> topFocals(const Filter& filter, std::size_t limit) const;
    Drift drift(const Filter& filter, std::size_t topKeywords = 10) const;
    Timeline timeline(const Filter& filter) const;
    Quality quality(const Filter& filter) const;
    Profile profile(const Filter& filter) const;
    // What moved in the practice between two sets of shots (see `ProfileChange`).
    std::vector<ProfileChange> profileChanges(const Filter& before, const Filter& after) const;
    // The profile of the selection and one per context, with what sets each apart from the rest (see `ProfilesByContext`).
    ProfilesByContext profilesByContext(const Filter& filter) const;

    // JSON operations: one request in, one response out, never an exception. See docs/en/API.md.
    std::string call(std::string_view requestJson);

private:
    void derive();
    DatasetPtr source_;  // as loaded
    DatasetPtr data_;    // source_ with the rules applied: what every calculation reads
    ContextRules rules_;
};

}  // namespace sillage

// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// Contexts read from the keywords the photos already carry. A rule says "these keywords give this context"; a photo
// gets the context of the first rule (in the order of the list) that one of its keywords matches, so a photo has one
// context and nothing is counted twice. Keywords stay a dimension of their own for a cumulative reading. A keyword is
// matched without regard to case, accents or spacing, and its spelling is never changed.
//
// The rules are data given to the engine by the host (the application keeps them in its configuration); the engine does
// all the work, so every interface gives the same result.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "sillage/analysis.h"

namespace sillage {

struct ContextRule {
    std::string context;
    std::vector<std::string> keywords;
};

struct ContextRules {
    int version = 1;  // of this description, so that a field can be added later (a parent, for one)
    // Which source gives the context of a photo when both have one: the keyword rules (true) or the folder context file.
    // The other source fills the photos the first one says nothing about.
    bool keywordsFirst = true;
    std::vector<ContextRule> rules;
};

// A copy of the dataset whose `context` column follows the rules (see `Dataset`). With no rule, `context` is the one of
// the folder context files again. A null dataset stays null.
DatasetPtr applyContextRules(const DatasetPtr& data, const ContextRules& rules);

// A keyword of the selection as written in the photos, how many photos carry it, and the context the rules give it
// (empty when no rule lists it). Most used first, equal counts in byte order.
struct KeywordUse {
    std::string keyword;
    std::size_t photos = 0;
    std::string context;
};
std::vector<KeywordUse> keywordUsage(const Dataset& data, const Selection& selection, const ContextRules& rules);

}  // namespace sillage

// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/context_rules.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <unordered_map>

#include "sillage/text.h"

namespace sillage {

namespace {

constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();

// The first rule that lists each keyword, by comparison key.
std::unordered_map<std::string, std::size_t> ruleOfKeyword(const ContextRules& rules) {
    std::unordered_map<std::string, std::size_t> out;
    for (std::size_t r = 0; r < rules.rules.size(); ++r)
        for (const std::string& k : rules.rules[r].keywords) {
            const std::string key = text::fold(k);
            if (!key.empty()) out.emplace(key, r);  // emplace keeps the first
        }
    return out;
}

// The rule index of each entry of a keyword dictionary.
std::vector<std::size_t> ruleOfEntries(const std::vector<std::string>& dictionary, const ContextRules& rules) {
    const auto byKey = ruleOfKeyword(rules);
    std::vector<std::size_t> out(dictionary.size(), kNone);
    for (std::size_t c = 0; c < dictionary.size(); ++c) {
        const auto it = byKey.find(text::fold(dictionary[c]));
        if (it != byKey.end()) out[c] = it->second;
    }
    return out;
}

template <class C>
Value<std::string> textValue(const C& column, std::size_t i) {
    Value<std::string> v;
    v.state = column.state(i);
    if (v.isKnown()) v.value = column.text(i);
    return v;
}

}  // namespace

DatasetPtr applyContextRules(const DatasetPtr& in, const ContextRules& rules) {
    if (!in) return in;
    auto out = std::make_shared<Dataset>(*in);
    Dataset& d = *out;
    d.keywordRules = !rules.rules.empty();
    d.keywordContext = DictColumn();
    d.keywordAmbiguous = Column<bool>();
    d.context = DictColumn();
    const std::vector<std::size_t> ruleOf = d.keywordRules ? ruleOfEntries(d.keywords.dictionary(), rules) : std::vector<std::size_t>();
    for (std::size_t i = 0; i < d.rows(); ++i) {
        Value<std::string> fromKeywords;  // absent: the rules say nothing
        Value<bool> ambiguous;
        if (d.keywordRules) {
            if (d.keywords.known(i)) {
                std::size_t best = kNone;
                bool several = false;  // keywords of more than one rule: the first rule wins, and the photo says it was a choice
                for (const int code : d.keywords.codes(i)) {
                    const std::size_t r = ruleOf[static_cast<std::size_t>(code)];
                    if (r == kNone) continue;
                    if (best != kNone && r != best) several = true;
                    best = std::min(best, r);
                }
                if (best != kNone) fromKeywords = Value<std::string>::known(rules.rules[best].context);
                ambiguous = Value<bool>::known(several);
            } else {
                fromKeywords.state = d.keywords.state(i);  // keywords unknown or unreadable: the rules cannot tell
            }
        }
        const Value<std::string> fromFolder = textValue(d.folderContext, i);
        const Value<std::string>& first = rules.keywordsFirst ? fromKeywords : fromFolder;
        const Value<std::string>& second = rules.keywordsFirst ? fromFolder : fromKeywords;
        Value<std::string> resolved;
        if (first.isKnown()) resolved = first;
        else if (second.isKnown()) resolved = second;
        else if (first.state == State::Unusable || second.state == State::Unusable) resolved = Value<std::string>::unusable();
        d.keywordContext.push(fromKeywords);
        d.keywordAmbiguous.push(ambiguous);
        d.context.push(resolved);
    }
    return out;
}

std::vector<KeywordUse> keywordUsage(const Dataset& data, const Selection& selection, const ContextRules& rules) {
    const std::vector<std::string>& dictionary = data.keywords.dictionary();
    std::vector<std::size_t> photos(dictionary.size(), 0);
    for (const std::uint32_t row : selection) {
        if (!data.keywords.known(row)) continue;
        for (const int code : data.keywords.codes(row)) ++photos[static_cast<std::size_t>(code)];
    }
    const std::vector<std::size_t> ruleOf = ruleOfEntries(dictionary, rules);
    std::vector<KeywordUse> out;
    for (std::size_t c = 0; c < dictionary.size(); ++c) {
        if (photos[c] == 0) continue;
        out.push_back({dictionary[c], photos[c], ruleOf[c] == kNone ? std::string() : rules.rules[ruleOf[c]].context});
    }
    std::sort(out.begin(), out.end(), [](const KeywordUse& a, const KeywordUse& b) {
        return a.photos != b.photos ? a.photos > b.photos : a.keyword < b.keyword;
    });
    return out;
}

}  // namespace sillage

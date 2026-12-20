// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/context.h"

#include <algorithm>

#include <nlohmann/json.hpp>

#include "sillage/text.h"

namespace sillage {

namespace {

constexpr int kCurrentSchema = 2;  // the version written and fully known

// A text field: the trimmed string, or nothing when it is absent, not a string, or empty.
std::string textOf(const nlohmann::json& o, const char* key) {
    const auto it = o.find(key);
    return it != o.end() && it->is_string() ? text::trim(it->get<std::string>()) : std::string();
}

std::optional<std::string> optionalText(const nlohmann::json& o, const char* key) {
    const std::string s = textOf(o, key);
    return s.empty() ? std::nullopt : std::optional<std::string>(s);
}

bool isIn(const std::vector<std::string>& list, const std::string& v) {
    return std::find(list.begin(), list.end(), v) != list.end();
}

}  // namespace

const std::vector<std::string>& knownContexts() {
    static const std::vector<std::string> v = {"LIBRE", "DECOUVERTE", "EVENEMENT", "SPECTACLE", "MISSION", "SPECIALISEE", "INCONNU"};
    return v;
}

const std::vector<std::string>& knownSubjects() {
    static const std::vector<std::string> v = {"GENERAL", "PERSONNES", "ANIMAUX", "PAYSAGE", "ARCHITECTURE", "DETAIL"};
    return v;
}

FolderContext parseContext(std::string_view bytes) {
    FolderContext fc;
    nlohmann::json o = nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, /*allow_exceptions=*/false);
    if (o.is_discarded()) {
        fc.status = "invalid";
        fc.error = "unreadable json";
        return fc;
    }
    if (!o.is_object()) {
        fc.status = "invalid";
        fc.error = "json: an object is expected at the root";
        return fc;
    }
    const auto schema = o.find("schema");
    if (schema == o.end() || !schema->is_number()) {
        fc.status = "invalid";
        fc.error = "field `schema` missing or not a number";
        return fc;
    }
    fc.schema = static_cast<int>(schema->get<double>());
    if (fc.schema > kCurrentSchema) fc.warnings.push_back("future_schema");

    const std::string ctx = text::upperAscii(textOf(o, "context"));
    if (ctx.empty()) {
        fc.status = "invalid";
        fc.error = "field `context` missing (required)";
        return fc;
    }
    fc.context = ctx;
    if (!isIn(knownContexts(), ctx)) fc.warnings.push_back("context_unknown");

    const std::string subj = text::upperAscii(textOf(o, "subject"));
    if (subj.empty()) {
        if (fc.schema >= 2) {
            fc.status = "invalid";
            fc.error = "field `subject` missing (required from schema 2)";
            return fc;
        }
        fc.warnings.push_back("subject_missing");  // an older format: the subject stays empty
    } else {
        fc.subject = subj;
        if (!isIn(knownSubjects(), subj)) fc.warnings.push_back("subject_unknown");
    }
    fc.motif = optionalText(o, "motif");
    fc.description = optionalText(o, "description");
    fc.created = optionalText(o, "created");
    fc.updated = optionalText(o, "updated");
    fc.status = "ok";
    return fc;
}

}  // namespace sillage

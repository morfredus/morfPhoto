// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// DxO PhotoLab sidecar (`photo.ext.dop`): nested tables "Name = { ... }", not XML.
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "internal.h"
#include "sillage/sidecars.h"
#include "sillage/text.h"

namespace sillage {

using detail::cleaned;
using detail::isDarktableInternalKeyword;

namespace {

// One node of a .dop: a table (keys and children), a string, a number or a boolean.
struct DopNode {
    enum Kind { Table, String, Number, Bool } kind = Table;
    std::string str;
    double num = 0;
    bool boolean = false;
    std::vector<std::string> keys;  // "" for an entry without a name
    std::vector<DopNode> children;
    const DopNode* find(const char* key) const {
        for (std::size_t i = 0; i < keys.size(); ++i)
            if (keys[i] == key) return &children[i];
        return nullptr;
    }
};

// A minimal parser, bounded in depth and size: a damaged or hostile file must never overflow the
// stack or eat the memory.
class DopParser {
public:
    explicit DopParser(std::string_view bytes) : s_(bytes) {}
    bool parse(DopNode* root) {
        skipSpace();
        // "Sidecar = { ... }": the name is ignored, the table is kept.
        if (!skipIdentifier()) return false;
        skipSpace();
        if (!take('=')) return false;
        return parseValue(root, 0);
    }

private:
    static constexpr int kMaxDepth = 64;
    static constexpr int kMaxNodes = 2000000;
    std::string_view s_;
    std::size_t pos_ = 0;
    int nodes_ = 0;

    bool atEnd() const { return pos_ >= s_.size(); }
    char peek() const { return atEnd() ? '\0' : s_[pos_]; }
    void skipSpace() {
        while (!atEnd() && (peek() == ' ' || peek() == '\t' || peek() == '\r' || peek() == '\n')) ++pos_;
    }
    bool take(char c) {
        if (peek() != c) return false;
        ++pos_;
        return true;
    }
    static bool isIdent(char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    }
    bool skipIdentifier() {
        const std::size_t start = pos_;
        while (!atEnd() && isIdent(peek())) ++pos_;
        return pos_ > start;
    }

    bool parseString(std::string* out) {
        if (!take('"')) return false;
        std::string raw;
        while (!atEnd() && peek() != '"') {
            if (peek() == '\\' && pos_ + 1 < s_.size()) ++pos_;  // an escape keeps the next character
            raw += s_[pos_++];
        }
        if (!take('"')) return false;
        *out = text::validUtf8(raw);
        return true;
    }

    bool parseValue(DopNode* node, int depth) {
        if (depth > kMaxDepth || ++nodes_ > kMaxNodes) return false;
        skipSpace();
        const char c = peek();
        if (c == '{') {
            ++pos_;
            node->kind = DopNode::Table;
            for (;;) {
                skipSpace();
                if (atEnd()) return false;
                if (take('}')) return true;
                if (take(',')) continue;  // separator: the comma may stand alone on its line
                // An entry: "Name = value", or a bare value.
                std::string key;
                const std::size_t save = pos_;
                if (isIdent(peek())) {
                    const std::size_t start = pos_;
                    skipIdentifier();
                    const std::size_t end = pos_;
                    skipSpace();
                    if (peek() == '=') {
                        ++pos_;
                        key.assign(s_.substr(start, end - start));
                    } else {
                        pos_ = save;  // it was a number or a boolean
                    }
                }
                DopNode child;
                if (!parseValue(&child, depth + 1)) return false;
                node->keys.push_back(std::move(key));
                node->children.push_back(std::move(child));
            }
        }
        if (c == '"') {
            node->kind = DopNode::String;
            return parseString(&node->str);
        }
        // number or boolean
        const std::size_t start = pos_;
        while (!atEnd() && (isIdent(peek()) || peek() == '.' || peek() == '-' || peek() == '+')) ++pos_;
        if (pos_ == start) return false;
        const std::string_view tok = s_.substr(start, pos_ - start);
        if (tok == "true" || tok == "false") {
            node->kind = DopNode::Bool;
            node->boolean = tok == "true";
            return true;
        }
        node->kind = DopNode::Number;
        const std::optional<double> n = text::toDouble(tok);
        if (!n) return false;
        node->num = *n;
        return true;
    }
};

}  // namespace

ProviderRead readSidecarDop(std::string_view bytes, int version) {
    ProviderRead r;
    r.version = version;
    if (bytes.empty() || bytes.size() > detail::kMaxSidecarBytes) return r;
    DopNode root;
    DopParser parser(bytes);
    if (!parser.parse(&root)) return r;
    // Sidecar = { Source = { Items = { { ...image... } } } }
    const DopNode* source = root.find("Source");
    const DopNode* items = source ? source->find("Items") : nullptr;
    if (!items || items->children.empty() || items->children.front().kind != DopNode::Table) return r;
    const DopNode& item = items->children.front();
    r.source = "dxo";

    if (const DopNode* n = item.find("Rating"); n && n->kind == DopNode::Number) {
        // 0 is PhotoLab's "not rated" (10,342 of the 10,418 sidecars of a real library): it says nothing, so it must not
        // hide the stars another sidecar of the same photo holds.
        const long rating = std::lround(n->num);
        if (rating >= 1 && rating <= 5) r.rating = static_cast<int>(rating);
    }
    // Keywords: a table of tables, each inner table is ONE hierarchical keyword (one string per level).
    // darktable's internal tags imported by PhotoLab are dropped.
    if (const DopNode* kw = item.find("Keywords"); kw && kw->kind == DopNode::Table) {
        r.hasKeywords = true;
        std::vector<std::string> keywords;
        for (const DopNode& k : kw->children) {
            std::string joined;
            if (k.kind == DopNode::String) {
                joined = k.str;
            } else if (k.kind == DopNode::Table) {
                for (const DopNode& level : k.children)
                    if (level.kind == DopNode::String) joined += (joined.empty() ? "" : "|") + level.str;
            }
            const std::string normalized = normalizeKeyword(joined, '|');
            if (!normalized.empty()) keywords.push_back(normalized);
        }
        for (const std::string& k : cleaned(keywords))
            if (!isDarktableInternalKeyword(k)) r.keywords.push_back(k);
    }
    // Position: decimal, as is.
    const DopNode* lat = item.find("GPSLatitude");
    const DopNode* lon = item.find("GPSLongitude");
    if (lat && lon && lat->kind == DopNode::Number && lon->kind == DopNode::Number && lat->num >= -90 && lat->num <= 90 &&
        lon->num >= -180 && lon->num <= 180) {
        r.latitude = lat->num;
        r.longitude = lon->num;
    }
    if (const DopNode* iptc = item.find("IPTC")) {
        if (const DopNode* rights = iptc->find("statusCopyrightNotice"); rights && rights->kind == DopNode::String)
            r.rights = text::nonEmpty(rights->str);
    }
    // Edited: PhotoLab writes every tool under `Settings.Base` (the applied preset, whatever the person did) and only what the
    // person changed from that preset under `Settings.Overrides`. An empty `Overrides` is a photo nobody touched, whatever
    // the rest of the file looks like. Without the table (another version of the format) the state stays unknown.
    const DopNode* settings = item.find("Settings");
    const DopNode* overrides = settings ? settings->find("Overrides") : nullptr;
    if (overrides && overrides->kind == DopNode::Table) r.edited = !overrides->children.empty();
    // The crop: `CropRect = { x, y, w, h }`, fractions of the frame (not the four edges: checked on the ratio the file also holds,
    // `CropRatio`). The person's crop is in `Overrides`; `Base` holds the preset's, normally the whole frame. A switched-off crop keeps all.
    const DopNode* base = settings ? settings->find("Base") : nullptr;
    for (const DopNode* table : {overrides, base}) {
        if (!table || table->kind != DopNode::Table) continue;
        if (const DopNode* active = table->find("CropActive"); active && active->kind == DopNode::Bool && !active->boolean) {
            r.crop = CropKept{};
            break;
        }
        const DopNode* rect = table->find("CropRect");
        if (!rect || rect->kind != DopNode::Table || rect->children.size() != 4) continue;
        double v[4];
        bool numbers = true;
        for (std::size_t i = 0; i < 4; ++i) {
            numbers = numbers && rect->children[i].kind == DopNode::Number;
            v[i] = rect->children[i].num;
        }
        if (numbers) r.crop = detail::cropOfEdges(v[0], v[1], v[0] + v[2], v[1] + v[3]);
        break;
    }
    return r;
}

}  // namespace sillage

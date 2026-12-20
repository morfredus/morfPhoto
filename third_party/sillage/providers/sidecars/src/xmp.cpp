// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// A small, bounded XMP reader. XMP is XML, but only a fixed set of properties matters here, so this
// is not a general XML parser: it reads elements, attributes, namespaces, text and entities, and
// stops at the first error keeping what was read (a truncated sidecar is still worth its content).
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "sillage/sidecars.h"
#include "sillage/text.h"

namespace sillage {

std::string XmpDocument::first(const std::string& key) const {
    const auto it = props.find(key);
    return it == props.end() || it->second.empty() ? std::string() : it->second.front();
}

namespace {

constexpr std::size_t kMaxDepth = 256;  // a legitimate XMP is a handful of levels deep
constexpr std::size_t kMaxBytes = 16u * 1024 * 1024;
constexpr std::size_t kMaxHistorySteps = 20000;  // a long history is a few hundred steps
constexpr std::string_view kRdfNs = "http://www.w3.org/1999/02/22-rdf-syntax-ns#";

// Canonical prefix of an XMP namespace. Documents choose their prefixes freely ("xap" for "xmp" in old
// files): the namespace URI is what counts.
const char* canonicalPrefix(std::string_view ns) {
    static const std::pair<std::string_view, const char*> table[] = {
        {"http://ns.adobe.com/xap/1.0/", "xmp"},
        {"http://purl.org/dc/elements/1.1/", "dc"},
        {"http://ns.adobe.com/lightroom/1.0/", "lr"},
        {"http://darktable.sf.net/", "darktable"},
        {"http://ns.adobe.com/exif/1.0/", "exif"},
        {"http://ns.adobe.com/camera-raw-settings/1.0/", "crs"},
        {"http://www.digikam.org/ns/1.0/", "digiKam"},
        {"http://ns.lightcraft.app/lc/1.0/", "lc"},
    };
    for (const auto& e : table)
        if (e.first == ns) return e.second;
    return nullptr;
}

std::string keyFor(std::string_view ns, std::string_view local) {
    const char* prefix = canonicalPrefix(ns);
    if (!prefix) return {};
    return std::string(prefix) + ":" + std::string(local);
}

void appendUtf8(std::string& out, unsigned long cp) {
    if (cp < 0x80) out += static_cast<char>(cp);
    else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
    else { out += static_cast<char>(0xF0 | (cp >> 18)); out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
}

// Decodes the five predefined entities and numeric references. False on anything else (an entity
// that was never declared is an error, as in any XML reader).
bool decodeText(std::string_view in, std::string& out) {
    out.clear();
    for (std::size_t i = 0; i < in.size();) {
        if (in[i] != '&') { out += in[i++]; continue; }
        const std::size_t semi = in.find(';', i);
        if (semi == std::string_view::npos || semi - i > 12) return false;
        const std::string_view name = in.substr(i + 1, semi - i - 1);
        if (name == "amp") out += '&';
        else if (name == "lt") out += '<';
        else if (name == "gt") out += '>';
        else if (name == "quot") out += '"';
        else if (name == "apos") out += '\'';
        else if (name.size() > 1 && name[0] == '#') {
            const bool hex = name[1] == 'x' || name[1] == 'X';
            const std::string_view digits = name.substr(hex ? 2 : 1);
            if (digits.empty()) return false;
            unsigned long cp = 0;
            for (const char c : digits) {
                int d = -1;
                if (c >= '0' && c <= '9') d = c - '0';
                else if (hex && c >= 'a' && c <= 'f') d = c - 'a' + 10;
                else if (hex && c >= 'A' && c <= 'F') d = c - 'A' + 10;
                if (d < 0) return false;
                cp = cp * (hex ? 16 : 10) + static_cast<unsigned long>(d);
                if (cp > 0x10FFFF) return false;
            }
            if (cp == 0 || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
            appendUtf8(out, cp);
        } else {
            return false;
        }
        i = semi + 1;
    }
    return true;
}

bool isNameChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
           c == '.' || c == ':' || static_cast<unsigned char>(c) >= 0x80;
}
bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
bool allSpace(std::string_view s) {
    for (const char c : s)
        if (!isSpace(c)) return false;
    return true;
}

// Brings the bytes to UTF-8: drops a UTF-8 byte order mark, converts ISO-8859-1 when the XML
// declaration says so. UTF-16 is not read (returns false).
bool toUtf8(std::string_view in, std::string& out) {
    if (in.size() >= 2 && ((static_cast<unsigned char>(in[0]) == 0xFF && static_cast<unsigned char>(in[1]) == 0xFE) ||
                           (static_cast<unsigned char>(in[0]) == 0xFE && static_cast<unsigned char>(in[1]) == 0xFF)))
        return false;
    if (in.size() >= 3 && static_cast<unsigned char>(in[0]) == 0xEF && static_cast<unsigned char>(in[1]) == 0xBB &&
        static_cast<unsigned char>(in[2]) == 0xBF)
        in.remove_prefix(3);
    bool latin1 = false;
    if (text::startsWith(in, "<?xml")) {
        const std::size_t end = in.find("?>");
        const std::string_view decl = in.substr(0, end == std::string_view::npos ? std::min<std::size_t>(in.size(), 200) : end);
        const std::size_t enc = decl.find("encoding");
        if (enc != std::string_view::npos) {
            const std::size_t q = decl.find_first_of("\"'", enc);
            if (q != std::string_view::npos) {
                const std::size_t q2 = decl.find(decl[q], q + 1);
                if (q2 != std::string_view::npos) {
                    const std::string name = text::lowerAscii(decl.substr(q + 1, q2 - q - 1));
                    latin1 = name == "iso-8859-1" || name == "latin1" || name == "iso-8859-15" || name == "windows-1252";
                }
            }
        }
    }
    out.clear();
    out.reserve(in.size());
    if (latin1) {
        for (const char c : in) appendUtf8(out, static_cast<unsigned char>(c));
    } else {
        out.assign(in);
    }
    return true;
}

struct Attribute {
    std::string qname, value;
};

// Namespace scopes: the declarations of each open element.
struct Scopes {
    std::vector<std::map<std::string, std::string>> stack;  // prefix ("" = default) -> URI
    bool resolve(const std::string& prefix, std::string& uri) const {
        if (prefix == "xml") { uri = "http://www.w3.org/XML/1998/namespace"; return true; }
        for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
            const auto f = it->find(prefix);
            if (f != it->end()) { uri = f->second; return true; }
        }
        uri.clear();
        return prefix.empty();  // no default namespace is fine; an unknown prefix is not
    }
};

}  // namespace

XmpDocument parseXmp(std::string_view bytes) {
    XmpDocument doc;
    std::string buffer;
    if (bytes.empty() || bytes.size() > kMaxBytes || !toUtf8(bytes, buffer)) return doc;
    const std::string_view s = buffer;

    Scopes scopes;
    std::vector<std::string> open;  // qualified names of the open elements, to check the end tags
    int depth = 0;
    int descDepth = -1;  // depth of the first rdf:Description
    bool inProp = false;
    int propDepth = 0;
    std::string propKey, propText;
    bool propHadItems = false;
    bool inItem = false;
    int itemDepth = 0;
    std::string itemText;

    // The three events of a pull reader, with the same rules as the reader morfPhoto used.
    const auto onStart = [&](const std::string& ns, const std::string& local, const std::vector<std::pair<std::string, std::string>>& attrs) {
        ++depth;
        if (descDepth < 0 && ns == kRdfNs && local == "Description") {
            descDepth = depth;
            doc.ok = true;
            // Short form: the properties are attributes of rdf:Description.
            for (const auto& a : attrs) {
                const std::string key = keyFor(a.first.substr(0, a.first.find('\n')), a.first.substr(a.first.find('\n') + 1));
                if (!key.empty()) doc.props[key].push_back(a.second);
            }
        } else if (descDepth >= 0 && depth == descDepth + 1) {
            // Long form: one child element per property.
            propKey = keyFor(ns, local);
            inProp = !propKey.empty();
            propDepth = depth;
            propText.clear();
            propHadItems = false;
        } else if (inProp && ns == kRdfNs && local == "li") {
            propHadItems = true;
            inItem = true;
            itemDepth = depth;
            itemText.clear();
            if (propKey == "darktable:history" && doc.history.size() < kMaxHistorySteps) {
                // One step of the development history: what the item says in its attributes.
                XmpDocument::HistoryStep step;
                for (const auto& a : attrs) {
                    const std::string key = keyFor(a.first.substr(0, a.first.find('\n')), a.first.substr(a.first.find('\n') + 1));
                    if (key == "darktable:num") step.num = text::toInt(a.second).value_or(-1);
                    else if (key == "darktable:operation") step.operation = a.second;
                    else if (key == "darktable:enabled") step.enabled = a.second == "1";
                    else if (key == "darktable:params") step.params = a.second;
                }
                if (!step.operation.empty()) doc.history.push_back(std::move(step));
            }
        }
    };
    const auto onText = [&](const std::string& t) {
        if (allSpace(t)) return;
        if (inItem) itemText += t;
        else if (inProp && depth == propDepth) propText += t;
    };
    const auto onEnd = [&]() {
        if (inItem && depth == itemDepth) {
            doc.props[propKey].push_back(text::trim(itemText));
            inItem = false;
        }
        if (inProp && depth == propDepth) {
            if (!propHadItems) doc.props[propKey].push_back(text::trim(propText));
            else doc.props[propKey];  // an empty bag stays "present": a known, empty list
            inProp = false;
        }
        --depth;
    };

    std::size_t pos = 0;
    bool failed = false;
    while (pos < s.size() && !failed) {
        if (s[pos] != '<') {  // text up to the next tag
            const std::size_t end = s.find('<', pos);
            const std::string_view run = s.substr(pos, end == std::string_view::npos ? std::string_view::npos : end - pos);
            pos = end == std::string_view::npos ? s.size() : end;
            std::string decoded;
            if (!decodeText(run, decoded)) { failed = true; break; }
            if (depth == 0) { if (!allSpace(decoded)) failed = true; continue; }
            onText(decoded);
            continue;
        }
        if (text::startsWith(s.substr(pos), "<?")) {  // declaration or processing instruction
            const std::size_t end = s.find("?>", pos + 2);
            if (end == std::string_view::npos) { failed = true; break; }
            pos = end + 2;
            continue;
        }
        if (text::startsWith(s.substr(pos), "<!--")) {
            const std::size_t end = s.find("-->", pos + 4);
            if (end == std::string_view::npos) { failed = true; break; }
            pos = end + 3;
            continue;
        }
        if (text::startsWith(s.substr(pos), "<![CDATA[")) {
            const std::size_t end = s.find("]]>", pos + 9);
            if (end == std::string_view::npos || depth == 0) { failed = true; break; }
            onText(std::string(s.substr(pos + 9, end - pos - 9)));
            pos = end + 3;
            continue;
        }
        if (text::startsWith(s.substr(pos), "<!")) {  // DOCTYPE: skipped, its entities are not read
            int bracket = 0;
            std::size_t i = pos + 2;
            for (; i < s.size(); ++i) {
                if (s[i] == '[') ++bracket;
                else if (s[i] == ']') --bracket;
                else if (s[i] == '>' && bracket <= 0) break;
            }
            if (i >= s.size()) { failed = true; break; }
            pos = i + 1;
            continue;
        }
        if (text::startsWith(s.substr(pos), "</")) {  // end tag
            const std::size_t end = s.find('>', pos);
            if (end == std::string_view::npos || open.empty()) { failed = true; break; }
            const std::string name = text::trim(s.substr(pos + 2, end - pos - 2));
            if (name != open.back()) { failed = true; break; }
            onEnd();
            open.pop_back();
            scopes.stack.pop_back();
            pos = end + 1;
            continue;
        }
        // Start tag, possibly empty: <name a="b" c='d'> or <name/>
        std::size_t i = pos + 1;
        const std::size_t nameStart = i;
        while (i < s.size() && isNameChar(s[i])) ++i;
        if (i == nameStart) { failed = true; break; }
        const std::string qname(s.substr(nameStart, i - nameStart));
        std::vector<Attribute> attrs;
        bool selfClosing = false, closed = false;
        while (i < s.size() && !failed) {
            while (i < s.size() && isSpace(s[i])) ++i;
            if (i >= s.size()) { failed = true; break; }
            if (s[i] == '>') { ++i; closed = true; break; }
            if (s[i] == '/' && i + 1 < s.size() && s[i + 1] == '>') { i += 2; selfClosing = closed = true; break; }
            const std::size_t an = i;
            while (i < s.size() && isNameChar(s[i])) ++i;
            if (i == an) { failed = true; break; }
            const std::string aname(s.substr(an, i - an));
            while (i < s.size() && isSpace(s[i])) ++i;
            if (i >= s.size() || s[i] != '=') { failed = true; break; }
            ++i;
            while (i < s.size() && isSpace(s[i])) ++i;
            if (i >= s.size() || (s[i] != '"' && s[i] != '\'')) { failed = true; break; }
            const char quote = s[i++];
            const std::size_t vend = s.find(quote, i);
            if (vend == std::string_view::npos) { failed = true; break; }
            std::string value;
            const std::string_view raw = s.substr(i, vend - i);
            if (raw.find('<') != std::string_view::npos || !decodeText(raw, value)) { failed = true; break; }
            attrs.push_back({aname, value});
            i = vend + 1;
        }
        if (failed || !closed) { failed = true; break; }
        pos = i;
        if (open.size() >= kMaxDepth) { failed = true; break; }

        // Namespaces: the declarations of this element apply to it and to its content.
        std::map<std::string, std::string> declared;
        for (const Attribute& a : attrs) {
            if (a.qname == "xmlns") declared[""] = a.value;
            else if (text::startsWith(a.qname, "xmlns:")) declared[a.qname.substr(6)] = a.value;
        }
        scopes.stack.push_back(declared);
        const auto split = [](const std::string& q) {
            const std::size_t c = q.find(':');
            return c == std::string::npos ? std::make_pair(std::string(), q) : std::make_pair(q.substr(0, c), q.substr(c + 1));
        };
        std::string ns;
        const auto [elemPrefix, elemLocal] = split(qname);
        if (!scopes.resolve(elemPrefix, ns)) { failed = true; scopes.stack.pop_back(); break; }
        // Attributes keep "namespace\nlocal" in `first` so the handler can build the canonical key.
        std::vector<std::pair<std::string, std::string>> resolved;
        bool bad = false;
        for (const Attribute& a : attrs) {
            if (a.qname == "xmlns" || text::startsWith(a.qname, "xmlns:")) continue;
            const auto [ap, al] = split(a.qname);
            std::string ans;
            if (!ap.empty() && !scopes.resolve(ap, ans)) { bad = true; break; }
            resolved.push_back({ans + "\n" + al, a.value});
        }
        if (bad) { failed = true; scopes.stack.pop_back(); break; }
        open.push_back(qname);
        onStart(ns, elemLocal, resolved);
        if (selfClosing) {
            onEnd();
            open.pop_back();
            scopes.stack.pop_back();
        }
    }
    // A truncated document keeps what was read; without any rdf:Description there is nothing to keep.
    if (!doc.ok) doc.props.clear();
    for (auto& entry : doc.props)
        for (std::string& v : entry.second) v = text::validUtf8(v);
    return doc;
}

}  // namespace sillage

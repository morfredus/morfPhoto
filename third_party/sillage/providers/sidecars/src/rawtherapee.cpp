// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// RawTherapee (`photo.ext.pp3`): an INI file written by GLib's key file, one `[Section]` per tool.
// Only what the file browser of the program keeps is read: the stars, the color label, the trash flag
// (a rejection) and the keywords of the metadata panel.
#include <string>
#include <string_view>
#include <vector>

#include "internal.h"
#include "sillage/sidecars.h"
#include "sillage/text.h"

namespace sillage {

namespace {

// GLib writes a list as `a;b;` and escapes a `;` inside an item as `\;` (and a backslash as `\\`).
std::vector<std::string> splitKeyFileList(std::string_view raw) {
    std::vector<std::string> items;
    std::string current;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '\\' && i + 1 < raw.size() && (raw[i + 1] == ';' || raw[i + 1] == '\\')) {
            current += raw[++i];
        } else if (c == ';') {
            items.push_back(current);
            current.clear();
        } else {
            current += c;
        }
    }
    if (!text::trim(current).empty()) items.push_back(current);  // a last item without its closing `;`
    return items;
}

}  // namespace

ProviderRead readSidecarRawTherapee(std::string_view bytes, int version) {
    ProviderRead r;
    r.version = version;

    std::string section;
    bool anySection = false;
    std::optional<bool> cropOn;
    std::optional<double> cropW, cropH;
    for (const std::string& rawLine : text::split(bytes, '\n')) {
        const std::string line = text::trim(rawLine);
        if (line.empty() || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = line.substr(1, line.size() - 2);
            anySection = true;
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = text::trim(line.substr(0, eq));
        const std::string value = text::trim(line.substr(eq + 1));

        if (section == "General") {
            if (key == "Rank") {
                // 0 is "not ranked": RawTherapee has no way to say "zero stars", so it must not override
                // the stars another software gave.
                const std::optional<int> rank = text::toInt(value);
                if (rank && *rank >= 1 && *rank <= 5) r.rating = *rank;
            } else if (key == "ColorLabel") {
                // 0 none, then red, yellow, green, blue, purple.
                const std::optional<int> label = text::toInt(value);
                if (label && *label >= 0 && *label <= 5) {
                    r.hasLabels = true;
                    r.labels = *label == 0 ? 0 : 1 << (*label - 1);
                }
            } else if (key == "InTrash") {
                const std::string v = text::lowerAscii(value);
                if (v == "true" || v == "1") r.rejected = true;
                else if (v == "false" || v == "0") r.rejected = false;
            }
        } else if (section == "Crop") {
            // The crop tool: `Enabled`, and the frame it keeps in pixels of the processed image (`W` x `H`).
            if (key == "Enabled") {
                const std::string v = text::lowerAscii(value);
                if (v == "true" || v == "1") cropOn = true;
                else if (v == "false" || v == "0") cropOn = false;
            } else if (key == "W") {
                cropW = text::toDouble(value);
            } else if (key == "H") {
                cropH = text::toDouble(value);
            }
        } else if (section == "IPTC" && key == "Keywords") {
            // The program is not the authority on keywords (this list is the metadata it writes on export):
            // an empty list says nothing, so it does not erase what another source knows.
            std::vector<std::string> keywords;
            for (const std::string& item : splitKeyFileList(value)) {
                const std::string k = normalizeKeyword(item, '|');
                if (!k.empty()) keywords.push_back(k);
            }
            r.keywords = detail::cleaned(keywords);
            r.hasKeywords = !r.keywords.empty();
        }
    }
    if (!anySection) return r;  // not an INI file: no provider
    // A switched-off crop keeps the whole frame (the program still writes the numbers). A switched-on one needs the size of the
    // frame to be a share: the reader gives the pixels, the caller knows the image. Without the numbers, nothing is said.
    if (cropOn && !*cropOn) r.crop = CropKept{};
    else if (cropOn && cropW && cropH && *cropW > 0 && *cropH > 0) r.crop = CropKept{true, *cropW, *cropH};
    r.source = "rawtherapee";
    return r;
}

// ART writes the same INI (checked on real files of ART 1.26): only the source differs.
ProviderRead readSidecarArt(std::string_view bytes, int version) {
    ProviderRead r = readSidecarRawTherapee(bytes, version);
    if (!r.source.empty()) r.source = "art";
    return r;
}

}  // namespace sillage

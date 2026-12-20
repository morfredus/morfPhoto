// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/updates.h"

#include <algorithm>
#include <cstdlib>
#include <vector>

#include <nlohmann/json.hpp>

#include "sillage/text.h"

namespace sillage {

namespace {

std::string clean(std::string_view v) {
    std::string t = text::trim(v);
    if (!t.empty() && (t[0] == 'v' || t[0] == 'V')) t.erase(0, 1);
    return t;
}

bool isCandidate(const std::string& version) { return version.find('-') != std::string::npos; }

long long number(const std::string& part) {
    if (part.empty() || !std::all_of(part.begin(), part.end(), [](char c) { return c >= '0' && c <= '9'; })) return -1;  // not a number
    return std::strtoll(part.c_str(), nullptr, 10);
}

int cmp(long long a, long long b) { return a < b ? -1 : a > b ? 1 : 0; }

}  // namespace

int compareVersions(std::string_view a, std::string_view b) {
    const std::string x = clean(a), y = clean(b);
    const std::string xs = x.substr(0, x.find('-')), ys = y.substr(0, y.find('-'));
    const std::vector<std::string> xp = text::split(xs, '.'), yp = text::split(ys, '.');
    for (std::size_t i = 0; i < std::max(xp.size(), yp.size()); ++i) {
        const long long xv = i < xp.size() ? std::max(0LL, number(xp[i])) : 0;
        const long long yv = i < yp.size() ? std::max(0LL, number(yp[i])) : 0;
        if (const int c = cmp(xv, yv)) return c;
    }
    const bool xc = isCandidate(x), yc = isCandidate(y);
    if (xc != yc) return xc ? -1 : 1;  // 0.9.0 is newer than 0.9.0-rc.2
    if (!xc) return 0;
    const std::vector<std::string> xi = text::split(x.substr(x.find('-') + 1), '.'), yi = text::split(y.substr(y.find('-') + 1), '.');
    for (std::size_t i = 0; i < std::max(xi.size(), yi.size()); ++i) {
        if (i >= xi.size()) return -1;  // fewer identifiers: older
        if (i >= yi.size()) return 1;
        const long long xv = number(xi[i]), yv = number(yi[i]);
        int c = 0;
        if (xv >= 0 && yv >= 0) c = cmp(xv, yv);
        else if ((xv >= 0) != (yv >= 0)) c = xv >= 0 ? -1 : 1;  // a number is older than a word
        else c = xi[i].compare(yi[i]);
        if (c != 0) return c < 0 ? -1 : 1;
    }
    return 0;
}

std::optional<Release> newerRelease(std::string_view json, std::string_view current, bool includePrereleases) {
    const nlohmann::json doc = nlohmann::json::parse(json.begin(), json.end(), nullptr, false);
    if (!doc.is_array()) return std::nullopt;
    const bool useCandidates = includePrereleases || isCandidate(clean(current));
    std::optional<Release> best;
    for (const nlohmann::json& item : doc) {
        if (!item.is_object() || item.value("draft", false)) continue;
        const std::string tag = clean(item.contains("tag_name") && item["tag_name"].is_string() ? item["tag_name"].get<std::string>() : "");
        const std::string url = item.contains("html_url") && item["html_url"].is_string() ? item["html_url"].get<std::string>() : "";
        if (tag.empty() || !text::startsWith(url, "https://github.com/")) continue;
        if ((item.value("prerelease", false) || isCandidate(tag)) && !useCandidates) continue;
        if (compareVersions(tag, current) <= 0) continue;
        if (best && compareVersions(tag, best->version) <= 0) continue;
        Release release{tag, url, item.contains("body") && item["body"].is_string() ? item["body"].get<std::string>() : "", {}};
        if (item.contains("assets") && item["assets"].is_array()) {
            for (const nlohmann::json& a : item["assets"]) {
                if (!a.is_object()) continue;
                const std::string name = a.contains("name") && a["name"].is_string() ? a["name"].get<std::string>() : "";
                const std::string link = a.contains("browser_download_url") && a["browser_download_url"].is_string() ? a["browser_download_url"].get<std::string>() : "";
                if (name.empty() || !text::startsWith(link, "https://github.com/")) continue;
                release.assets.push_back({name, link, a.contains("size") && a["size"].is_number_integer() ? a["size"].get<long long>() : 0});
            }
        }
        best = std::move(release);
    }
    return best;
}

std::optional<Asset> chooseAsset(const Release& release, const Platform& platform) {
    // The file name written by the packaging scripts, for this version.
    std::string suffix;
    if (platform.os == "windows" && platform.arch == "x86_64") {
        if (platform.packaging == "installer") suffix = "-win64-setup.exe";
        else if (platform.packaging == "portable") suffix = "-win64-portable.zip";
    } else if (platform.os == "linux") {
        if (platform.packaging == "deb" && platform.arch == "x86_64") suffix = "-linux-amd64.deb";
        else if (platform.packaging == "deb" && platform.arch == "arm64") suffix = "-linux-arm64.deb";
        else if (platform.packaging == "appimage" && platform.arch == "x86_64") suffix = "-x86_64.AppImage";
    }
    if (suffix.empty()) return std::nullopt;
    const std::string wanted = "sillage-" + release.version + suffix;
    for (const Asset& a : release.assets) {
        if (a.name == wanted) return a;
    }
    return std::nullopt;
}

std::string releaseNotesFor(std::string_view body, std::string_view language) {
    std::string t(body);
    t.erase(std::remove(t.begin(), t.end(), '\r'), t.end());
    // English first, French after the first line made of three dashes.
    const std::size_t cut = t.find("\n---");
    std::string half = t;
    if (cut != std::string::npos) {
        const std::size_t eol = t.find('\n', cut + 1);  // the dashes line ends here
        if (language == "fr") half = eol == std::string::npos ? std::string() : t.substr(eol + 1);
        else half = t.substr(0, cut);
    }
    half = text::trim(half);
    // The downloads list is on the release page already.
    for (const char* heading : {"\n### Downloads", "\n### Téléchargements"}) {
        const std::size_t at = half.find(heading);
        if (at != std::string::npos) half = text::trim(half.substr(0, at));
    }
    return half;
}

}  // namespace sillage

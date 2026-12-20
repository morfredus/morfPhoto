// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// New-version check, the part that needs no network: comparing versions and reading the releases of a repository.
// The application asks GitHub and hands the answer here; nothing in this file touches the network or a file.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sillage {

// "0.9.0-rc.2" against "v0.9.0": negative, 0 or positive. A final release is newer than its candidates, and rc.9
// is older than rc.10. A part that is not a number counts as 0.
int compareVersions(std::string_view a, std::string_view b);

// A file attached to a release.
struct Asset {
    std::string name;       // "sillage-0.10.0-beta.4-win64-setup.exe"
    std::string url;        // direct download address
    long long size = 0;     // bytes, 0 when unknown
};

struct Release {
    std::string version;  // as tagged, without the leading "v"
    std::string url;      // page of the release
    std::string notes;    // the release text (Markdown): what changes
    std::vector<Asset> assets;  // the files attached to it (those on a https://github.com/ address)
};

// How a copy of the program came to the machine: it tells which file of a release replaces it.
struct Platform {
    std::string os;         // "windows" or "linux"
    std::string arch;       // "x86_64" or "arm64"
    std::string packaging;  // windows: "installer" or "portable"; linux: "deb" or "appimage"; empty when unknown
};

// `json` is the answer of GET /repos/<owner>/<repo>/releases. Gives the newest published release that is newer than
// `current`, or nothing (also when the answer is not a list of releases). Candidates (beta, rc) are only considered
// when `current` is one itself or when `includePrereleases` is set: by default a user of a final version is not
// told about a candidate. Drafts, and addresses outside https://github.com/, are ignored.
std::optional<Release> newerRelease(std::string_view json, std::string_view current, bool includePrereleases = false);

// The file of `release` that replaces a copy of the program installed as `platform`: the installer or the portable
// archive on Windows, the .deb or the AppImage on Linux. Only the program's own files of that version count (not the
// signatures, the checksums or another version's files). Nothing when the platform is unknown or the release holds no
// such file (for example an AppImage for ARM64): the caller then offers the release page.
std::optional<Asset> chooseAsset(const Release& release, const Platform& platform);

// A release text is written in English, then `---`, then French. Gives the half in `language` ("fr", else English),
// cut before the list of downloads, trimmed.
std::string releaseNotesFor(std::string_view body, std::string_view language);

}  // namespace sillage

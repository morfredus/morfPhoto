// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/scanner.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <future>
#include <memory>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "sillage/text.h"

namespace fs = std::filesystem;

namespace sillage {

namespace {

// With the dot, lowercase: ".NEF" and "nef" both give ".nef".
std::string normalizedExtension(const std::string& e) {
    std::string s = text::lowerAscii(e);
    return (!s.empty() && s[0] != '.') ? "." + s : s;
}

bool isRaw(const std::string& ext) {
    static const char* const raws[] = {".arw", ".cr2", ".cr3", ".nef", ".nrw", ".raf", ".rw2", ".orf",
                                       ".dng", ".pef", ".srw", ".x3f", ".raw", ".3fr", ".mos", ".iiq",
                                       ".gpr", ".mrw", ".dcr", ".kdc", ".erf", ".mef", ".rwl"};
    return std::any_of(std::begin(raws), std::end(raws), [&](const char* r) { return ext == r; });
}

// JPEG's three spellings, TIFF's two, HEIC's two, then PNG and WebP: explicit types, anything else is "other".
std::string explicitType(const std::string& ext) {
    if (ext == ".jpg" || ext == ".jpeg" || ext == ".jpe") return "jpeg";
    if (ext == ".tif" || ext == ".tiff") return "tiff";
    if (ext == ".heic" || ext == ".heif") return "heic";
    if (ext == ".png") return "png";
    if (ext == ".webp") return "webp";
    return {};
}

// The part after the last dot, with the dot. A name without a dot gives ".": it is no image and no sidecar.
// The standard `extension()` is not used: it answers "" for a name like ".xmp", which is a sidecar here.
std::string extensionOf(const std::string& filename) {
    const std::size_t dot = filename.rfind('.');
    return dot == std::string::npos ? "." : text::lowerAscii(filename.substr(dot));
}

// File times are on the file system's own clock, whose zero is not 1970 everywhere (Windows counts from
// 1601). The standard C++17 offers no conversion, so the difference of the two clocks' "now" is measured once.
// It is a whole number of seconds, so rounding removes the few microseconds between the two readings.
std::int64_t clockOffsetSeconds() {
    static const std::int64_t offset = [] {
        const auto f = fs::file_time_type::clock::now().time_since_epoch();
        const auto s = std::chrono::system_clock::now().time_since_epoch();
        const double d = std::chrono::duration<double>(f).count() - std::chrono::duration<double>(s).count();
        return static_cast<std::int64_t>(std::llround(d));
    }();
    return offset;
}

std::int64_t epochSeconds(const fs::file_time_type& t) {
    // Truncation toward zero of a positive duration, then a whole-second offset: the same as the seconds count
    // of the date, never rounded up.
    return std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch()).count() - clockOffsetSeconds();
}

std::string generic(const fs::path& p) { return p.generic_u8string(); }

fs::path pathFromUtf8(const std::string& s) {
    return fs::u8path(s);
}

std::string cleaned(const std::string& p, std::error_code& ec) {
    // The path made absolute, with `..` and links resolved as far as they exist: a file that is not there yet
    // is still compared by its cleaned name.
    fs::path r = fs::weakly_canonical(pathFromUtf8(p), ec);
    if (ec) {
        ec.clear();
        r = fs::absolute(pathFromUtf8(p), ec).lexically_normal();
    }
    std::string s = generic(r);
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
}

}  // namespace

// Does the text already name a place from the root (the standard library misreads a network path on some systems, so the text is
// looked at directly): `/x` elsewhere than Windows; `C:/x`, `C:\\x` or `\\\\server\\share` on Windows.
bool writtenWhole(const std::string& s) {
#ifdef _WIN32
    const auto slash = [](char c) { return c == '/' || c == '\\'; };
    const bool network = s.size() > 1 && slash(s[0]) && slash(s[1]);
    const bool drive = s.size() > 2 && s[1] == ':' && slash(s[2]) && std::isalpha(static_cast<unsigned char>(s[0]));
    return network || drive;
#else
    return !s.empty() && s[0] == '/';
#endif
}

std::string normalizedPath(const std::string& path) {
    std::string s = path;
    // A relative path means the folder the program was started in: made whole here, the way every interface needs it.
    if (!s.empty() && !writtenWhole(s)) {
        std::error_code ec;
        const fs::path whole = fs::absolute(pathFromUtf8(s), ec);
        if (!ec) s = whole.u8string();
    }
#ifdef _WIN32
    // Windows writes `\` and accepts `/`; a network path (`\\server\share`) keeps its two leading slashes, and a drive
    // letter has no case (`c:` is `C:`).
    std::replace(s.begin(), s.end(), '\\', '/');
    const bool network = s.size() > 2 && s[0] == '/' && s[1] == '/' && s[2] != '/';
    if (s.size() > 1 && s[1] == ':' && s[0] >= 'a' && s[0] <= 'z') s[0] = static_cast<char>(s[0] - 'a' + 'A');
#else
    // Elsewhere a backslash is a letter of a name, and `/foo` is the whole story.
    const bool network = false;
#endif
    // One slash between two names, none at the end (a drive root `C:/` and the system root `/` stay whole).
    std::string out;
    for (const char c : s)
        if (c != '/' || out.empty() || out.back() != '/') out += c;
    if (network) out.insert(out.begin(), '/');
    while (out.size() > 1 && out.back() == '/' && !(out.size() == 3 && out[1] == ':')) out.pop_back();
    return out;
}

std::string fileTypeFor(const std::string& extension) {
    const std::string ext = normalizedExtension(extension);
    if (isRaw(ext)) return "raw";
    const std::string t = explicitType(ext);
    return t.empty() ? "other" : t;
}

bool isImageExtension(const std::string& extension) {
    const std::string ext = normalizedExtension(extension);
    return isRaw(ext) || !explicitType(ext).empty();
}

bool isWithinRoots(const std::string& candidate, const std::vector<std::string>& roots) {
    std::error_code ec;
    std::string target = cleaned(candidate, ec);
    for (const std::string& root : roots) {
        std::string base = cleaned(root, ec);
        if (base.empty()) continue;
#ifdef _WIN32
        target = text::lowerAscii(target);  // Windows names are not case-sensitive
        base = text::lowerAscii(base);
#endif
        if (target == base) return true;
        if (target.size() > base.size() && target.compare(0, base.size(), base) == 0 &&
            (base.back() == '/' || target[base.size()] == '/'))
            return true;
    }
    return false;
}

std::optional<std::int64_t> fileModifiedTime(const std::string& path) {
    std::error_code ec;
    const fs::file_time_type t = fs::last_write_time(pathFromUtf8(path), ec);
    if (ec) return std::nullopt;
    return epochSeconds(t);
}

bool probeAccessible(const std::string& path, int timeoutMs) {
    auto promise = std::make_shared<std::promise<bool>>();
    std::future<bool> answer = promise->get_future();
    // Detached on purpose: if the file system hangs, the thread stays stuck but this call returns.
    std::thread([promise, path] {
        std::error_code ec;
        promise->set_value(fs::is_directory(pathFromUtf8(path), ec) && !ec);
    }).detach();
    if (timeoutMs <= 0) return answer.get();
    return answer.wait_for(std::chrono::milliseconds(timeoutMs)) == std::future_status::ready && answer.get();
}

namespace {

// Sorts one file the walk found into the images or the sidecars; anything else is not kept.
void keepFile(ScanResult& res, const ScanOptions& options, const std::string& path, const std::string& directory,
              const std::string& filename, std::int64_t size, std::int64_t mtime, bool isSymlink) {
    const std::string ext = extensionOf(filename);
    if (!isImageExtension(ext)) {
        if (options.collectSidecars &&
            std::find(options.sidecarExtensions.begin(), options.sidecarExtensions.end(), ext) != options.sidecarExtensions.end()) {
            SidecarFile sc;
            sc.directory = directory;
            sc.name = filename;
            sc.size = size;
            sc.mtime = mtime;
            res.sidecars.push_back(std::move(sc));
        }
        return;
    }
    FileEntry f;
    f.path = path;
    f.directory = directory;
    f.filename = filename;
    f.extension = ext;
    f.fileType = fileTypeFor(ext);
    f.size = size;
    f.mtime = mtime;
    f.isSymlink = isSymlink;
    res.files.push_back(std::move(f));
}

// False when the source says it went away: the walk must stop and say so.
bool stillThere(const ScanOptions& options, int& since, ScanResult& res) {
    if (!options.stillAvailable || ++since < std::max(1, options.checkEvery)) return true;
    since = 0;
    if (options.stillAvailable()) return true;
    res.error = "source no longer available";
    return false;
}

// What a link or a file the walk cannot judge from its listing is asked to the standard library: a link to a
// file counts as a file, a link that leads nowhere does not, a link to a folder is never followed.
bool keepByStatus(ScanResult& res, const ScanOptions& options, const fs::directory_entry& e) {
    std::error_code fe;
    if (!e.is_regular_file(fe) || fe) return false;
    std::error_code se, te, le;
    const std::int64_t size = static_cast<std::int64_t>(e.file_size(se));
    const std::int64_t mtime = epochSeconds(e.last_write_time(te));
    keepFile(res, options, generic(e.path()), generic(e.path().parent_path()), e.path().filename().generic_u8string(),
             se ? 0 : size, te ? 0 : mtime, e.is_symlink(le));
    return true;
}

#ifdef _WIN32

std::wstring wide(const std::string& utf8) {
    if (utf8.empty()) return {};
    std::wstring w(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), w.data(), static_cast<int>(w.size()));
    return w;
}

std::string utf8(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<std::size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::string systemMessage(DWORD code) { return std::system_category().message(static_cast<int>(code)); }

// Seconds since 1970 of a Windows file time (100 ns since 1601), cut down to the whole second.
std::int64_t unixSeconds(const FILETIME& t) {
    const std::uint64_t ticks = (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    return static_cast<std::int64_t>(ticks / 10000000ULL) - 11644473600LL;
}

// The same walk as the portable one, from the system's own listing: one call gives each entry's name, kind, size
// and date, where the standard library asks the system again three times per file (about ten times slower).
// Links and other reparse points (cloud placeholders too) are rare and go through the standard library.
void walk(const std::string& folder, const ScanOptions& options, ScanResult& res) {
    std::string root = normalizedPath(folder);
    std::vector<std::string> pending{root};
    bool first = true;
    int since = 0;
    while (!pending.empty()) {
        const std::string dir = std::move(pending.back());
        pending.pop_back();
        std::wstring pattern = wide(dir);
        if (pattern.empty()) {  // a folder name that cannot be converted: it is not listed, and the walk says so
            res.error = first ? "cannot read the folder: its name cannot be converted" : "walk interrupted: a folder name cannot be converted";
            return;
        }
        for (wchar_t& c : pattern)
            if (c == L'/') c = L'\\';
        if (pattern.size() >= 240 && pattern.compare(0, 2, L"\\\\") != 0) pattern = L"\\\\?\\" + pattern;  // long paths
        if (pattern.back() != L'\\') pattern += L'\\';
        pattern += L'*';
        WIN32_FIND_DATAW d;
        HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD code = GetLastError();
            if (first) {
                res.error = "cannot read the folder: " + systemMessage(code);
                return;
            }
            if (code == ERROR_ACCESS_DENIED) continue;  // an unreadable subfolder is skipped
            res.error = "walk interrupted: " + systemMessage(code);
            return;
        }
        first = false;
        const std::string prefix = dir.back() == '/' ? dir : dir + "/";
        do {
            if (d.cFileName[0] == L'.' && (d.cFileName[1] == 0 || (d.cFileName[1] == L'.' && d.cFileName[2] == 0))) continue;
            if (!stillThere(options, since, res)) {
                FindClose(h);
                return;
            }
            const std::string name = utf8(d.cFileName);
            const std::string path = prefix + name;
            if (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                keepByStatus(res, options, fs::directory_entry(pathFromUtf8(path)));
            } else if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (options.recursive) pending.push_back(path);
            } else {
                const std::int64_t size = static_cast<std::int64_t>((static_cast<std::uint64_t>(d.nFileSizeHigh) << 32) | d.nFileSizeLow);
                keepFile(res, options, path, dir, name, size, unixSeconds(d.ftLastWriteTime), false);
            }
        } while (FindNextFileW(h, &d));
        const DWORD code = GetLastError();
        FindClose(h);
        if (code != ERROR_NO_MORE_FILES) {  // the share went away mid-walk: an incomplete walk, never a short list
            res.error = "walk interrupted: " + systemMessage(code);
            return;
        }
    }
    res.completed = true;
}

#else

void walk(const std::string& folder, const ScanOptions& options, ScanResult& res) {
    std::error_code ec;
    fs::recursive_directory_iterator it(pathFromUtf8(folder), fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        res.error = "cannot read the folder: " + ec.message();
        return;
    }
    const fs::recursive_directory_iterator end;
    int since = 0;
    for (; it != end; it.increment(ec)) {
        if (ec) {  // the share went away mid-walk: report an incomplete walk, never a short list as a full one
            res.error = "walk interrupted: " + ec.message();
            return;
        }
        if (!stillThere(options, since, res)) return;
        const fs::directory_entry& e = *it;
        if (!keepByStatus(res, options, e) && !options.recursive) {
            std::error_code fe;
            if (e.is_directory(fe)) it.disable_recursion_pending();  // the iterator would go in by itself
        }
    }
    if (ec) {  // the iterator ends on an error too: a failure must not look like the end of the folder
        res.error = "walk interrupted: " + ec.message();
        return;
    }
    res.completed = true;
}

#endif

}  // namespace

ScanResult scanFolder(const std::string& folder, const ScanOptions& options) {
    ScanResult res;
    walk(folder, options, res);
    return res;
}

}  // namespace sillage

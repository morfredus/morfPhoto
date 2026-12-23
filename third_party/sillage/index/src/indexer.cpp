// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/indexer.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "sha1.h"
#include "sillage/darktablelib.h"
#include "sillage/digikam.h"
#include "sillage/lightroom.h"
#include "sillage/text.h"

namespace fs = std::filesystem;

namespace sillage {

namespace {

// What one base says of the photo at a path: one read per version, empty when it does not know it.
using BaseLookup = std::function<std::vector<ProviderRead>(const std::string&)>;

constexpr std::size_t kBatchFiles = 200;
constexpr std::int64_t kBatchMs = 1000;
constexpr int kMaxWriteFailures = 25;  // failed writes after which a pass gives up instead of reading on for nothing
constexpr std::size_t kMaxSidecarBytes = 16u * 1024u * 1024u;  // the same limit as the sidecar readers

std::string nowIso() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

// The file's bytes, or one byte more than the limit when it is bigger (the sidecar readers refuse that).
std::optional<std::string> readSmallFile(const std::string& path) {
    std::ifstream in(fs::u8path(path), std::ios::binary | std::ios::ate);
    if (!in) return std::nullopt;
    const auto size = static_cast<std::size_t>(std::max<std::streamoff>(in.tellg(), 0));
    std::string bytes(std::min(size, kMaxSidecarBytes + 1), '\0');
    in.seekg(0);
    in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<std::size_t>(in.gcount()));
    return bytes;
}

// The whole pass lives here so each helper shares the same state without long argument lists.
class Pass {
public:
    Pass(Catalog& c, ExifToolSession& x, const IndexOptions& o, const std::vector<BaseLookup>& bases)
        : cat_(c), exif_(x), opt_(o), bases_(bases), library_(!o.providers.empty()), failuresBefore_(c.failedWrites()) {}

    IndexResult run(const std::vector<int>& folderIds) {
        IndexResult res;
        res.runId = cat_.startRun(opt_.full ? "full" : "incremental", opt_.trigger, nowIso());
        if (res.runId == 0) {
            // Nothing can be recorded, so nothing is read: a pass that leaves no trace is worse than none.
            res.state = "failed";
            res.error = "cannot record the pass in the catalog: " + cat_.error();
            res.writeFailures = writeFailures();
            return res;
        }
        runId_ = res.runId;
        const bool startedEmpty = cat_.presentFiles() == 0;  // every photo this pass reads is read at the current level
        std::vector<FolderRow> folders = cat_.activeFolders();
        if (!folderIds.empty()) {
            std::set<int> wanted(folderIds.begin(), folderIds.end());
            folders.erase(std::remove_if(folders.begin(), folders.end(), [&](const FolderRow& f) { return !wanted.count(f.id); }), folders.end());
        }
        progress_.foldersTotal = static_cast<int>(folders.size());
        // Every folder is listed once before anything is read, so the whole pass has an exact total from the first file
        // on: the listing is far cheaper than the reads, and the total never has to be guessed or to jump.
        progress_.phase = "counting";
        progress_.filesTotal = -1;
        report();
        std::vector<std::int64_t> perFolder(folders.size(), 0);
        std::int64_t total = 0;
        for (std::size_t i = 0; i < folders.size() && !cancelled(); ++i) {
            progress_.currentFolder = folders[i].path;
            perFolder[i] = countFiles(folders[i]);
            total += perFolder[i];
            progress_.foldersDone = static_cast<int>(i) + 1;
            report();
        }
        progress_.phase = "indexing";
        progress_.foldersDone = 0;
        progress_.filesTotal = total;
        progress_.filesTotalFinal = true;
        report();
        bool interrupted = false;
        for (std::size_t i = 0; i < folders.size(); ++i) {
            const FolderRow& folder = folders[i];
            if (cancelled()) {
                interrupted = true;
                break;
            }
            progress_.currentFolder = folder.path;
            progress_.folderFilesTotal = perFolder[i];
            folderStartSeen_ = counts_.seen;
            report();
            if (reconcile(folder)) interrupted = true;
            ++progress_.foldersDone;
            // The last folder is done: what was really found is the total (a source that went away counted for nothing).
            if (progress_.foldersDone >= progress_.foldersTotal) progress_.filesTotal = discovered_;
            report();
        }
        res.state = interrupted ? "interrupted" : "done";
        // A write that failed is told in the log of the pass and in its counts, and the pass is not "done": the catalog is
        // missing some of what was read.
        res.writeFailures = writeFailures();
        if (res.writeFailures > 0) {
            res.state = "incomplete";
            counts_.errors += res.writeFailures;
            const std::string last = cat_.error();
            fail(std::string(), "write", std::to_string(res.writeFailures) + " writes to the catalog failed, the last: " + last);
        }
        res.counts = counts_;
        cat_.finishRun(runId_, res.state, counts_, nowIso());
        // Every photo was read at this level: a pass that read them all (a full one over every folder), or the first one.
        if (res.state == "done" && ((opt_.full && folderIds.empty()) || startedEmpty)) cat_.setReadLevel(kReadLevel);
        return res;
    }

private:
    // Also stops the pass when the catalog keeps refusing writes: reading the rest of the library for nothing could take hours.
    bool cancelled() const { return (opt_.cancelled && opt_.cancelled()) || writeFailures() >= kMaxWriteFailures; }
    int writeFailures() const { return cat_.failedWrites() - failuresBefore_; }
    // The photos of a folder, with the same refusals as reconcile(): a folder that pass would skip counts for nothing.
    std::int64_t countFiles(const FolderRow& folder) {
        if (!isWithinRoots(folder.path, {folder.rootPath}) || !probeAccessible(folder.rootPath, opt_.probeTimeoutMs)) return 0;
        ScanOptions so;
        so.recursive = folder.recursive;
        std::int64_t n = 0;
        for (const FileEntry& f : scanFolder(folder.path, so).files)
            if (within(f)) ++n;
        return n;
    }
    void report() {
        progress_.filesSeen = counts_.seen;
        progress_.folderFilesSeen = counts_.seen - folderStartSeen_;
        if (opt_.progress) opt_.progress(progress_);
    }
    void fail(const std::string& path, const std::string& stage, const std::string& message) {
        cat_.logError(runId_, path, stage, message, nowIso());
    }
    bool within(const FileEntry& f) {
        if (f.isSymlink) return isWithinRoots(f.path, opt_.roots);
        auto it = withinCache_.find(f.directory);
        if (it == withinCache_.end()) it = withinCache_.emplace(f.directory, isWithinRoots(f.directory, opt_.roots)).first;
        return it->second;
    }
    // Reads one file's shooting values; a failure is logged and counted, the caller keeps going.
    bool extract(const std::string& path, ExifRecord& out) {
        out = exif_.extract(path);
        report();  // the slow step: the counter must move after each file, not only every few
        if (!out.ok) {
            fail(path, "exif", out.error);
            ++counts_.errors;
            return false;
        }
        return true;
    }

    // True when the folder was left unfinished (the source went away), which marks the pass interrupted.
    bool reconcile(const FolderRow& folder) {
        if (!isWithinRoots(folder.path, {folder.rootPath})) {
            fail(folder.path, "scan", "selection outside its allowed root, ignored");
            ++counts_.errors;
            return false;
        }
        if (unavailableRoots_.count(folder.rootPath)) {
            ++counts_.unavailable;
            return true;
        }
        if (!probeAccessible(folder.rootPath, opt_.probeTimeoutMs)) {
            unavailableRoots_.insert(folder.rootPath);
            fail(folder.rootPath, "availability", "root unavailable at the start of the scan (source unreachable), selection ignored");
            ++counts_.unavailable;
            return true;
        }

        const auto known = cat_.knownFiles(folder.id);
        if (!contextsLoaded_) { contextMtimes_ = cat_.knownContextMtimes(); contextsLoaded_ = true; }
        std::set<std::string> directories;  // the folders that held photos: where a context file is looked for
        const auto libraryBefore = library_ ? cat_.libraryState(folder.id) : std::unordered_map<std::string, LibraryState>();
        std::unordered_set<std::string> touched, seen;  // touched: new or read again in this pass
        std::unordered_set<std::string> forced;  // read again only because the pass is full: the image itself did not move

        ScanOptions so;
        so.recursive = folder.recursive;
        so.collectSidecars = library_;
        so.stillAvailable = [&] { return probeAccessible(folder.rootPath, opt_.probeTimeoutMs); };
        const ScanResult scan = scanFolder(folder.path, so);

        std::int64_t here = 0;
        for (const FileEntry& f : scan.files)
            if (within(f)) ++here;
        discovered_ += here;
        progress_.folderFilesTotal = here;   // what the folder really holds now (the same as the count, unless files came or went)
        if (discovered_ > progress_.filesTotal) progress_.filesTotal = discovered_;
        report();

        // Writes go in batches (one transaction per 200 files or per second); a batch is closed around the slow
        // ExifTool reads so the base is never locked while waiting for them.
        bool open = cat_.begin();
        std::size_t inBatch = 0;
        auto last = std::chrono::steady_clock::now();
        auto flush = [&](bool force) {
            if (!open) return;
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - last).count();
            if (!force && ++inBatch < kBatchFiles && ms < kBatchMs) return;
            cat_.commit();
            open = force ? false : cat_.begin();
            inBatch = 0;
            last = std::chrono::steady_clock::now();
        };
        auto suspend = [&] { if (open) { cat_.commit(); open = false; inBatch = 0; } };
        auto resume = [&] { if (!open) { open = cat_.begin(); last = std::chrono::steady_clock::now(); } };
        auto readExif = [&](const FileEntry& f, ExifRecord& exif) {
            suspend();
            const bool ok = extract(f.path, exif);
            resume();
            return ok;
        };

        bool stopped = false;
        for (const FileEntry& f : scan.files) {
            if (cancelled()) {
                stopped = true;
                break;
            }
            if (!within(f)) continue;
            ++counts_.seen;
            seen.insert(f.path);
            directories.insert(f.directory);
            if (counts_.seen % 25 == 0) report();
            const auto it = known.find(f.path);
            ExifRecord exif;
            if (it == known.end()) {
                const bool ok = readExif(f, exif);
                cat_.insertFile(folder.id, f, exif, ok, nowIso());
                ++counts_.created;
                touched.insert(f.path);
            } else if (opt_.full || it->second.size != f.size || it->second.mtime != f.mtime) {
                const bool ok = readExif(f, exif);
                cat_.updateFile(it->second.id, f, exif, ok, nowIso());
                ++counts_.updated;
                touched.insert(f.path);
                if (it->second.size == f.size && it->second.mtime == f.mtime) forced.insert(f.path);
            } else if (library_ && libraryBefore.count(f.path) && libraryBefore.at(f.path).fingerprint.empty()) {
                // The library was switched on after this file was read: its embedded tags were never asked for.
                const bool ok = readExif(f, exif);
                cat_.updateFile(it->second.id, f, exif, ok, nowIso());
                touched.insert(f.path);
            } else {
                cat_.touchSeen(it->second.id, nowIso());
            }
            flush(false);
        }
        flush(true);  // the batch in progress is valid before any verdict of disappearance
        if (stopped) return true;  // cancelled: only a part of the folder was seen, so nothing is marked gone

        // The source went away mid-pass: what was listed is a part only. Nothing is marked gone.
        if (!scan.completed || !probeAccessible(folder.rootPath, opt_.probeTimeoutMs)) {
            unavailableRoots_.insert(folder.rootPath);
            fail(folder.rootPath, "availability", "root became unavailable during the scan: partial reconciliation, no file marked gone");
            ++counts_.unavailable;
            return true;
        }

        refreshContexts(directories);
        if (library_) refreshLibrary(folder, scan, touched, forced);

        if (!folder.removable) {  // a removable disk's absence is normal: its files are never marked gone
            std::vector<int> gone;
            for (const auto& kv : known)
                if (!seen.count(kv.first) && kv.second.state != "missing") gone.push_back(kv.second.id);
            if (!gone.empty()) {
                cat_.begin();
                cat_.markMissing(gone, nowIso());
                cat_.commit();
                counts_.missing += static_cast<int>(gone.size());
            }
        }
        cat_.setFolderScanned(folder.id, nowIso());
        return false;
    }

    // For each folder of photos: read its context file when it is new or changed, forget it when it is gone.
    void refreshContexts(const std::set<std::string>& directories) {
        cat_.begin();
        for (const std::string& dir : directories) {
            const std::string path = dir + "/" + kContextFileName;
            const std::optional<std::int64_t> mtime = fileModifiedTime(path);
            if (!mtime) {
                if (contextMtimes_.erase(dir)) cat_.deleteContext(dir);
                continue;
            }
            const auto known = contextMtimes_.find(dir);
            if (known != contextMtimes_.end() && known->second == *mtime) continue;  // unchanged since the last reading
            const std::optional<std::string> bytes = readSmallFile(path);
            if (!bytes) {
                fail(path, "context", "cannot read the context file");
                ++counts_.errors;
                continue;
            }
            FolderContext fc = parseContext(*bytes);
            fc.directory = dir;
            fc.sourceMtime = *mtime;
            cat_.upsertContext(fc, nowIso());
            contextMtimes_[dir] = *mtime;
            if (fc.status == "invalid") {
                fail(path, "context", fc.error);
                ++counts_.errors;
            } else if (!fc.warnings.empty()) {
                fail(path, "context", "warnings: " + text::join(fc.warnings, ','));
            }
        }
        cat_.commit();
    }

    void refreshLibrary(const FolderRow& folder, const ScanResult& scan, const std::unordered_set<std::string>& touched,
                        const std::unordered_set<std::string>& forced) {
        std::unordered_map<std::string, std::vector<SidecarFile>> sidecarsByDir;
        for (const SidecarFile& s : scan.sidecars) sidecarsByDir[s.directory].push_back(s);
        std::unordered_map<std::string, std::set<std::string>> imagesByDir;  // lower-cased names, to settle copy numbers
        for (const FileEntry& f : scan.files) {
            imagesByDir[f.directory].insert(text::lowerAscii(f.filename));
        }
        const auto state = cat_.libraryState(folder.id);
        static const std::vector<SidecarFile> none;
        static const std::set<std::string> noImages;
        // The slowest step after the reads, and it reported nothing: the bar sat at 100% and looked stuck.
        progress_.phase = "library";
        progress_.libraryDone = 0;
        progress_.libraryTotal = static_cast<std::int64_t>(scan.files.size());
        report();
        cat_.begin();
        int written = 0;
        for (const FileEntry& f : scan.files) {
            if (++progress_.libraryDone % 50 == 0) report();
            if (!within(f)) continue;
            const auto st = state.find(f.path);
            if (st == state.end()) continue;
            const auto sd = sidecarsByDir.find(f.directory);
            const auto im = imagesByDir.find(f.directory);
            const std::vector<SidecarRef> refs = matchSidecars(f.filename, f.directory, sd == sidecarsByDir.end() ? none : sd->second,
                                                               im == imagesByDir.end() ? noImages : im->second);
            // What the bases of other programs say of this photo: part of the fingerprint, so a change made there is read again.
            std::vector<ProviderRead> extra;
            std::string digest;
            for (const BaseLookup& base : bases_) {
                for (ProviderRead& r : base(f.path)) {
                    if (!digest.empty()) digest += '|';
                    // digiKam alone keeps the digest it had, so a catalog indexed before is not read again for nothing.
                    digest += (r.source == "digikam" ? std::string() : r.source + ":") + sourceDigest(r);
                    extra.push_back(std::move(r));
                }
            }
            const std::string fingerprint = libraryFingerprint(refs, opt_.providers, opt_.preferredSidecar, digest);
            // A file read again only because the pass is full did not change: with the same sidecars, nothing new to read
            // (each sidecar costs a round trip on a network share, the slowest part of a full pass).
            const bool imageMoved = touched.count(f.path) && !forced.count(f.path);
            if (!imageMoved && st->second.fingerprint == fingerprint) continue;  // nothing moved: nothing reopened
            const bool sidecarOnly = !touched.count(f.path);
            readLibraryFile(st->second.id, fingerprint, refs, extra);
            // The photo itself did not change: a sidecar did (or the list of readers), and it is read again. It counts as
            // updated, or a pass that applied an edit would report that nothing happened.
            if (sidecarOnly) ++counts_.updated;
            if (++written % 200 == 0) {
                cat_.commit();
                cat_.begin();
            }
        }
        cat_.commit();
        progress_.phase = "indexing";
    }

    void readLibraryFile(int fileId, const std::string& fingerprint, const std::vector<SidecarRef>& refs, const std::vector<ProviderRead>& extra) {
        const std::string raw = cat_.rawExif(fileId);
        const ProviderRead embedded = raw.empty() ? ProviderRead() : readEmbedded(raw);
        LibraryResult result = readLibrary(refs, opt_.providers, [](const SidecarRef& r) { return readSmallFile(r.path); },
                                           embedded.source.empty() ? nullptr : &embedded, opt_.preferredSidecar, &extra);
        for (const SidecarEntry& e : result.sidecars)
            if (!e.readable)
                for (const SidecarRef& r : refs)
                    if (r.name == e.name) fail(r.path, "library", "unreadable sidecar");
        cat_.writeLibrary(fileId, fingerprint, result);
    }

    Catalog& cat_;
    ExifToolSession& exif_;
    const IndexOptions& opt_;
    const std::vector<BaseLookup>& bases_;  // the bases of other programs that are sources, in their ranking order
    const bool library_;
    const int failuresBefore_;  // failed writes of the catalog before this pass: only the ones of the pass count
    int runId_ = -1;
    RunCounts counts_;
    IndexProgress progress_;
    std::int64_t discovered_ = 0;
    std::int64_t folderStartSeen_ = 0;
    std::unordered_set<std::string> unavailableRoots_;
    std::unordered_map<std::string, bool> withinCache_;
    std::unordered_map<std::string, std::int64_t> contextMtimes_;
    bool contextsLoaded_ = false;
};

}  // namespace

std::string libraryFingerprint(const std::vector<SidecarRef>& refs, const std::vector<std::string>& providers,
                               const std::string& preferred, const std::string& extra) {
    std::vector<std::string> parts;
    for (const SidecarRef& s : refs) parts.push_back(s.name + "|" + std::to_string(s.size) + "|" + std::to_string(s.mtime));
    std::sort(parts.begin(), parts.end());
    return detail::sha1Hex("lib4;" + text::join(providers, ',') + ";" + (preferred.empty() ? "newest" : "prefer:" + preferred) + ";" +
                           text::join(parts, ';') + (extra.empty() ? std::string() : ";dk:" + extra));
}

IndexResult runIndex(Catalog& catalog, const IndexOptions& options, const std::vector<int>& folderIds) {
    IndexResult res;
    // The bases of other programs are read once, before the pass; each takes its place in the ranking after the sidecar
    // providers. One that cannot be read stops the pass: going on without it would erase from the photos what it had given.
    IndexOptions opts = options;
    std::vector<BaseLookup> bases;
    std::string baseError;
    const auto addProvider = [&opts](const char* id) {
        if (std::find(opts.providers.begin(), opts.providers.end(), id) == opts.providers.end()) opts.providers.push_back(id);
    };
    if (!opts.digikamDb.empty()) {
        DigikamOptions dk;
        dk.dbPath = opts.digikamDb;
        dk.rootMap = opts.digikamRoots;
        std::shared_ptr<DigikamLibrary> lib = DigikamLibrary::open(dk, &baseError, &res.warnings);
        if (!lib) {
            res.error = "digiKam database: " + baseError;
            return res;
        }
        bases.push_back([lib](const std::string& path) {
            ProviderRead r = lib->read(path);
            return r.source.empty() ? std::vector<ProviderRead>() : std::vector<ProviderRead>{std::move(r)};
        });
        addProvider("digikam");
    }
    if (!opts.darktableDb.empty()) {
        std::shared_ptr<DarktableLibrary> lib = DarktableLibrary::open({opts.darktableDb, opts.darktableRoots}, &baseError, &res.warnings);
        if (!lib) {
            res.error = "darktable library: " + baseError;
            return res;
        }
        bases.push_back([lib](const std::string& path) { return lib->read(path); });
        addProvider("darktable-db");
    }
    if (!opts.lightroomCatalog.empty()) {
        std::shared_ptr<LightroomLibrary> lib = LightroomLibrary::open({opts.lightroomCatalog, opts.lightroomRoots}, &baseError, &res.warnings);
        if (!lib) {
            res.error = "Lightroom catalog: " + baseError;
            return res;
        }
        bases.push_back([lib](const std::string& path) { return lib->read(path); });
        addProvider("lightroom");
    }
    ExifSessionOptions eo = opts.exif;
    eo.libraryTags = !opts.providers.empty();
    std::string why;
    if (!ExifToolSession::probe(eo.binary, &why)) {
        res.error = "ExifTool is not available: " + why;
        return res;
    }
    ExifToolSession session(eo);
    Pass pass(catalog, session, opts, bases);
    IndexResult done = pass.run(folderIds);
    done.warnings = std::move(res.warnings);
    return done;
}

}  // namespace sillage

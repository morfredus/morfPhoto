// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include "sillage/exiftool_session.h"

#include "process.h"
#include "sillage/text.h"

namespace sillage {

struct ExifToolSession::Impl {
    ExifSessionOptions options;
    std::unique_ptr<detail::ChildProcess> child;  // the persistent process, when there is one
    int counter = 0;                              // numbers the -execute orders to match the answers

    static ExifRecord failure(const std::string& why) {
        ExifRecord r;
        r.error = why;
        return r;
    }

    bool open() {
        if (child && child->running()) return true;
        child = std::make_unique<detail::ChildProcess>();
        // `-@ -`: ExifTool reads its arguments on its input, until an `-execute`.
        if (!child->start({options.binary, "-stay_open", "True", "-@", "-"}, true)) child.reset();
        return child != nullptr;
    }

    void close() {
        if (!child) return;
        if (child->running()) {
            child->write("-stay_open\nFalse\n");
            child->closeInput();
            if (!child->wait(options.timeoutMs, nullptr)) child->kill();
        }
        child.reset();
    }

    ExifRecord readPersistent(const std::string& path) {
        const int number = ++counter;
        const std::string marker = "{ready" + std::to_string(number) + "}";
        // One argument per line, then the numbered order to run.
        std::string payload;
        for (const std::string& a : exifArguments(path, options.libraryTags, false)) payload += a + "\n";
        payload += "-execute" + std::to_string(number) + "\n";
        if (!child->write(payload)) {
            close();
            return failure("ExifTool: process gone before " + path);
        }
        // Read up to the marker (not part of the answer). It counts only at the start of a line.
        std::string buffer;
        int at = -1;
        while ((at = exifMarkerPos(buffer, marker)) < 0) {
            if (child->read(buffer, options.timeoutMs) <= 0) {
                // No answer in time, or the process ended: what it still sends could belong to this
                // file or the next one, so the stream is no longer trustworthy. Start over.
                close();
                return failure("ExifTool: no answer for " + path);
            }
        }
        return parseExifOutput(std::string_view(buffer).substr(0, static_cast<std::size_t>(at)));
    }

    ExifRecord readOnce(const std::string& path) {
        // The arguments go through the input (`-@ -`), not the command line: on Windows ExifTool does not
        // read a non-ASCII file name from the command line, but it does from an argument stream. The
        // input is closed after them, which tells it to run; no `-execute`, so `--` is safe here.
        std::string payload;
        for (const std::string& a : exifArguments(path, options.libraryTags, true)) payload += a + "\n";
        detail::ChildProcess proc;
        if (!proc.start({options.binary, "-@", "-"}, true)) return failure("ExifTool: cannot start " + options.binary);
        if (!proc.write(payload)) return failure("ExifTool: process gone before " + path);
        proc.closeInput();
        std::string out;
        int rc;
        while ((rc = proc.read(out, options.timeoutMs)) > 0) {}
        if (rc == 0) {
            proc.kill();
            return failure("ExifTool: timed out for " + path);
        }
        proc.wait(options.timeoutMs, nullptr);
        if (text::trim(out).empty()) return failure("ExifTool: no output for " + path);
        return parseExifOutput(out);
    }
};

ExifToolSession::ExifToolSession(ExifSessionOptions options) : impl_(new Impl) { impl_->options = std::move(options); }
ExifToolSession::~ExifToolSession() { impl_->close(); }

bool ExifToolSession::probe(const std::string& binary, std::string* detail) {
    detail::ChildProcess proc;
    if (!proc.start({binary, "-ver"}, false)) {
        if (detail) *detail = "binary not found or cannot be started: " + binary;
        return false;
    }
    std::string out;
    int rc;
    while ((rc = proc.read(out, 5000)) > 0) {}
    if (rc == 0) {
        proc.kill();
        if (detail) *detail = "no answer to \"" + binary + " -ver\"";
        return false;
    }
    int code = -1;
    const std::string version = text::trim(out);
    if (!proc.wait(5000, &code) || code != 0 || version.empty()) {
        if (detail) *detail = "\"" + binary + " -ver\" failed";
        return false;
    }
    if (detail) *detail = "ExifTool " + version;
    return true;
}

ExifRecord ExifToolSession::extract(const std::string& path) {
    const std::string problem = exifPathProblem(path, impl_->options.stayOpen);
    if (!problem.empty()) return Impl::failure("ExifTool: " + problem);
    // Persistent mode, falling back to one process per file when the persistent one cannot start.
    if (impl_->options.stayOpen && impl_->open()) return impl_->readPersistent(path);
    return impl_->readOnce(path);
}

}  // namespace sillage

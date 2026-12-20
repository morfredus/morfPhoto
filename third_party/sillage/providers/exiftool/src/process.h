// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
// A child process with a piped input and output, the same on Windows and POSIX (internal, not installed).
// Only what talking to ExifTool needs: start, write, read with a timeout, wait, kill.
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace sillage::detail {

class ChildProcess {
public:
    ChildProcess();
    ~ChildProcess();  // kills the child if it is still running
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;

    // Starts `argv[0]` (looked up on the PATH) with its output piped to us and its input piped from us
    // (`pipeInput`) or closed. Its error output is discarded: nobody would read it, and a full pipe would
    // stop the child. False when the program cannot be started.
    bool start(const std::vector<std::string>& argv, bool pipeInput);
    bool write(const std::string& bytes);
    // Appends what the child wrote to `out`, waiting up to `timeoutMs` for the first bytes.
    // Returns 1 when bytes were read, 0 on timeout, -1 when the child closed its output (or failed).
    int read(std::string& out, int timeoutMs);
    void closeInput();
    // True when the child ended within `timeoutMs`; its exit code goes to `code`.
    bool wait(int timeoutMs, int* code);
    void kill();
    bool running();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace sillage::detail

// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include <windows.h>

#include "process.h"

namespace sillage::detail {

namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return std::wstring();  // the caller tells an empty result for a non-empty text apart: it is a failure
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

// One argument as CommandLineToArgvW will read it back: quotes around anything with a space or a quote,
// backslashes doubled only where they precede a quote.
void appendArgument(std::wstring& cmd, const std::wstring& a) {
    if (!cmd.empty()) cmd += L' ';
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        cmd += a;
        return;
    }
    cmd += L'"';
    for (std::size_t i = 0;; ++i) {
        std::size_t backslashes = 0;
        while (i < a.size() && a[i] == L'\\') { ++backslashes; ++i; }
        if (i == a.size()) { cmd.append(backslashes * 2, L'\\'); break; }
        if (a[i] == L'"') { cmd.append(backslashes * 2 + 1, L'\\'); cmd += L'"'; }
        else { cmd.append(backslashes, L'\\'); cmd += a[i]; }
    }
    cmd += L'"';
}

}  // namespace

struct ChildProcess::Impl {
    HANDLE process = nullptr;
    HANDLE in = nullptr;   // our end of the child's input
    HANDLE out = nullptr;  // our end of the child's output
    bool done = false;
};

ChildProcess::ChildProcess() : impl_(new Impl) {}
ChildProcess::~ChildProcess() {
    kill();
    if (impl_->in) ::CloseHandle(impl_->in);
    if (impl_->out) ::CloseHandle(impl_->out);
    if (impl_->process) ::CloseHandle(impl_->process);
}

bool ChildProcess::start(const std::vector<std::string>& argv, bool pipeInput) {
    if (argv.empty() || impl_->process) return false;
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};  // inheritable: the child's ends
    HANDLE inRead = nullptr, inWrite = nullptr, outRead = nullptr, outWrite = nullptr;
    HANDLE nul = ::CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    bool ok = nul != INVALID_HANDLE_VALUE && ::CreatePipe(&outRead, &outWrite, &sa, 0);
    if (ok) ok = ::CreatePipe(&inRead, &inWrite, &sa, 0);
    if (ok) {  // our ends must not be inherited
        ::SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
    }
    PROCESS_INFORMATION pi = {};
    if (ok) {
        STARTUPINFOW si = {};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = pipeInput ? inRead : nul;
        si.hStdOutput = outWrite;
        si.hStdError = nul;  // discarded: nobody would read it
        std::wstring cmd;
        bool converted = true;
        for (const std::string& a : argv) {
            const std::wstring w = widen(a);
            if (w.empty() && !a.empty()) {  // an argument that cannot be converted would reach the program cut
                converted = false;
                break;
            }
            appendArgument(cmd, w);
        }
        ok = converted && ::CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi) != 0;
    }
    if (nul != INVALID_HANDLE_VALUE) ::CloseHandle(nul);
    if (outWrite) ::CloseHandle(outWrite);
    if (inRead) ::CloseHandle(inRead);
    if (!ok) {
        if (outRead) ::CloseHandle(outRead);
        if (inWrite) ::CloseHandle(inWrite);
        return false;
    }
    ::CloseHandle(pi.hThread);
    impl_->process = pi.hProcess;
    impl_->out = outRead;
    if (pipeInput) impl_->in = inWrite;
    else ::CloseHandle(inWrite);
    return true;
}

bool ChildProcess::write(const std::string& bytes) {
    if (!impl_->in) return false;
    for (std::size_t done = 0; done < bytes.size();) {
        DWORD n = 0;
        if (!::WriteFile(impl_->in, bytes.data() + done, static_cast<DWORD>(bytes.size() - done), &n, nullptr) || n == 0) return false;
        done += n;
    }
    return true;
}

int ChildProcess::read(std::string& out, int timeoutMs) {
    if (!impl_->out) return -1;
    // Anonymous pipes cannot wait with a timeout: look for bytes, sleep a little, look again.
    const ULONGLONG deadline = ::GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
    for (;;) {
        DWORD avail = 0;
        if (!::PeekNamedPipe(impl_->out, nullptr, 0, nullptr, &avail, nullptr)) return -1;  // broken pipe: the child is gone
        if (avail > 0) {
            char buf[65536];
            DWORD n = 0;
            if (!::ReadFile(impl_->out, buf, avail < sizeof buf ? avail : static_cast<DWORD>(sizeof buf), &n, nullptr) || n == 0) return -1;
            out.append(buf, n);
            return 1;
        }
        if (::GetTickCount64() >= deadline) return 0;
        ::Sleep(2);
    }
}

void ChildProcess::closeInput() {
    if (impl_->in) {
        ::CloseHandle(impl_->in);
        impl_->in = nullptr;
    }
}

bool ChildProcess::wait(int timeoutMs, int* code) {
    if (!impl_->process) return false;
    if (::WaitForSingleObject(impl_->process, static_cast<DWORD>(timeoutMs)) != WAIT_OBJECT_0) return false;
    impl_->done = true;
    DWORD c = 0;
    ::GetExitCodeProcess(impl_->process, &c);
    if (code) *code = static_cast<int>(c);
    return true;
}

void ChildProcess::kill() {
    if (!impl_->process || impl_->done) return;
    ::TerminateProcess(impl_->process, 1);
    ::WaitForSingleObject(impl_->process, 5000);
    impl_->done = true;
}

bool ChildProcess::running() {
    if (!impl_->process || impl_->done) return false;
    if (::WaitForSingleObject(impl_->process, 0) == WAIT_OBJECT_0) {
        impl_->done = true;
        return false;
    }
    return true;
}

}  // namespace sillage::detail

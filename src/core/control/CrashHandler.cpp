#include "CrashHandler.h"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstring>
#include <iostream>
#include <string>

#include "control/xojfile/SaveHandler.h"  // for SaveHandler
#include "util/PathUtil.h"
#include "util/Stacktrace.h"
#include "util/VersionInfo.h"

#include "filesystem.h"  // for path

#if defined(__unix__) || defined(__APPLE__)
#include <cerrno>

#include <unistd.h>  // for STDERR_FILENO, _exit, getpid, write
#if defined(__has_include)
#if __has_include(<execinfo.h>)
#define XOJ_HAVE_EXECINFO 1
#include <execinfo.h>
#endif
#endif
#endif

static std::atomic<const Document*> document = nullptr;
static std::atomic<int> alreadyCrashed = 0;

#if defined(__unix__) || defined(__APPLE__)
namespace {

char cachedVersionInfo[512]{};
std::atomic<size_t> cachedVersionInfoLen{0};

void writeAll(int fd, const char* data, size_t len) noexcept {
    size_t offset = 0;
    while (offset < len) {
        ssize_t written = ::write(fd, data + offset, len - offset);
        if (written > 0) {
            offset += static_cast<size_t>(written);
        } else if (written == -1 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
}

void writeStr(int fd, const char* s) noexcept {
    if (!s) {
        return;
    }
    size_t len = 0;
    while (s[len] != '\0') {
        ++len;
    }
    writeAll(fd, s, len);
}

void writeInt(int fd, int value) noexcept {
    char buf[32];
    size_t pos = sizeof(buf);
    const bool negative = value < 0;
    unsigned int u = negative ? (0u - static_cast<unsigned int>(value)) : static_cast<unsigned int>(value);
    do {
        buf[--pos] = static_cast<char>('0' + (u % 10u));
        u /= 10u;
    } while (u != 0u && pos > 0);
    if (negative && pos > 0) {
        buf[--pos] = '-';
    }
    writeAll(fd, buf + pos, sizeof(buf) - pos);
}

void cacheDiagnostics() noexcept {
    try {
        const std::string info = xoj::util::getVersionInfo();
        const size_t copyLen = std::min(info.size(), sizeof(cachedVersionInfo) - 1);
        std::memcpy(cachedVersionInfo, info.data(), copyLen);
        cachedVersionInfo[copyLen] = '\0';
        cachedVersionInfoLen.store(copyLen, std::memory_order_release);
    } catch (...) {
        cachedVersionInfoLen.store(0, std::memory_order_release);
    }

#ifdef XOJ_HAVE_EXECINFO
    // Warm up libgcc_s unwinding tables outside signal context so backtrace() avoids lazy dlopen().
    void* warmupFrame[1]{};
    (void)::backtrace(warmupFrame, 1);
#endif
}

void installSignal(int sig, void (*handler)(int)) noexcept {
    struct sigaction sa{};
    sa.sa_handler = handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    ::sigaction(sig, &sa, nullptr);
}

}  // namespace
#endif

extern "C" void forceClose(int sig) {
#if defined(__unix__) || defined(__APPLE__)
    writeStr(STDERR_FILENO, "\nForce close requested with signal ");
    writeInt(STDERR_FILENO, sig);
    writeStr(STDERR_FILENO, "\n");
    ::_exit(1);
#else
    std::signal(sig, SIG_DFL);
    std::raise(sig);
    std::_Exit(1);
#endif
}

void setEmergencyDocument(const Document* doc) { document.store(doc, std::memory_order_release); }

void emergencySave() {
    const Document* doc = document.load(std::memory_order_acquire);
    if (doc == nullptr) {
        return;
    }

    std::cerr << "Trying to emergency save the current open document..." << std::endl;

    auto const& filepath = Util::getConfigFile("emergencysave.xopp");

    SaveHandler handler;
    handler.prepareSave(doc, filepath);
    handler.saveTo(filepath);

    if (!handler.getErrorMessage().empty()) {
        std::cerr << "Error: " << handler.getErrorMessage() << std::endl;
    } else {
        std::cerr << "Successfully saved document to \"" << char_cast(filepath.u8string()) << "\"" << std::endl;
    }
}


/// Print a backtrace asynchronously-signal-safely on POSIX
extern "C" void crashHandler(int sig) {
    int crash = ++alreadyCrashed;

#if defined(__unix__) || defined(__APPLE__)
    writeStr(STDERR_FILENO, "\n\n\n*************************************************************************\n\n");
    writeStr(STDERR_FILENO, "[Crash Handler] Crashed ");
    writeInt(STDERR_FILENO, crash);
    writeStr(STDERR_FILENO, " time(s) with signal ");
    writeInt(STDERR_FILENO, sig);
    writeStr(STDERR_FILENO, "\n");

    if (crash == 1) {
        const size_t versionLen = cachedVersionInfoLen.load(std::memory_order_acquire);
        if (versionLen > 0) {
            writeAll(STDERR_FILENO, cachedVersionInfo, versionLen);
            writeStr(STDERR_FILENO, "\n");
        }
        writeStr(STDERR_FILENO, "\nTry to get a stacktrace...\n");
#ifdef XOJ_HAVE_EXECINFO
        void* frames[64]{};
        const int nFrames = ::backtrace(frames, 64);
        if (nFrames > 0) {
            ::backtrace_symbols_fd(frames, nFrames, STDERR_FILENO);
        }
#else
        writeStr(STDERR_FILENO, "No async-signal-safe stacktrace support available\n");
#endif
        if (document.load(std::memory_order_acquire) != nullptr) {
            // Diagnostics and stacktrace are already flushed via async-signal-safe write().
            // Bound best-effort emergencySave() with SIGALRM so a wedged heap/lock can never hang crash teardown.
            installSignal(SIGALRM, SIG_DFL);
            ::alarm(5);
            try {
                emergencySave();
            } catch (...) {
            }
            ::alarm(0);
        }
    }

    // Forward the signal for the system's default handling - we may get a coredump
    struct sigaction dfl{};
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    ::sigaction(sig, &dfl, nullptr);
    ::kill(::getpid(), sig);
    ::_exit(crash);
#else
    std::cerr << "\n\n\n*************************************************************************\n\n";
    std::cerr << "[Crash Handler] Crashed " << crash << " time(s) with signal " << sig << std::endl;
    if (crash == 1) {
        std::cerr << xoj::util::getVersionInfo() << std::endl;
        std::cerr << "\nTry to get a stacktrace...\n";
        Stacktrace::printStacktrace(std::cerr);
        std::cerr << std::endl;
        emergencySave();
    }
    std::signal(sig, SIG_DFL);
    std::raise(sig);
    std::_Exit(crash);
#endif
}

void installCrashHandlers() {
#if defined(__unix__) || defined(__APPLE__)
    cacheDiagnostics();
    installSignal(SIGTERM, forceClose);
    installSignal(SIGINT, forceClose);
    installSignal(SIGSEGV, crashHandler);
    installSignal(SIGFPE, crashHandler);
    installSignal(SIGILL, crashHandler);
    installSignal(SIGABRT, crashHandler);
#ifdef SIGTRAP
    installSignal(SIGTRAP, crashHandler);
#endif
#else
    std::signal(SIGTERM, forceClose);
    std::signal(SIGINT, forceClose);
    std::signal(SIGSEGV, crashHandler);
    std::signal(SIGFPE, crashHandler);
    std::signal(SIGILL, crashHandler);
    std::signal(SIGABRT, crashHandler);
#ifdef SIGTRAP
    std::signal(SIGTRAP, crashHandler);
#endif
#endif
}

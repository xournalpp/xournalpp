#include "util/Util.h"

#include <array>     // for array
#include <atomic>    // for atomic
#include <charconv>  // for to_chars, chars_format
#include <cstdlib>   // for system
#include <cstring>   // for strlen
#include <string>    // for allocator, string
#include <utility>   // for move

#include <glib.h>  // for g_ascii_formatd, g_warning

#include "util/OutputStream.h"       // for OutputStream
#include "util/PlaceholderString.h"  // for PlaceholderString
#include "util/i18n.h"               // for FS, _F

#if defined(_MSC_VER)
#include <windows.h>
#else
#include <unistd.h>  // for getpid, pid_t
#endif

namespace {
std::atomic<Util::ErrorDialogHandler> errorDialogHandler{nullptr};
}  // namespace

void Util::setErrorDialogHandler(ErrorDialogHandler handler) {
    errorDialogHandler.store(handler, std::memory_order_release);
}

void Util::showErrorDialog(const std::string& msg) {
    if (auto* handler = errorDialogHandler.load(std::memory_order_acquire)) {
        handler(msg);
    } else {
        g_warning("%s", msg.c_str());
    }
}

auto Util::getPid() -> PID {
#if defined(_MSC_VER)
    return GetCurrentProcessId();
#else
    return ::getpid();
#endif
}

void Util::writeCoordinateString(OutputStream* out, double xVal, double yVal) {
    std::array<char, 2 * G_ASCII_DTOSTR_BUF_SIZE + 2> buf{};
    auto appendVal = [&](char* dst, char* end, double val) -> char* {
        auto [ptr, ec] = std::to_chars(dst, end, val, std::chars_format::general, 8);
        if (ec == std::errc{}) {
            return ptr;
        }
        g_ascii_formatd(dst, static_cast<int>(end - dst), Util::PRECISION_FORMAT_STRING, val);
        return dst + std::strlen(dst);
    };
    char* p = appendVal(buf.data(), buf.data() + G_ASCII_DTOSTR_BUF_SIZE, xVal);
    *p++ = ' ';
    p = appendVal(p, p + G_ASCII_DTOSTR_BUF_SIZE, yVal);
    out->write(buf.data(), static_cast<size_t>(p - buf.data()));
}

void Util::systemWithMessage(const char* command) {
    if (auto errc = std::system(command); errc != 0) {
        std::string msg = FS(_F("Error {1} executing system command: {2}") % errc % command);
        Util::showErrorDialog(msg);
    }
}

bool Util::isFlatpakInstallation() { return fs::exists("/.flatpak-info"); }

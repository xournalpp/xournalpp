#include "util/logger/Logger.h"

#include <cstdio>   // for snprintf
#include <ctime>    // for localtime_r, strftime, tm
#include <fstream>  // for operator<<, basic_ostream, ofstream, ostring...
#include <mutex>    // for lock_guard, mutex
#include <sstream>  // for stringstream
#include <string>   // for char_traits, operator<<, allocator, string

#ifdef _WIN32

#include <windows.h>

inline std::string NowTime() {
    const int MAX_LEN = 200;
    char buffer[MAX_LEN]{};
    if (GetTimeFormatA(LOCALE_USER_DEFAULT, 0, 0, "HH':'mm':'ss", buffer, MAX_LEN) == 0) {
        return "Error in NowTime()";
    }

    char result[224]{};
    static DWORD first = GetTickCount();
    snprintf(result, sizeof(result), "%s.%06ld", buffer, static_cast<long>(GetTickCount() - first));
    return result;
}

#else

#include <sys/time.h>  // for gettimeofday, timeval

inline std::string NowTime() {
    struct timeval tv{};
    gettimeofday(&tv, nullptr);
    char buffer[100]{};
    tm r{};
    strftime(buffer, sizeof(buffer), "%X", localtime_r(&tv.tv_sec, &r));
    char result[128]{};
    snprintf(result, sizeof(result), "%s.%06ld", buffer, static_cast<long>(tv.tv_usec));
    return result;
}

#endif  //_WIN32

Log::Log() = default;

Log::~Log() = default;

namespace {
std::mutex logfileMutex;
std::ofstream logfile;
}  // namespace

void Log::trace(const char* callType, const char* clazz, const char* function, long obj) {
    std::ostringstream os;

    os << NowTime() << " - ";
    os << (callType ? callType : "") << " " << (clazz ? clazz : "") << ":" << (function ? function : "") << " (" << obj
       << ")\n";

    const std::string line = os.str();
    std::lock_guard lock(logfileMutex);
    if (logfile.is_open()) {
        logfile << line;
        logfile.flush();
    }
}

void Log::initlog() { initlog("xournalCalls.log"); }

void Log::initlog(const fs::path& logFile) {
    std::lock_guard lock(logfileMutex);
    if (logfile.is_open()) {
        logfile.close();
    }
    logfile.open(logFile);
}

void Log::closelog() {
    std::lock_guard lock(logfileMutex);
    if (logfile.is_open()) {
        logfile.close();
    }
}

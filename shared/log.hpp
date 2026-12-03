/*
 * log.hpp
 * -----------------------------------------------------------------------------
 * Minimal, thread-safe logging used by both bridge components.
 *
 * Output goes to OutputDebugStringA (visible in DebugView) and, optionally, to a
 * rolling text file. Logging is intentionally allocation-light and never throws
 * so it can be called from the game thread.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#ifdef _MSC_VER
#include <share.h>
#endif

namespace bridge {

enum class LogLevel { Debug = 0, Info = 1, Warn = 2, Error = 3 };

class Logger {
public:
    static Logger& instance() {
        static Logger logger;
        return logger;
    }

    void setMinLevel(LogLevel level) { minLevel_ = level; }

    // Each session starts a new file; the one before is kept as `<path>.old`. A file grown past kMaxBytes
    // in one session is rolled over the same way, so a log never takes more than twice that (it used to
    // only append: 565 MB after two months of play).
    void setFile(const std::string& path) {
        std::lock_guard<std::mutex> lock(mutex_);
        path_ = path;
        openFresh();
    }

    void log(LogLevel level, const char* fmt, ...) {
        if (static_cast<int>(level) < static_cast<int>(minLevel_)) return;

        char buffer[2048];
        va_list args;
        va_start(args, fmt);
        vsnprintf(buffer, sizeof(buffer), fmt, args);
        va_end(args);

        const char* tag = "DEBUG";
        switch (level) {
            case LogLevel::Info:  tag = "INFO";  break;
            case LogLevel::Warn:  tag = "WARN";  break;
            case LogLevel::Error: tag = "ERROR"; break;
            default:              tag = "DEBUG"; break;
        }

        std::lock_guard<std::mutex> lock(mutex_);
#ifdef _WIN32
        char line[2200];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "[bridge][%s] %s\n", tag, buffer);
        OutputDebugStringA(line);
        if (file_) {
            std::fputs(line, file_);
            std::fflush(file_);
            written_ += std::strlen(line);
            if (written_ > kMaxBytes) openFresh();
        }
#else
        std::fprintf(stderr, "[bridge][%s] %s\n", tag, buffer);
        if (file_) { std::fprintf(file_, "[bridge][%s] %s\n", tag, buffer); std::fflush(file_); }
#endif
    }

private:
    Logger() = default;
    ~Logger() {
        if (file_) std::fclose(file_);
    }
    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    static constexpr std::size_t kMaxBytes = 50u * 1024u * 1024u;

    // mutex_ held.
    void openFresh() {
        if (file_) std::fclose(file_);
        file_ = nullptr;
        written_ = 0;
        if (path_.empty()) return;
        // A review, 11-29: a failed rename (the .old file open in a viewer that does not share delete) used to be
        // followed by "w", which threw the log away. Then a name of its own (<path>.<date-time>.old), and if that
        // fails too the file is appended to, not truncated.
        const char* mode = "w";
#ifdef _WIN32
        if (!MoveFileExA(path_.c_str(), (path_ + ".old").c_str(), MOVEFILE_REPLACE_EXISTING) &&
            GetLastError() != ERROR_FILE_NOT_FOUND) {
            SYSTEMTIME t{};
            GetLocalTime(&t);
            char stamped[64];
            _snprintf_s(stamped, sizeof(stamped), _TRUNCATE, ".%04u%02u%02u-%02u%02u%02u.old", t.wYear, t.wMonth, t.wDay, t.wHour,
                        t.wMinute, t.wSecond);
            if (!MoveFileExA(path_.c_str(), (path_ + stamped).c_str(), 0)) mode = "a";
        }
#endif
#ifdef _MSC_VER
        file_ = _fsopen(path_.c_str(), mode, _SH_DENYNO);
#else
        file_ = std::fopen(path_.c_str(), mode);
#endif
        // A review, 11-29: a log that cannot be opened stopped the file log without a word; said once (DebugView).
        if (file_ == nullptr && !openFailSaid_) {
            openFailSaid_ = true;
#ifdef _WIN32
            OutputDebugStringA(("[bridge][ERROR] cannot open the log file " + path_ + " - logging to the debugger only\n").c_str());
#else
            std::fprintf(stderr, "[bridge][ERROR] cannot open the log file %s - logging to stderr only\n", path_.c_str());
#endif
        }
    }

    std::mutex mutex_;
    std::FILE* file_ = nullptr;
    std::string path_;
    std::size_t written_ = 0;
    bool openFailSaid_ = false;
    LogLevel minLevel_ = LogLevel::Info;
};

#define BR_LOG_DEBUG(...) ::bridge::Logger::instance().log(::bridge::LogLevel::Debug, __VA_ARGS__)
#define BR_LOG_INFO(...)  ::bridge::Logger::instance().log(::bridge::LogLevel::Info, __VA_ARGS__)
#define BR_LOG_WARN(...)  ::bridge::Logger::instance().log(::bridge::LogLevel::Warn, __VA_ARGS__)
#define BR_LOG_ERROR(...) ::bridge::Logger::instance().log(::bridge::LogLevel::Error, __VA_ARGS__)

}  // namespace bridge

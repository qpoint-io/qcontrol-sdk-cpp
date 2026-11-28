/**
 * @file qcontrol/log.hpp
 * @brief File logger for plugin callbacks.
 *
 * A write from a callback can itself be a file operation the host delivers
 * back into the plugin. One thread-local flag, shared by every translation
 * unit in the plugin, makes the nested write return without appending.
 */
#ifndef QCONTROL_LOG_HPP
#define QCONTROL_LOG_HPP

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>

#if defined(_WIN32)
extern "C" __declspec(dllimport) unsigned long __stdcall GetEnvironmentVariableA(const char* name,
                                                                                  char* buffer,
                                                                                  unsigned long size);
#endif

namespace qcontrol {

namespace detail {
/**
 * True while this thread is inside `Logger::write`.
 * `inline` makes every translation unit use this one flag. A per-file
 * flag would let a nested write from another file append anyway.
 */
inline thread_local bool log_in_progress = false;
}  // namespace detail

/**
 * Append-only log file.
 * The first open that succeeds owns the file. Later opens leave it there.
 * The object is not copied: it owns the `FILE` and the mutex that guards it.
 */
class Logger {
public:
    Logger() = default;

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    ~Logger() { close(); }

    /**
     * Open `QCONTROL_LOG_FILE` when that variable is set and not empty.
     * Otherwise open `/tmp/qcontrol.log`. A failed open leaves the logger
     * closed so a later open can try again.
     */
    void open() {
        const char* path = "/tmp/qcontrol.log";
        char storage[4096];
#if defined(_WIN32)
        // The host publishes the log path with SetEnvironmentVariable.
        // MinGW getenv can still report the environment from process start.
        const unsigned long length = GetEnvironmentVariableA("QCONTROL_LOG_FILE", storage, sizeof storage);
        if (length > 0 && length < sizeof storage) {
            path = storage;
        }
#else
        if (const char* env = std::getenv("QCONTROL_LOG_FILE"); env != nullptr && env[0] != '\0') {
            path = env;
        }
#endif
        open_file(path);
    }

    /** Open this path. The first successful open still wins. */
    void open(const std::filesystem::path& path) {
        const std::string native = path.string();
        open_file(native.c_str());
    }

    /**
     * Append one flushed line.
     * A write that finds this thread already inside the logger returns
     * before it touches the file. A write before a successful open
     * returns after clearing that flag, and appends nothing.
     */
    void write(std::string_view line) {
        if (detail::log_in_progress) {
            return;
        }
        detail::log_in_progress = true;
        struct Clear {
            ~Clear() { detail::log_in_progress = false; }
        } clear;

        std::lock_guard<std::mutex> lock(mutex_);
        if (file_ == nullptr) {
            return;
        }
        if (!line.empty()) {
            std::fwrite(line.data(), 1, line.size(), file_);
        }
        std::fputc('\n', file_);
        std::fflush(file_);
    }

    /**
     * Close the file. A second call is a no-op.
     * The lock is taken so a write on another thread cannot use a file
     * this call is closing. Failure to take the lock still leaves the
     * process alive: `close` is noexcept.
     */
    void close() noexcept {
        try {
            std::lock_guard<std::mutex> lock(mutex_);
            if (file_ == nullptr) {
                return;
            }
            std::fclose(file_);
            file_ = nullptr;
        } catch (...) {
        }
    }

private:
    /**
     * Open `path` if no earlier open succeeded.
     * `fopen` failure does not count as success, so the next open is free
     * to try a different path.
     */
    void open_file(const char* path) {
        if (path == nullptr) {
            return;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (file_ != nullptr) {
            return;
        }
        // Binary mode keeps the newline as one byte. Text mode on Windows
        // would store CRLF and the line would no longer be the bytes written.
        file_ = std::fopen(path, "ab");
    }

    std::FILE* file_ = nullptr;
    std::mutex mutex_;
};

}  // namespace qcontrol

#endif

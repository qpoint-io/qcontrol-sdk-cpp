/**
 * @file examples/byte-counter/src/plugin.cpp
 * @brief Count bytes read and written for each tracked file.
 *
 * Open attaches one stats object. Read and write update it. Close logs the
 * totals and the SDK destroys the object. Lines are tagged [byte_counter].
 */

#include <qcontrol/log.hpp>
#include <qcontrol/plugin.hpp>

#include <atomic>
#include <cstdio>
#include <string>

namespace {

qcontrol::Logger& logger() {
    static qcontrol::Logger log;
    return log;
}

/**
 * Counts for one open file.
 * Atomics let overlapping reads of different files stay independent even
 * when two callbacks touch different objects at the same time.
 */
struct FileStats {
    std::string path;
    std::atomic<std::size_t> bytes_read{0};
    std::atomic<std::size_t> bytes_written{0};
    std::atomic<std::size_t> read_calls{0};
    std::atomic<std::size_t> write_calls{0};

    explicit FileStats(std::string path) : path(std::move(path)) {}

    FileStats(const FileStats&) = delete;
    FileStats& operator=(const FileStats&) = delete;

    FileStats(FileStats&& other) noexcept
        : path(std::move(other.path)),
          bytes_read(other.bytes_read.load()),
          bytes_written(other.bytes_written.load()),
          read_calls(other.read_calls.load()),
          write_calls(other.write_calls.load()) {}
};

std::string count_text(std::size_t value) {
    char text[32];
    std::snprintf(text, sizeof text, "%zu", value);
    return text;
}

/**
 * Track ordinary files and ignore proc, sys, and dev.
 * Those paths are noisy and are not the files the example is counting.
 */
struct ByteCounter {
    qcontrol::Status on_init(std::string_view) {
        logger().open();
        logger().write("[byte_counter] initializing...");
        return qcontrol::ok;
    }

    void on_cleanup() { logger().write("[byte_counter] cleanup complete"); }

    qcontrol::FileOpenResult on_open(const qcontrol::FileOpenEvent& event) {
        if (!event.succeeded()) {
            return qcontrol::pass;
        }
        const std::string_view path = event.path();
        if (path.starts_with("/proc/") || path.starts_with("/sys/") || path.starts_with("/dev/")) {
            return qcontrol::pass;
        }
        logger().write("[byte_counter] tracking: " + std::string(path));
        return qcontrol::track(FileStats{std::string(path)});
    }

    qcontrol::FileAction on_read(FileStats& stats, const qcontrol::FileReadEvent& event) {
        if (event.result() > 0) {
            stats.bytes_read.fetch_add(static_cast<std::size_t>(event.result()));
            stats.read_calls.fetch_add(1);
        }
        return qcontrol::pass;
    }

    qcontrol::FileAction on_write(FileStats& stats, const qcontrol::FileWriteEvent& event) {
        if (event.result() > 0) {
            stats.bytes_written.fetch_add(static_cast<std::size_t>(event.result()));
            stats.write_calls.fetch_add(1);
        }
        return qcontrol::pass;
    }

    void on_close(FileStats& stats, const qcontrol::FileCloseEvent&) {
        logger().write("[byte_counter] " + stats.path + ": read " + count_text(stats.bytes_read.load()) + " bytes (" +
                       count_text(stats.read_calls.load()) + " calls), wrote " +
                       count_text(stats.bytes_written.load()) + " bytes (" + count_text(stats.write_calls.load()) +
                       " calls)");
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<ByteCounter>("byte_counter")
                    .on_init(&ByteCounter::on_init)
                    .on_cleanup(&ByteCounter::on_cleanup)
                    .on_file_open(&ByteCounter::on_open)
                    .on_file_read(&ByteCounter::on_read)
                    .on_file_write(&ByteCounter::on_write)
                    .on_file_close(&ByteCounter::on_close));

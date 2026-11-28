/**
 * @file examples/file-logger/src/plugin.cpp
 * @brief Log file open, read, write, and close.
 *
 * The log file is QCONTROL_LOG_FILE, or /tmp/qcontrol.log when that is unset.
 * Each line is tagged [file_logger]. The plugin does not track file state.
 */

#include <qcontrol/log.hpp>
#include <qcontrol/plugin.hpp>

#include <cstdio>
#include <string>

namespace {

/**
 * The process-wide log for this plugin.
 * One logger keeps the file open across callbacks. The first successful
 * open wins, matching the SDK logger.
 */
qcontrol::Logger& logger() {
    static qcontrol::Logger log;
    return log;
}

/** Format one decimal or hex field without pulling in a formatter library. */
std::string number(long long value, bool hex) {
    char text[32];
    if (hex) {
        std::snprintf(text, sizeof text, "0x%llx", static_cast<unsigned long long>(value));
    } else {
        std::snprintf(text, sizeof text, "%lld", value);
    }
    return text;
}

/**
 * File logger callbacks.
 * Open, read, write, and close each write one line and then pass.
 */
struct FileLogger {
    qcontrol::Status on_init(std::string_view) {
        logger().open();
        logger().write("[file_logger] initializing...");
        return qcontrol::ok;
    }

    qcontrol::FileOpenResult on_open(const qcontrol::FileOpenEvent& event) const {
        logger().write("[file_logger] open(\"" + std::string(event.path()) + "\", " + number(event.flags(), true) +
                       ") = " + number(event.result(), false));
        return qcontrol::pass;
    }

    qcontrol::FileAction on_read(const qcontrol::FileReadEvent& event) const {
        logger().write("[file_logger] read(" + number(event.fd(), false) + ", buf, " + number(event.count(), false) +
                       ") = " + number(event.result(), false));
        return qcontrol::pass;
    }

    qcontrol::FileAction on_write(const qcontrol::FileWriteEvent& event) const {
        logger().write("[file_logger] write(" + number(event.fd(), false) + ", buf, " +
                       number(event.count(), false) + ") = " + number(event.result(), false));
        return qcontrol::pass;
    }

    void on_close(const qcontrol::FileCloseEvent& event) const {
        logger().write("[file_logger] close(" + number(event.fd(), false) + ") = " + number(event.result(), false));
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<FileLogger>("file_logger")
                    .on_init(&FileLogger::on_init)
                    .on_file_open(&FileLogger::on_open)
                    .on_file_read(&FileLogger::on_read)
                    .on_file_write(&FileLogger::on_write)
                    .on_file_close(&FileLogger::on_close));

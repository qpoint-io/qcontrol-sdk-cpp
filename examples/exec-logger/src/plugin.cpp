/**
 * @file examples/exec-logger/src/plugin.cpp
 * @brief Log process spawns, stdio, and exits.
 *
 * The log file is QCONTROL_LOG_FILE, or /tmp/qcontrol.log when that is unset.
 * Each line is tagged [exec_logger]. A spawn that passes is not tracked, so
 * the host does not deliver the later callbacks for that child. The stdio
 * and exit members are still registered for a host that does call them.
 */

#include <qcontrol/log.hpp>
#include <qcontrol/plugin.hpp>

#include <cstdio>
#include <string>

namespace {

/**
 * The process-wide log for this plugin.
 * One logger keeps the file open across callbacks.
 */
qcontrol::Logger& logger() {
    static qcontrol::Logger log;
    return log;
}

/** Format one decimal field without pulling in a formatter library. */
std::string number(long long value) {
    char text[32];
    std::snprintf(text, sizeof text, "%lld", value);
    return text;
}

/**
 * Exec logger callbacks.
 * The spawn line lists the path, each argument, and the working directory
 * when the host supplied one.
 */
struct ExecLogger {
    qcontrol::Status on_init(std::string_view) {
        logger().open();
        logger().write("[exec_logger] initializing...");
        return qcontrol::ok;
    }

    void on_cleanup() { logger().write("[exec_logger] cleanup complete"); }

    qcontrol::ExecResult on_exec(const qcontrol::ExecEvent& event) const {
        logger().write("[exec_logger] exec(\"" + std::string(event.path()) + "\")");
        std::size_t index = 0;
        for (std::string_view arg : event.argv()) {
            logger().write("[exec_logger]   argv[" + number(static_cast<long long>(index)) + "] = \"" +
                           std::string(arg) + "\"");
            ++index;
        }
        if (!event.cwd().empty()) {
            logger().write("[exec_logger]   cwd = \"" + std::string(event.cwd()) + "\"");
        }
        return qcontrol::pass;
    }

    qcontrol::ExecAction on_stdin(const qcontrol::StdinEvent& event) const {
        logger().write("[exec_logger] stdin(pid=" + number(event.pid()) + ", count=" +
                       number(static_cast<long long>(event.count())) + ")");
        return qcontrol::pass;
    }

    qcontrol::ExecAction on_stdout(const qcontrol::StdoutEvent& event) const {
        logger().write("[exec_logger] stdout(pid=" + number(event.pid()) + ", count=" +
                       number(static_cast<long long>(event.count())) + ") = " + number(event.result()));
        return qcontrol::pass;
    }

    qcontrol::ExecAction on_stderr(const qcontrol::StderrEvent& event) const {
        logger().write("[exec_logger] stderr(pid=" + number(event.pid()) + ", count=" +
                       number(static_cast<long long>(event.count())) + ") = " + number(event.result()));
        return qcontrol::pass;
    }

    void on_exit(const qcontrol::ExitEvent& event) const {
        if (event.exited_normally()) {
            logger().write("[exec_logger] exit(pid=" + number(event.pid()) + ", code=" +
                           number(event.exit_code()) + ")");
        } else {
            logger().write("[exec_logger] exit(pid=" + number(event.pid()) + ", signal=" +
                           number(event.exit_signal()) + ")");
        }
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<ExecLogger>("exec_logger")
                    .on_init(&ExecLogger::on_init)
                    .on_cleanup(&ExecLogger::on_cleanup)
                    .on_exec(&ExecLogger::on_exec)
                    .on_exec_stdin(&ExecLogger::on_stdin)
                    .on_exec_stdout(&ExecLogger::on_stdout)
                    .on_exec_stderr(&ExecLogger::on_stderr)
                    .on_exec_exit(&ExecLogger::on_exit));

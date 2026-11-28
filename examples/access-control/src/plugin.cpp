/**
 * @file examples/access-control/src/plugin.cpp
 * @brief Block opens whose path starts with /tmp/secret.
 *
 * The decision is made at open, after the host has already completed the
 * syscall. Block asks the host to close the descriptor and fail the caller.
 * Lines are tagged [access_control].
 */

#include <qcontrol/log.hpp>
#include <qcontrol/plugin.hpp>

#include <string>

namespace {

qcontrol::Logger& logger() {
    static qcontrol::Logger log;
    return log;
}

/**
 * Deny /tmp/secret and let every other open through.
 * The prefix is the whole policy. There is no per-file state.
 */
struct AccessControl {
    qcontrol::Status on_init(std::string_view) {
        logger().open();
        logger().write("[access_control] initializing - blocking /tmp/secret*");
        return qcontrol::ok;
    }

    qcontrol::FileOpenResult on_open(const qcontrol::FileOpenEvent& event) const {
        const std::string_view path = event.path();
        if (path.starts_with("/tmp/secret")) {
            logger().write("[access_control] BLOCKED: " + std::string(path));
            return qcontrol::block;
        }
        return qcontrol::pass;
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<AccessControl>("access_control")
                    .on_init(&AccessControl::on_init)
                    .on_file_open(&AccessControl::on_open));

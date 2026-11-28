/**
 * @file examples/net-transform/src/plugin.cpp
 * @brief Rewrite plaintext responses on a tracked connection.
 *
 * The log file is QCONTROL_LOG_FILE, or /tmp/qcontrol.log when that is unset.
 * Each line is tagged [net_transform]. A successful connect installs two
 * same-length replacements on received bytes: hello becomes hullo, and
 * server becomes client. A failed connect stores nothing.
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
 * Net transform callbacks.
 * Domain and close take no user object. The session stores the receive
 * pipeline and nothing else, so those members stay stateless.
 */
struct NetTransform {
    qcontrol::Status on_init(std::string_view) {
        logger().open();
        logger().write("[net_transform] initializing...");
        return qcontrol::ok;
    }

    void on_cleanup() { logger().write("[net_transform] cleanup complete"); }

    qcontrol::ConnectResult on_connect(const qcontrol::ConnectEvent& event) const {
        if (!event.succeeded()) {
            return qcontrol::pass;
        }
        logger().write("[net_transform] intercepting " + std::string(event.dst_addr()) + ":" +
                       number(event.dst_port()));
        const qcontrol::Pattern replacements[] = {
            qcontrol::Pattern("hello", "hullo"),
            qcontrol::Pattern("server", "client"),
        };
        return qcontrol::ConnectResult::session(
            qcontrol::NetSession::build().recv(qcontrol::NetRwConfig{}.patterns(replacements)));
    }

    qcontrol::NetPhaseAction on_domain(const qcontrol::DomainEvent& event) const {
        logger().write("[net_transform] domain(fd=" + number(event.fd()) + ", domain=" +
                       std::string(event.domain()) + ")");
        return qcontrol::pass;
    }

    void on_close(const qcontrol::CloseEvent& event) const {
        logger().write("[net_transform] close(fd=" + number(event.fd()) + ") = " + number(event.result()));
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<NetTransform>("net_transform")
                    .on_init(&NetTransform::on_init)
                    .on_cleanup(&NetTransform::on_cleanup)
                    .on_net_connect(&NetTransform::on_connect)
                    .on_net_domain(&NetTransform::on_domain)
                    .on_net_close(&NetTransform::on_close));

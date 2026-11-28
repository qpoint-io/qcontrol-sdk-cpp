/**
 * @file examples/net-logger/src/plugin.cpp
 * @brief Log connect, accept, discovery, send, receive, and close.
 *
 * The log file is QCONTROL_LOG_FILE, or /tmp/qcontrol.log when that is unset.
 * Each line is tagged [net_logger]. Connect and accept store an empty user
 * object so the host keeps delivering the later callbacks for that connection.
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

/** Empty object stored so the host tracks the connection. */
struct TrackedState {};

/**
 * Net logger callbacks.
 * A source address is logged only when the host supplied one. A cipher is
 * logged only when the handshake carried one.
 */
struct NetLogger {
    qcontrol::Status on_init(std::string_view) {
        logger().open();
        logger().write("[net_logger] initializing...");
        return qcontrol::ok;
    }

    void on_cleanup() { logger().write("[net_logger] cleanup complete"); }

    qcontrol::ConnectResult on_connect(const qcontrol::ConnectEvent& event) const {
        logger().write("[net_logger] connect(fd=" + number(event.fd()) + ", dst=" + std::string(event.dst_addr()) +
                       ":" + number(event.dst_port()) + ") = " + number(event.result()));
        if (!event.src_addr().empty()) {
            logger().write("[net_logger]   src=" + std::string(event.src_addr()) + ":" + number(event.src_port()));
        }
        return qcontrol::ConnectResult::session(qcontrol::NetSession::build().state(TrackedState{}));
    }

    qcontrol::AcceptResult on_accept(const qcontrol::AcceptEvent& event) const {
        logger().write("[net_logger] accept(fd=" + number(event.fd()) + ", listen_fd=" + number(event.listen_fd()) +
                       ", src=" + std::string(event.src_addr()) + ":" + number(event.src_port()) + ") = " +
                       number(event.result()));
        return qcontrol::AcceptResult::session(qcontrol::NetSession::build().state(TrackedState{}));
    }

    qcontrol::NetPhaseAction on_tls(TrackedState&, const qcontrol::TlsEvent& event) const {
        logger().write("[net_logger] tls(fd=" + number(event.fd()) + ", version=" + std::string(event.version()) +
                       ")");
        if (!event.cipher().empty()) {
            logger().write("[net_logger]   cipher=" + std::string(event.cipher()));
        }
        return qcontrol::pass;
    }

    qcontrol::NetPhaseAction on_domain(TrackedState&, const qcontrol::DomainEvent& event) const {
        logger().write("[net_logger] domain(fd=" + number(event.fd()) + ", domain=" + std::string(event.domain()) +
                       ")");
        return qcontrol::pass;
    }

    qcontrol::NetPhaseAction on_protocol(TrackedState&, const qcontrol::ProtocolEvent& event) const {
        logger().write("[net_logger] protocol(fd=" + number(event.fd()) +
                       ", protocol=" + std::string(event.protocol()) + ")");
        return qcontrol::pass;
    }

    qcontrol::NetAction on_send(TrackedState&, const qcontrol::SendEvent& event) const {
        logger().write("[net_logger] send(fd=" + number(event.fd()) + ", count=" +
                       number(static_cast<long long>(event.count())) + ")");
        return qcontrol::pass;
    }

    qcontrol::NetAction on_recv(TrackedState&, const qcontrol::RecvEvent& event) const {
        logger().write("[net_logger] recv(fd=" + number(event.fd()) + ", count=" +
                       number(static_cast<long long>(event.count())) + ") = " + number(event.result()));
        return qcontrol::pass;
    }

    void on_close(TrackedState&, const qcontrol::CloseEvent& event) const {
        logger().write("[net_logger] close(fd=" + number(event.fd()) + ") = " + number(event.result()));
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<NetLogger>("net_logger")
                    .on_init(&NetLogger::on_init)
                    .on_cleanup(&NetLogger::on_cleanup)
                    .on_net_connect(&NetLogger::on_connect)
                    .on_net_accept(&NetLogger::on_accept)
                    .on_net_tls(&NetLogger::on_tls)
                    .on_net_domain(&NetLogger::on_domain)
                    .on_net_protocol(&NetLogger::on_protocol)
                    .on_net_send(&NetLogger::on_send)
                    .on_net_recv(&NetLogger::on_recv)
                    .on_net_close(&NetLogger::on_close));

/**
 * @file examples/websocket-rewrite/src/plugin.cpp
 * @brief Rewrite logical WebSocket text in both directions.
 *
 * Open stores the connection and exchange ids for the upgraded stream.
 * A client-to-server `ping` becomes `ping from qcontrol`. A server-to-client
 * `hello` becomes `hello from qcontrol`. Binary messages and messages the
 * host will not let the plugin edit are forwarded unchanged.
 */

#include <qcontrol/plugin.hpp>

#include <cstdint>
#include <string_view>

namespace {

/**
 * Counts rewritten messages on one upgraded stream.
 * Open fills the ids. Send and recv increment `rewritten` when they replace
 * a matching text payload.
 */
struct WebSocketState {
    std::uint64_t connection_id = 0;
    std::uint64_t exchange_id = 0;
    std::uint64_t rewritten = 0;
};

/**
 * Replace one text payload when it matches `expected`.
 * The ids are read so the stream stays tied to the connection that opened it.
 * A miss returns pass and leaves the host payload alone.
 */
qcontrol::StreamAction rewrite_message(WebSocketState& state, qcontrol::WebSocketMessageEvent& event,
                                       std::string_view expected, std::string_view replacement) {
    const qcontrol::StreamContext ctx = event.ctx();
    (void)state.connection_id;
    (void)state.exchange_id;
    (void)ctx.connection_id();
    (void)ctx.exchange_id();
    (void)ctx.protocol();
    if (event.kind() != qcontrol::WebSocketMessageKind::text || !event.can_mutate()) {
        return qcontrol::pass;
    }
    const auto text = event.text_utf8();
    if (!text.has_value() || *text != expected) {
        return qcontrol::pass;
    }
    ++state.rewritten;
    event.assign(replacement);
    return qcontrol::pass;
}

/**
 * WebSocket rewrite callbacks.
 * Open is the only callback that creates the first object. Later callbacks
 * see that same object.
 */
struct WebSocketRewrite {
    qcontrol::StreamAction on_open(const qcontrol::WebSocketOpenEvent& event) const {
        const qcontrol::StreamContext ctx = event.ctx();
        (void)event.subprotocol();
        (void)event.extensions();
        WebSocketState state;
        state.connection_id = ctx.connection_id();
        state.exchange_id = ctx.exchange_id();
        return qcontrol::track(std::move(state));
    }

    qcontrol::StreamAction on_send(WebSocketState& state, qcontrol::WebSocketMessageEvent& event) const {
        return rewrite_message(state, event, "ping", "ping from qcontrol");
    }

    qcontrol::StreamAction on_recv(WebSocketState& state, qcontrol::WebSocketMessageEvent& event) const {
        return rewrite_message(state, event, "hello", "hello from qcontrol");
    }

    void on_close(WebSocketState& state, const qcontrol::WebSocketCloseEvent& event) const {
        (void)state.rewritten;
        (void)event.direction();
        (void)event.code();
        (void)event.clean();
        (void)event.reason();
        (void)event.ctx().connection_id();
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<WebSocketRewrite>("websocket_rewrite")
                    .on_websocket_open(&WebSocketRewrite::on_open)
                    .on_websocket_send(&WebSocketRewrite::on_send)
                    .on_websocket_recv(&WebSocketRewrite::on_recv)
                    .on_websocket_close(&WebSocketRewrite::on_close));

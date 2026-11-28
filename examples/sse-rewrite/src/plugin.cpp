/**
 * @file examples/sse-rewrite/src/plugin.cpp
 * @brief Rewrite parsed SSE records on one response stream.
 *
 * Open stores the connection and exchange ids. A mutable `message` event
 * whose data is `ping` becomes a `status` event with a counted id, a retry
 * of 1500, and data `pong from qcontrol`. Other records are forwarded.
 */

#include <qcontrol/plugin.hpp>

#include <cstdint>
#include <string>

namespace {

/**
 * Counts rewritten records on one SSE stream.
 * Open fills the ids. The event callback increments `rewritten` when it
 * changes a matching record.
 */
struct SseState {
    std::uint64_t connection_id = 0;
    std::uint64_t exchange_id = 0;
    std::uint64_t rewritten = 0;
};

/**
 * SSE rewrite callbacks.
 * The id text is `rewritten-N` for the Nth record this stream changes.
 */
struct SseRewrite {
    qcontrol::StreamAction on_open(const qcontrol::SseOpenEvent& event) const {
        const qcontrol::StreamContext ctx = event.ctx();
        (void)event.content_type();
        SseState state;
        state.connection_id = ctx.connection_id();
        state.exchange_id = ctx.exchange_id();
        return qcontrol::track(std::move(state));
    }

    qcontrol::StreamAction on_event(SseState& state, qcontrol::SseEvent& event) const {
        const qcontrol::StreamContext ctx = event.ctx();
        (void)state.connection_id;
        (void)state.exchange_id;
        (void)ctx.connection_id();
        (void)ctx.exchange_id();
        (void)ctx.protocol();
        const auto name = event.event_name_utf8();
        const auto data = event.data_utf8();
        if (!event.can_mutate() || !name.has_value() || *name != "message" || !data.has_value() || *data != "ping") {
            return qcontrol::pass;
        }
        ++state.rewritten;
        event.set_event_name("status");
        event.set_id("rewritten-" + std::to_string(state.rewritten));
        event.set_retry(1500);
        event.set_data("pong from qcontrol");
        return qcontrol::pass;
    }

    void on_close(SseState& state, const qcontrol::SseCloseEvent& event) const {
        (void)state.rewritten;
        (void)event.reason();
        (void)event.ctx().http_version();
        (void)event.ctx().connection_id();
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<SseRewrite>("sse_rewrite")
                    .on_sse_open(&SseRewrite::on_open)
                    .on_sse_event(&SseRewrite::on_event)
                    .on_sse_close(&SseRewrite::on_close));

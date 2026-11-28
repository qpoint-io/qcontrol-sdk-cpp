/**
 * @file examples/http-logger/src/plugin.cpp
 * @brief Log one HTTP exchange from the request through close.
 *
 * The log file is QCONTROL_LOG_FILE, or /tmp/qcontrol.log when that is unset.
 * Each line is tagged [http_logger]. The request callback copies the method
 * and raw target into the exchange object, because those views die when the
 * callback returns. Later callbacks update the status and the body counts.
 */

#include <qcontrol/log.hpp>
#include <qcontrol/plugin.hpp>

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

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
std::string number(unsigned long long value) {
    char text[32];
    std::snprintf(text, sizeof text, "%llu", value);
    return text;
}

/** Version text a log line can print. Unknown host values stay `unknown`. */
std::string_view version_name(qcontrol::HttpVersion version) {
    if (version == qcontrol::HttpVersion::http10) {
        return "http/1.0";
    }
    if (version == qcontrol::HttpVersion::http11) {
        return "http/1.1";
    }
    if (version == qcontrol::HttpVersion::http2) {
        return "http/2";
    }
    return "unknown";
}

/** Close-reason text. An unrecognized host value is logged as `complete`. */
std::string_view reason_name(qcontrol::HttpCloseReason reason) {
    if (reason == qcontrol::HttpCloseReason::aborted) {
        return "aborted";
    }
    if (reason == qcontrol::HttpCloseReason::parse_error) {
        return "parse_error";
    }
    if (reason == qcontrol::HttpCloseReason::connection_closed) {
        return "connection_closed";
    }
    if (reason == qcontrol::HttpCloseReason::upgraded) {
        return "upgraded";
    }
    return "complete";
}

/** `stream_id` text. HTTP/1 leaves the optional empty, which prints as `-`. */
std::string stream_text(std::optional<std::uint32_t> stream_id) {
    if (!stream_id.has_value()) {
        return "-";
    }
    return number(*stream_id);
}

std::string_view flag_text(bool set) { return set ? "true" : "false"; }

/**
 * Counts and names remembered for one exchange.
 * The request callback fills the strings. Later callbacks write the status
 * and the body totals through the reference the host passes back.
 */
struct ExchangeState {
    std::uint64_t exchange_id = 0;
    std::string method;
    std::string raw_target;
    std::uint16_t status_code = 0;
    std::uint64_t request_body_bytes = 0;
    std::uint64_t response_body_bytes = 0;
};

/**
 * HTTP logger callbacks.
 * Every callback after the request receives the same `ExchangeState`. A
 * missing object skips that member, which is how a pass request stays quiet.
 */
struct HttpLogger {
    qcontrol::Status on_init(std::string_view) {
        logger().open();
        logger().write("[http_logger] initializing...");
        return qcontrol::ok;
    }

    void on_cleanup() { logger().write("[http_logger] cleanup complete"); }

    qcontrol::HttpRequestAction on_request(const qcontrol::HttpRequestEvent& event) const {
        const qcontrol::HttpContext ctx = event.ctx();
        ExchangeState state;
        state.exchange_id = ctx.exchange_id();
        state.method = std::string(event.method());
        state.raw_target = std::string(event.raw_target());
        logger().write("[http_logger] request exchange=" + number(state.exchange_id) + " " + state.method + " " +
                       state.raw_target);
        logger().write("[http_logger]   version=" + std::string(version_name(ctx.version())) +
                       " stream_id=" + stream_text(ctx.stream_id()) + " headers=" + number(event.header_count()));
        return qcontrol::track(std::move(state));
    }

    qcontrol::HttpAction on_request_body(ExchangeState& state, const qcontrol::HttpBodyEvent& event) const {
        state.request_body_bytes += event.bytes().size();
        logger().write("[http_logger] request_body exchange=" + number(state.exchange_id) +
                       " bytes=" + number(event.bytes().size()) + " offset=" + number(event.offset()));
        return qcontrol::pass;
    }

    qcontrol::HttpAction on_request_trailers(ExchangeState& state, const qcontrol::HttpTrailersEvent& event) const {
        logger().write("[http_logger] request_trailers exchange=" + number(state.exchange_id) +
                       " count=" + number(event.header_count()));
        return qcontrol::pass;
    }

    void on_request_done(ExchangeState& state, const qcontrol::HttpMessageDoneEvent& event) const {
        logger().write("[http_logger] request_done exchange=" + number(state.exchange_id) +
                       " body_bytes=" + number(event.body_bytes()));
    }

    qcontrol::HttpAction on_response(ExchangeState& state, const qcontrol::HttpResponseEvent& event) const {
        state.status_code = event.status_code();
        logger().write("[http_logger] response exchange=" + number(state.exchange_id) +
                       " status=" + number(state.status_code) + " " + state.method + " " + state.raw_target);
        logger().write("[http_logger]   version=" + std::string(version_name(event.ctx().version())) +
                       " headers=" + number(event.header_count()));
        return qcontrol::pass;
    }

    qcontrol::HttpAction on_response_body(ExchangeState& state, const qcontrol::HttpBodyEvent& event) const {
        state.response_body_bytes += event.bytes().size();
        logger().write("[http_logger] response_body exchange=" + number(state.exchange_id) +
                       " bytes=" + number(event.bytes().size()) + " offset=" + number(event.offset()));
        return qcontrol::pass;
    }

    qcontrol::HttpAction on_response_trailers(ExchangeState& state, const qcontrol::HttpTrailersEvent& event) const {
        logger().write("[http_logger] response_trailers exchange=" + number(state.exchange_id) +
                       " count=" + number(event.header_count()));
        return qcontrol::pass;
    }

    void on_response_done(ExchangeState& state, const qcontrol::HttpMessageDoneEvent& event) const {
        logger().write("[http_logger] response_done exchange=" + number(state.exchange_id) +
                       " body_bytes=" + number(event.body_bytes()));
    }

    void on_close(ExchangeState& state, const qcontrol::HttpExchangeCloseEvent& event) const {
        logger().write("[http_logger] close exchange=" + number(state.exchange_id) +
                       " status=" + number(state.status_code) +
                       " request_bytes=" + number(state.request_body_bytes) +
                       " response_bytes=" + number(state.response_body_bytes) +
                       " reason=" + std::string(reason_name(event.reason())));
        logger().write("[http_logger]   request_done=" + std::string(flag_text(event.flags().request_done())) +
                       " response_done=" + std::string(flag_text(event.flags().response_done())));
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<HttpLogger>("http_logger")
                    .on_init(&HttpLogger::on_init)
                    .on_cleanup(&HttpLogger::on_cleanup)
                    .on_http_request(&HttpLogger::on_request)
                    .on_http_request_body(&HttpLogger::on_request_body)
                    .on_http_request_trailers(&HttpLogger::on_request_trailers)
                    .on_http_request_done(&HttpLogger::on_request_done)
                    .on_http_response(&HttpLogger::on_response)
                    .on_http_response_body(&HttpLogger::on_response_body)
                    .on_http_response_trailers(&HttpLogger::on_response_trailers)
                    .on_http_response_done(&HttpLogger::on_response_done)
                    .on_http_exchange_close(&HttpLogger::on_close));

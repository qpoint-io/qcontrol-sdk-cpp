/**
 * @file examples/http-rewrite/src/plugin.cpp
 * @brief Normalize HTTP headers and mark one buffered JSON object.
 *
 * The request drops `proxy-connection` and sets `x-qcontrol`. A response for
 * `/api/profile` asks the host to buffer the body and sets `content-type`.
 * The body callback inserts `"rewritten":true` before the last `}` of an
 * object that does not already contain that field. This is a byte edit. The
 * SDK does not parse or serialize JSON.
 */

#include <qcontrol/plugin.hpp>

#include <string_view>

namespace {

/**
 * Whether this exchange's response body should be marked.
 * The request callback stores it. The response callbacks only read it.
 */
struct ExchangeState {
    bool rewrite_response = false;
};

/**
 * Header and body edits for one exchange.
 * A path other than `/api/profile` still normalizes the request headers and
 * then leaves the response alone.
 */
struct HttpRewrite {
    qcontrol::HttpRequestAction on_request(qcontrol::HttpRequestEvent& event) const {
        if (auto headers = event.headers_mut()) {
            headers->remove("proxy-connection");
            headers->set("x-qcontrol", "1");
        }
        return qcontrol::track(ExchangeState{event.path() == "/api/profile"});
    }

    qcontrol::HttpAction on_response(ExchangeState& state, qcontrol::HttpResponseEvent& event) const {
        if (!state.rewrite_response) {
            return qcontrol::pass;
        }
        if (auto headers = event.headers_mut()) {
            headers->set("content-type", "application/json");
        }
        return qcontrol::HttpAction::pass().with_body_mode(qcontrol::BodyMode::buffer);
    }

    /**
     * Insert the rewritten field when the buffered body is one JSON object.
     * The insert sits before the final `}`. A body that is not an object, or
     * that already contains the field, is left as the host delivered it.
     */
    qcontrol::HttpAction on_response_body(ExchangeState& state, qcontrol::HttpBodyEvent& event) const {
        if (!state.rewrite_response || !event.end_of_stream()) {
            return qcontrol::pass;
        }
        auto body = event.body_mut();
        if (!body.has_value()) {
            return qcontrol::pass;
        }
        const std::string_view text = body->text();
        if (text.empty() || text.front() != '{') {
            return qcontrol::pass;
        }
        if (text.find("\"rewritten\"") != std::string_view::npos) {
            return qcontrol::pass;
        }
        const std::size_t close = text.rfind('}');
        if (close == std::string_view::npos) {
            return qcontrol::pass;
        }
        body->insert(close, ",\"rewritten\":true");
        return qcontrol::pass;
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<HttpRewrite>("http_rewrite")
                    .on_http_request(&HttpRewrite::on_request)
                    .on_http_response(&HttpRewrite::on_response)
                    .on_http_response_body(&HttpRewrite::on_response_body));

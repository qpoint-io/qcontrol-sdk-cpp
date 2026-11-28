/**
 * @file examples/content-filter/src/plugin.cpp
 * @brief Redact sensitive tokens in .txt and .log reads.
 *
 * A successful open of those extensions returns a read pipeline. The host
 * prepends [FILTERED], then replaces password, secret, api_key, and token.
 * Lines are tagged [content_filter].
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
 * Path remembered so close can name the file.
 * The redaction itself is the read config, not code in the read callback.
 */
struct FilterState {
    std::string path;
    explicit FilterState(std::string path) : path(std::move(path)) {}
};

/** True for the extensions this plugin rewrites. */
bool filtered_extension(std::string_view path) {
    return path.ends_with(".txt") || path.ends_with(".log");
}

/**
 * Attach a read pipeline to text and log files.
 * Other opens pass through with no session.
 */
struct ContentFilter {
    qcontrol::Status on_init(std::string_view) {
        logger().open();
        logger().write("[content_filter] initializing...");
        return qcontrol::ok;
    }

    void on_cleanup() { logger().write("[content_filter] cleanup complete"); }

    qcontrol::FileOpenResult on_open(const qcontrol::FileOpenEvent& event) {
        if (!event.succeeded()) {
            return qcontrol::pass;
        }
        const std::string_view path = event.path();
        if (!filtered_extension(path)) {
            return qcontrol::pass;
        }
        logger().write("[content_filter] filtering: " + std::string(path));
        return qcontrol::FileOpenResult::session(
            qcontrol::FileSession::build().state(FilterState{std::string(path)}).read(
                qcontrol::FileRwConfig{}
                    .prefix("[FILTERED]\n")
                    .replace("password", "********")
                    .replace("secret", "[REDACTED]")
                    .replace("api_key", "[HIDDEN]")
                    .replace("token", "[HIDDEN]")));
    }

    void on_close(FilterState& state, const qcontrol::FileCloseEvent&) {
        logger().write("[content_filter] closed: " + state.path);
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<ContentFilter>("content_filter")
                    .on_init(&ContentFilter::on_init)
                    .on_cleanup(&ContentFilter::on_cleanup)
                    .on_file_open(&ContentFilter::on_open)
                    .on_file_close(&ContentFilter::on_close));

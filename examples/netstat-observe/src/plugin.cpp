/**
 * @file examples/netstat-observe/src/plugin.cpp
 * @brief Count netstat events in each batch.
 *
 * The callback prints one line per batch. Batch boundaries carry no meaning,
 * so a measurement that wants a total adds across batches. The batch is
 * valid only for this call. The line names each kind that appeared, in
 * alphabetical order, matching the Rust example's sorted counts.
 */

#include <qcontrol/plugin.hpp>

#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

namespace {

/**
 * The name printed for one event kind.
 * The names are the host's event rows. An unrecognized record keeps that
 * label so a newer host still shows up in the count.
 */
std::string_view kind_name(const qcontrol::NetstatEventKind& kind) {
    return std::visit(
        [](const auto& value) -> std::string_view {
            using Kind = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Kind, qcontrol::Opened>) {
                return "opened";
            } else if constexpr (std::is_same_v<Kind, qcontrol::Connecting>) {
                return "connecting";
            } else if constexpr (std::is_same_v<Kind, qcontrol::Connected>) {
                return "connected";
            } else if constexpr (std::is_same_v<Kind, qcontrol::ConnectFailed>) {
                return "connect_failed";
            } else if constexpr (std::is_same_v<Kind, qcontrol::ConnectAbandoned>) {
                return "connect_abandoned";
            } else if constexpr (std::is_same_v<Kind, qcontrol::LocalEndpoint>) {
                return "local_endpoint";
            } else if constexpr (std::is_same_v<Kind, qcontrol::PeerEndpoint>) {
                return "peer_endpoint";
            } else if constexpr (std::is_same_v<Kind, qcontrol::Transferred>) {
                return "transferred";
            } else if constexpr (std::is_same_v<Kind, qcontrol::TransferFailed>) {
                return "transfer_failed";
            } else if constexpr (std::is_same_v<Kind, qcontrol::NamesClosed>) {
                return "names_closed";
            } else if constexpr (std::is_same_v<Kind, qcontrol::Ended>) {
                return "ended";
            } else if constexpr (std::is_same_v<Kind, qcontrol::ProcessArmed>) {
                return "process_armed";
            } else if constexpr (std::is_same_v<Kind, qcontrol::ProcessEnded>) {
                return "process_ended";
            } else if constexpr (std::is_same_v<Kind, qcontrol::Watermark>) {
                return "watermark";
            } else if constexpr (std::is_same_v<Kind, qcontrol::Unknown>) {
                return "unknown";
            } else if constexpr (std::is_same_v<Kind, qcontrol::Losses>) {
                return "losses";
            } else if constexpr (std::is_same_v<Kind, qcontrol::Stopped>) {
                return "stopped";
            } else {
                return "unrecognized";
            }
        },
        kind);
}

/**
 * Netstat observation callbacks.
 * The only callback counts the batch. It cannot block or keep state.
 */
struct NetstatObserve {
    void on_netstat(const qcontrol::NetstatEvents& events) const {
        std::map<std::string_view, std::size_t> counts;
        for (const qcontrol::NetstatEvent& event : events) {
            ++counts[kind_name(event.kind)];
        }
        std::string line = "netstat events=" + std::to_string(events.size());
        for (const auto& entry : counts) {
            line.push_back(' ');
            line.append(entry.first);
            line.push_back('=');
            line += std::to_string(entry.second);
        }
        std::fprintf(stderr, "%s\n", line.c_str());
    }
};

}  // namespace

QCONTROL_EXPORT(qcontrol::plugin<NetstatObserve>("netstat_observe").on_netstat(&NetstatObserve::on_netstat));

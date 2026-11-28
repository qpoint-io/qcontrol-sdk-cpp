/**
 * @file qcontrol/netstat.hpp
 * @brief Decoded netstat batches for `on_netstat`.
 *
 * The host hands over a borrowed array of fixed-size records. This view
 * turns each record into one `NetstatEvent` when the plugin reads it.
 * Decoding does not throw: a type number or an enum field this SDK does
 * not know becomes `Unrecognized`, and the callback still sees the rest
 * of the batch. A family number other than IPv4 or IPv6 stays
 * `Family::unspecified` and does not reject the record.
 */
#ifndef QCONTROL_NETSTAT_HPP
#define QCONTROL_NETSTAT_HPP

#include <qcontrol/netstat.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <variant>

namespace qcontrol {

/**
 * One socket life, from creation until it is gone.
 * The host does not give this number to another life, even when the
 * operating system reuses the descriptor or the process id.
 */
struct Instance {
    std::uint64_t value = 0;

    constexpr bool operator==(const Instance&) const = default;
};

/** Address family. Any host number other than IPv4 or IPv6 is unspecified. */
enum class Family { unspecified, ipv4, ipv6 };

/**
 * One address the host reported.
 * `port` is host order. `addr` is 16 bytes in network order, zero-padded
 * when the family uses fewer.
 */
struct Endpoint {
    Family family = Family::unspecified;
    std::uint16_t port = 0;
    std::array<std::uint8_t, 16> addr{};

    /** No family, port 0, and a zero address. */
    static const Endpoint unspecified;

    constexpr bool operator==(const Endpoint&) const = default;
};

inline constexpr Endpoint Endpoint::unspecified{};

/** Which way the bytes moved. Send is the process; recv is the peer. */
enum class Direction { send, recv };

/** TCP or UDP. Any other protocol number makes the record unrecognized. */
enum class Protocol { tcp, udp };

/**
 * Why an instance is gone.
 * `replaced` means the program reused the socket, and the new life is a
 * new instance. Any other reason number makes the record unrecognized.
 */
enum class InstanceEnd { closed, replaced };

/**
 * Why a stretch of a process has no reports.
 * Any cause number other than records lost makes the record unrecognized.
 */
enum class UnknownCause { records_lost };

/**
 * Running totals of one process's reports.
 * `submitted` is how many the process produced. The other fields are how
 * many were dropped, by reason, before qcontrol received them.
 */
struct TransportTotals {
    std::uint64_t submitted = 0;
    std::uint64_t ring_full = 0;
    std::uint64_t too_large = 0;
    std::uint64_t payload_pool_exhausted = 0;
    std::uint64_t invalid = 0;

    constexpr bool operator==(const TransportTotals&) const = default;
};

/** The program created a TCP or UDP socket. */
struct Opened {
    Instance instance;
    Protocol protocol = Protocol::tcp;
    Family family = Family::unspecified;
    /** The socket was already open when observation began. */
    bool preexisting = false;

    constexpr bool operator==(const Opened&) const = default;
};

/** A connection is being made. `peer` is empty when the host has no peer. */
struct Connecting {
    Instance instance;
    std::optional<Endpoint> peer;

    constexpr bool operator==(const Connecting&) const = default;
};

/** The instance is connected. `peer` is empty when the host has no peer. */
struct Connected {
    Instance instance;
    std::optional<Endpoint> peer;

    constexpr bool operator==(const Connected&) const = default;
};

/** The connection attempt failed. `peer` is empty when the host has no peer. */
struct ConnectFailed {
    Instance instance;
    std::optional<Endpoint> peer;

    constexpr bool operator==(const ConnectFailed&) const = default;
};

/**
 * The attempt ended with no connection and no failure the program saw.
 * This does not by itself make the instance a listed row.
 */
struct ConnectAbandoned {
    Instance instance;

    constexpr bool operator==(const ConnectAbandoned&) const = default;
};

/** The socket's own address, once known. */
struct LocalEndpoint {
    Instance instance;
    Endpoint endpoint;

    constexpr bool operator==(const LocalEndpoint&) const = default;
};

/** The other side's address, learned after the connect event. */
struct PeerEndpoint {
    Instance instance;
    Endpoint endpoint;

    constexpr bool operator==(const PeerEndpoint&) const = default;
};

/**
 * Bytes moved.
 * `peer` is set on an unconnected datagram, where each send names its own
 * peer. `late` arrived after its stretch was reported unknown.
 * `name_not_open` completed through a name the program had already closed.
 */
struct Transferred {
    Instance instance;
    Direction direction = Direction::send;
    std::uint64_t bytes = 0;
    std::optional<Endpoint> peer;
    bool late = false;
    bool name_not_open = false;

    constexpr bool operator==(const Transferred&) const = default;
};

/** A send or receive failed. `peer` is the datagram peer when the call named one. */
struct TransferFailed {
    Instance instance;
    Direction direction = Direction::send;
    std::optional<Endpoint> peer;

    constexpr bool operator==(const TransferFailed&) const = default;
};

/** The program closed the socket's last name. */
struct NamesClosed {
    Instance instance;

    constexpr bool operator==(const NamesClosed&) const = default;
};

/** The instance is gone and no event about it follows. */
struct Ended {
    Instance instance;
    InstanceEnd reason = InstanceEnd::closed;

    constexpr bool operator==(const Ended&) const = default;
};

/** Observation of the process began. Its first event. */
struct ProcessArmed {
    constexpr bool operator==(const ProcessArmed&) const = default;
};

/** The process ended. Its last event. Every socket still open ends with it. */
struct ProcessEnded {
    constexpr bool operator==(const ProcessEnded&) const = default;
};

/**
 * No event for this process at or before `at_ns` follows, except late ones.
 * `wall_ns` is the wall-clock time of that instant.
 */
struct Watermark {
    std::uint64_t wall_ns = 0;

    constexpr bool operator==(const Watermark&) const = default;
};

/** Nothing is known about the process between `from_ns` and `to_ns`. */
struct Unknown {
    std::uint64_t from_ns = 0;
    std::uint64_t to_ns = 0;
    UnknownCause cause = UnknownCause::records_lost;

    constexpr bool operator==(const Unknown&) const = default;
};

/** Running totals of the process's reports, submitted and dropped. */
struct Losses {
    TransportTotals transport;

    constexpr bool operator==(const Losses&) const = default;
};

/** Observation of the process stopped. */
struct Stopped {
    constexpr bool operator==(const Stopped&) const = default;
};

/**
 * A record this SDK cannot decode.
 * The type number is one this SDK does not know, or an enum field of a
 * known type holds a value this SDK does not know. `type` is that raw number.
 */
struct Unrecognized {
    std::uint16_t type = 0;

    constexpr bool operator==(const Unrecognized&) const = default;
};

/**
 * What one netstat record says.
 * The alternatives are the rows of the host event table, in that order.
 */
using NetstatEventKind = std::variant<Opened, Connecting, Connected, ConnectFailed, ConnectAbandoned,
                                      LocalEndpoint, PeerEndpoint, Transferred, TransferFailed, NamesClosed, Ended,
                                      ProcessArmed, ProcessEnded, Watermark, Unknown, Losses, Stopped, Unrecognized>;

/**
 * One event about process `pid` at monotonic time `at_ns`.
 * The batch that produced it borrows host memory only for the callback.
 */
struct NetstatEvent {
    std::uint32_t pid = 0;
    std::uint64_t at_ns = 0;
    NetstatEventKind kind;

    constexpr bool operator==(const NetstatEvent&) const = default;
};

namespace detail {

/** True when `flags` has this host bit set. */
constexpr bool netstat_flag(std::uint16_t flags, unsigned bit) noexcept {
    return (static_cast<unsigned>(flags) & bit) != 0;
}

/**
 * Map a host family number.
 * IPv4 and IPv6 pass through. Every other number, including a family this
 * SDK has never heard of, is unspecified. That does not reject the record.
 */
constexpr Family netstat_family(std::uint8_t raw) noexcept {
    if (raw == QCONTROL_NETSTAT_ADDR_IPV4) {
        return Family::ipv4;
    }
    if (raw == QCONTROL_NETSTAT_ADDR_IPV6) {
        return Family::ipv6;
    }
    return Family::unspecified;
}

/** Copy one host endpoint. The address bytes stay in network order. */
inline Endpoint netstat_endpoint(const qcontrol_netstat_endpoint_t& raw) noexcept {
    Endpoint out;
    out.family = netstat_family(raw.family);
    out.port = raw.port;
    for (std::size_t i = 0; i < out.addr.size(); ++i) {
        out.addr[i] = raw.addr[i];
    }
    return out;
}

/**
 * The peer when the host says this record has one.
 * An absent peer is an empty optional, even if the peer bytes are nonzero.
 */
inline std::optional<Endpoint> netstat_peer(bool present, const qcontrol_netstat_endpoint_t& raw) noexcept {
    if (!present) {
        return std::nullopt;
    }
    return netstat_endpoint(raw);
}

/**
 * Send or recv, or empty when the direction number is neither.
 * An empty result makes the transfer record unrecognized.
 */
constexpr std::optional<Direction> netstat_direction(std::uint8_t raw) noexcept {
    if (raw == QCONTROL_NETSTAT_DIR_SEND) {
        return Direction::send;
    }
    if (raw == QCONTROL_NETSTAT_DIR_RECV) {
        return Direction::recv;
    }
    return std::nullopt;
}

/**
 * Decode one host record.
 * Only the union member named by `type` is read. A type or enum field this
 * SDK does not know becomes `Unrecognized` carrying that type number.
 * The function does not allocate and does not throw.
 */
inline NetstatEventKind netstat_kind(const qcontrol_netstat_event_t& raw) noexcept {
    const Instance instance{raw.instance};
    const bool has_peer = netstat_flag(raw.flags, QCONTROL_NETSTAT_EVENT_HAS_PEER);
    const Unrecognized unrecognized{raw.type};
    switch (raw.type) {
    case QCONTROL_NETSTAT_EVENT_OPENED: {
        // An unknown protocol rejects the record. An unknown family does not.
        Protocol protocol = Protocol::tcp;
        if (raw.body.opened.protocol == QCONTROL_NETSTAT_PROTO_TCP) {
            protocol = Protocol::tcp;
        } else if (raw.body.opened.protocol == QCONTROL_NETSTAT_PROTO_UDP) {
            protocol = Protocol::udp;
        } else {
            return unrecognized;
        }
        return Opened{instance, protocol, netstat_family(raw.body.opened.family),
                      netstat_flag(raw.flags, QCONTROL_NETSTAT_EVENT_PREEXISTING)};
    }
    case QCONTROL_NETSTAT_EVENT_CONNECTING:
        return Connecting{instance, netstat_peer(has_peer, raw.body.connect.peer)};
    case QCONTROL_NETSTAT_EVENT_CONNECTED:
        return Connected{instance, netstat_peer(has_peer, raw.body.connect.peer)};
    case QCONTROL_NETSTAT_EVENT_CONNECT_FAILED:
        return ConnectFailed{instance, netstat_peer(has_peer, raw.body.connect.peer)};
    case QCONTROL_NETSTAT_EVENT_CONNECT_ABANDONED:
        return ConnectAbandoned{instance};
    case QCONTROL_NETSTAT_EVENT_LOCAL_ENDPOINT:
        return LocalEndpoint{instance, netstat_endpoint(raw.body.endpoint.endpoint)};
    case QCONTROL_NETSTAT_EVENT_PEER_ENDPOINT:
        return PeerEndpoint{instance, netstat_endpoint(raw.body.endpoint.endpoint)};
    case QCONTROL_NETSTAT_EVENT_TRANSFERRED: {
        const std::optional<Direction> direction = netstat_direction(raw.body.transfer.direction);
        if (!direction.has_value()) {
            return unrecognized;
        }
        return Transferred{instance, *direction, raw.body.transfer.bytes,
                           netstat_peer(has_peer, raw.body.transfer.peer),
                           netstat_flag(raw.flags, QCONTROL_NETSTAT_EVENT_LATE),
                           netstat_flag(raw.flags, QCONTROL_NETSTAT_EVENT_NAME_NOT_OPEN)};
    }
    case QCONTROL_NETSTAT_EVENT_TRANSFER_FAILED: {
        const std::optional<Direction> direction = netstat_direction(raw.body.transfer.direction);
        if (!direction.has_value()) {
            return unrecognized;
        }
        return TransferFailed{instance, *direction, netstat_peer(has_peer, raw.body.transfer.peer)};
    }
    case QCONTROL_NETSTAT_EVENT_NAMES_CLOSED:
        return NamesClosed{instance};
    case QCONTROL_NETSTAT_EVENT_ENDED:
        if (raw.body.ended.reason == QCONTROL_NETSTAT_INSTANCE_CLOSED) {
            return Ended{instance, InstanceEnd::closed};
        }
        if (raw.body.ended.reason == QCONTROL_NETSTAT_INSTANCE_REPLACED) {
            return Ended{instance, InstanceEnd::replaced};
        }
        return unrecognized;
    case QCONTROL_NETSTAT_EVENT_PROCESS_ARMED:
        return ProcessArmed{};
    case QCONTROL_NETSTAT_EVENT_PROCESS_ENDED:
        return ProcessEnded{};
    case QCONTROL_NETSTAT_EVENT_WATERMARK:
        return Watermark{raw.body.watermark.wall_ns};
    case QCONTROL_NETSTAT_EVENT_UNKNOWN:
        if (raw.body.unknown.cause != QCONTROL_NETSTAT_UNKNOWN_RECORDS_LOST) {
            return unrecognized;
        }
        return Unknown{raw.body.unknown.from_ns, raw.body.unknown.to_ns, UnknownCause::records_lost};
    case QCONTROL_NETSTAT_EVENT_LOSSES:
        return Losses{TransportTotals{raw.body.losses.submitted, raw.body.losses.ring_full, raw.body.losses.too_large,
                                      raw.body.losses.payload_pool_exhausted, raw.body.losses.invalid}};
    case QCONTROL_NETSTAT_EVENT_STOPPED:
        return Stopped{};
    default:
        return unrecognized;
    }
}

/** Read the common fields and the type-specific kind of one record. */
inline NetstatEvent netstat_event(const qcontrol_netstat_event_t& raw) noexcept {
    return NetstatEvent{raw.pid, raw.at_ns, netstat_kind(raw)};
}

}  // namespace detail

/**
 * One borrowed batch of netstat records.
 * The host memory stays valid only for the callback. Indexing and
 * iteration decode a record at the moment it is read, so the view stores
 * no copy of the events. A null pointer is an empty batch.
 */
class NetstatEvents {
public:
    /**
     * Random-access cursor over a batch.
     * Dereference decodes the record under the cursor. The cursor itself
     * holds only a pointer into the host array.
     */
    class iterator {
    public:
        using iterator_category = std::random_access_iterator_tag;
        using iterator_concept = std::random_access_iterator_tag;
        using value_type = NetstatEvent;
        using difference_type = std::ptrdiff_t;
        using pointer = void;
        using reference = NetstatEvent;

        iterator() = default;

        reference operator*() const { return detail::netstat_event(*event_); }

        reference operator[](difference_type index) const { return detail::netstat_event(event_[index]); }

        iterator& operator++() {
            ++event_;
            return *this;
        }

        iterator operator++(int) {
            iterator prior = *this;
            ++*this;
            return prior;
        }

        iterator& operator--() {
            --event_;
            return *this;
        }

        iterator operator--(int) {
            iterator prior = *this;
            --*this;
            return prior;
        }

        iterator& operator+=(difference_type index) {
            event_ += index;
            return *this;
        }

        iterator& operator-=(difference_type index) {
            event_ -= index;
            return *this;
        }

        friend iterator operator+(iterator cursor, difference_type index) { return cursor += index; }

        friend iterator operator+(difference_type index, iterator cursor) { return cursor + index; }

        friend iterator operator-(iterator cursor, difference_type index) { return cursor -= index; }

        friend difference_type operator-(iterator left, iterator right) { return left.event_ - right.event_; }

        friend bool operator==(iterator left, iterator right) { return left.event_ == right.event_; }

        friend auto operator<=>(iterator left, iterator right) { return left.event_ <=> right.event_; }

    private:
        friend class NetstatEvents;

        explicit iterator(const qcontrol_netstat_event_t* event) noexcept : event_(event) {}

        const qcontrol_netstat_event_t* event_ = nullptr;
    };

    /**
     * Borrow `count` records at `events`.
     * A null pointer borrows nothing: there is no array to read, so the
     * batch is empty even when `count` is nonzero.
     */
    NetstatEvents(const qcontrol_netstat_event_t* events, std::size_t count) noexcept
        : events_(events), count_(events == nullptr ? 0 : count) {}

    std::size_t size() const noexcept { return count_; }

    bool empty() const noexcept { return count_ == 0; }

    /** Decode the record at `index`. `index` must be less than `size()`. */
    NetstatEvent operator[](std::size_t index) const { return detail::netstat_event(events_[index]); }

    iterator begin() const noexcept { return iterator{events_}; }

    iterator end() const noexcept { return iterator{events_ + count_}; }

private:
    const qcontrol_netstat_event_t* events_;
    std::size_t count_;
};

}  // namespace qcontrol

#endif

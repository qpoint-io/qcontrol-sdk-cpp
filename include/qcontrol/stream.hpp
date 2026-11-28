/**
 * @file qcontrol/stream.hpp
 * @brief Shared context and action for WebSocket and SSE callbacks.
 *
 * Both families borrow one stream context and return `StreamAction`. Pass
 * forwards the record. Block ends the derived stream and carries no errno.
 * `track` stores a user object. A later callback may replace that object.
 */
#ifndef QCONTROL_STREAM_HPP
#define QCONTROL_STREAM_HPP

#include <qcontrol/stream.h>

#include "http.hpp"

#include <new>
#include <utility>

namespace qcontrol {

/** Which derived protocol produced a callback. Any other host value is WebSocket. */
enum class StreamProtocol { websocket, sse };

/**
 * Direction of one stream record.
 * Send is client-to-server. Recv is server-to-client. Unknown means the host
 * did not observe a directional record.
 */
enum class StreamDirection { client_to_server, server_to_client, unknown };

/**
 * Correlation shared by WebSocket and SSE callbacks.
 * `net` is the owning connection. `connection_id` and `exchange_id` name that
 * connection and the HTTP exchange that created the stream.
 */
class StreamContext {
public:
    explicit StreamContext(const qcontrol_stream_ctx_t* ctx) noexcept : ctx_(ctx) {}

    NetContext net() const {
        return NetContext(ctx_ == nullptr ? nullptr : &const_cast<qcontrol_net_ctx_t&>(ctx_->net));
    }

    std::uint64_t connection_id() const { return ctx_ == nullptr ? 0 : ctx_->connection_id; }

    std::uint64_t exchange_id() const { return ctx_ == nullptr ? 0 : ctx_->exchange_id; }

    HttpVersion http_version() const {
        return ctx_ == nullptr ? HttpVersion::unknown : map_version(ctx_->http_version);
    }

    StreamProtocol protocol() const {
        if (ctx_ != nullptr && ctx_->protocol == QCONTROL_STREAM_PROTOCOL_SSE) {
            return StreamProtocol::sse;
        }
        return StreamProtocol::websocket;
    }

private:
    static HttpVersion map_version(qcontrol_http_version_t version) noexcept {
        if (version == QCONTROL_HTTP_VERSION_1_0) {
            return HttpVersion::http10;
        }
        if (version == QCONTROL_HTTP_VERSION_1_1) {
            return HttpVersion::http11;
        }
        if (version == QCONTROL_HTTP_VERSION_2) {
            return HttpVersion::http2;
        }
        return HttpVersion::unknown;
    }

    const qcontrol_stream_ctx_t* ctx_;
};

class StreamAction;

namespace detail {

/**
 * One derived stream the host is tracking.
 * The host holds this address and passes it back. A later `track` replaces it.
 */
struct stream_owner {
    void* user = nullptr;
    void (*destroy_user)(void* user) noexcept = nullptr;
};

/**
 * Calls `observer` with 1, then 2, then 3, as a derived stream is torn down.
 * 1 is the user object. A stream stores no pattern bytes, so 2 frees nothing
 * and still reports the same order as the other families. 3 is the wrapper.
 */
inline thread_local void (*stream_release_observer)(int) noexcept = nullptr;

inline void notify_stream_release(int step) noexcept {
    if (stream_release_observer != nullptr) {
        stream_release_observer(step);
    }
}

template <class T>
void destroy_stream_user(void* user) noexcept {
    delete static_cast<T*>(user);
}

inline void release_stream_owner(void* state) noexcept {
    if (state == nullptr) {
        return;
    }
    auto* owner = static_cast<stream_owner*>(state);
    notify_stream_release(1);
    if (owner->user != nullptr && owner->destroy_user != nullptr) {
        void* user = owner->user;
        auto destroy_user = owner->destroy_user;
        owner->user = nullptr;
        owner->destroy_user = nullptr;
        destroy_user(user);
    }
    notify_stream_release(2);
    notify_stream_release(3);
    delete owner;
}

template <class T>
stream_owner* track_stream(T value) {
    auto* owner = new stream_owner;
    try {
        owner->user = new T(std::move(value));
    } catch (...) {
        delete owner;
        throw;
    }
    owner->destroy_user = &destroy_stream_user<T>;
    return owner;
}

}  // namespace detail

/**
 * Result of a WebSocket or SSE callback.
 * Open and later callbacks share this type. `track` from a later callback
 * replaces the object the host was holding. Block ends the stream.
 */
class StreamAction {
public:
    static StreamAction pass() { return StreamAction{QCONTROL_STREAM_ACTION_PASS, nullptr}; }

    static StreamAction block() { return StreamAction{QCONTROL_STREAM_ACTION_BLOCK, nullptr}; }

    /** Store `value` for this stream. A later `track` replaces the previous object. */
    template <class T>
    static StreamAction track(T value) {
        return StreamAction{QCONTROL_STREAM_ACTION_STATE, detail::track_stream(std::move(value))};
    }

    StreamAction(StreamAction&& other) noexcept
        : type_(other.type_), owner_(other.owner_), published_(other.published_) {
        other.owner_ = nullptr;
        other.published_ = true;
    }

    StreamAction& operator=(StreamAction&& other) noexcept {
        if (this != &other) {
            drop();
            type_ = other.type_;
            owner_ = other.owner_;
            published_ = other.published_;
            other.owner_ = nullptr;
            other.published_ = true;
        }
        return *this;
    }

    StreamAction(const StreamAction&) = delete;
    StreamAction& operator=(const StreamAction&) = delete;

    ~StreamAction() { drop(); }

    /**
     * C result the host reads after the callback.
     * The first call publishes a tracked object: this action no longer frees it.
     */
    qcontrol_stream_action_t native() const {
        published_ = true;
        qcontrol_stream_action_t out{};
        out.type = type_;
        if (type_ == QCONTROL_STREAM_ACTION_STATE) {
            out.state = owner_;
        }
        return out;
    }

private:
    StreamAction(qcontrol_stream_action_type_t type, detail::stream_owner* owner) noexcept
        : type_(type), owner_(owner) {}

    void drop() noexcept {
        if (!published_ && owner_ != nullptr) {
            detail::release_stream_owner(owner_);
        }
        owner_ = nullptr;
        published_ = true;
    }

    qcontrol_stream_action_type_t type_ = QCONTROL_STREAM_ACTION_PASS;
    detail::stream_owner* owner_ = nullptr;
    mutable bool published_ = false;
};

}  // namespace qcontrol

#endif

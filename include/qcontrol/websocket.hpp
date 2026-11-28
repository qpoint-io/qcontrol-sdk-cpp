/**
 * @file qcontrol/websocket.hpp
 * @brief WebSocket open, message, and close events.
 *
 * Each event borrows the host record for one callback. Message mutators write
 * through the host buffer. The C++ event only stores that pointer, so a const
 * event can still edit the message. `text_utf8` is empty for a binary message
 * and for text that is not UTF-8.
 */
#ifndef QCONTROL_WEBSOCKET_HPP
#define QCONTROL_WEBSOCKET_HPP

#include <qcontrol/websocket.h>

#include "stream.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace qcontrol {

/** Borrowed upgrade result. Subprotocol and extensions are empty when absent. */
class WebSocketOpenEvent {
public:
    explicit WebSocketOpenEvent(qcontrol_websocket_open_event_t* event) noexcept : event_(event) {}

    StreamContext ctx() const { return StreamContext(event_ == nullptr ? nullptr : &event_->ctx); }

    std::string_view subprotocol() const {
        return borrowed_text(event_ == nullptr ? nullptr : event_->subprotocol,
                             event_ == nullptr ? 0 : event_->subprotocol_len);
    }

    std::string_view extensions() const {
        return borrowed_text(event_ == nullptr ? nullptr : event_->extensions,
                             event_ == nullptr ? 0 : event_->extensions_len);
    }

private:
    qcontrol_websocket_open_event_t* event_;
};

/**
 * One logical WebSocket message.
 * Send is client-to-server and recv is server-to-client. `assign` replaces
 * the payload only when the host offered a buffer.
 */
class WebSocketMessageEvent {
public:
    explicit WebSocketMessageEvent(qcontrol_websocket_message_event_t* event) noexcept : event_(event) {}

    StreamContext ctx() const { return StreamContext(event_ == nullptr ? nullptr : &event_->ctx); }

    WebSocketMessageKind kind() const {
        if (event_ != nullptr && event_->kind == QCONTROL_WEBSOCKET_MESSAGE_BINARY) {
            return WebSocketMessageKind::binary;
        }
        return WebSocketMessageKind::text;
    }

    std::span<const std::byte> bytes() const {
        if (event_ == nullptr || event_->bytes == nullptr || event_->bytes_len == 0) {
            return {};
        }
        return {reinterpret_cast<const std::byte*>(event_->bytes), event_->bytes_len};
    }

    /**
     * UTF-8 text of a text message.
     * Binary messages and text that is not UTF-8 are an empty optional.
     */
    std::optional<std::string_view> text_utf8() const {
        if (event_ == nullptr || kind() != WebSocketMessageKind::text) {
            return std::nullopt;
        }
        return borrowed_utf8(event_->bytes, event_->bytes_len);
    }

    /** True when the host offered a buffer this callback may replace. */
    bool can_mutate() const { return event_ != nullptr && event_->body != nullptr; }

    /**
     * Buffer the host will let this callback replace.
     * Empty when `can_mutate` is false. Non-const because the buffer writes
     * the host payload.
     */
    std::optional<Buffer> body_mut() {
        if (!can_mutate()) {
            return std::nullopt;
        }
        return Buffer{event_->body};
    }

    /**
     * Replace the logical payload.
     * Returns false when the host did not offer a buffer. The bytes are the
     * caller's for the call; the host copies what it accepts.
     */
    bool assign(std::string_view bytes) {
        auto body = body_mut();
        if (!body.has_value()) {
            return false;
        }
        body->assign(bytes);
        return true;
    }

    bool assign(std::span<const std::byte> bytes) {
        if (bytes.empty()) {
            return assign(std::string_view{});
        }
        return assign(std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    }

private:
    qcontrol_websocket_message_event_t* event_;
};

/** Stream end. This event does not edit the stream. */
class WebSocketCloseEvent {
public:
    explicit WebSocketCloseEvent(qcontrol_websocket_close_event_t* event) noexcept : event_(event) {}

    StreamContext ctx() const { return StreamContext(event_ == nullptr ? nullptr : &event_->ctx); }

    StreamDirection direction() const {
        if (event_ == nullptr) {
            return StreamDirection::unknown;
        }
        if (event_->direction == QCONTROL_STREAM_SERVER_TO_CLIENT) {
            return StreamDirection::server_to_client;
        }
        if (event_->direction == QCONTROL_STREAM_DIRECTION_UNKNOWN) {
            return StreamDirection::unknown;
        }
        return StreamDirection::client_to_server;
    }

    std::uint16_t code() const { return event_ == nullptr ? 0 : event_->code; }

    std::string_view reason() const {
        return borrowed_text(event_ == nullptr ? nullptr : event_->reason,
                             event_ == nullptr ? 0 : event_->reason_len);
    }

    bool clean() const { return event_ != nullptr && event_->clean != 0; }

private:
    qcontrol_websocket_close_event_t* event_;
};

}  // namespace qcontrol

/**
 * Close entry used when the author did not register `on_websocket_close`.
 * The host only frees stream state by calling that slot.
 */
extern "C" inline void qcontrol_cpp_ws_close_release(void* state, qcontrol_websocket_close_event_t*) {
    qcontrol::detail::release_stream_owner(state);
}

#endif

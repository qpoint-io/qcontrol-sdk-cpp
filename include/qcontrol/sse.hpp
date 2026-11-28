/**
 * @file qcontrol/sse.hpp
 * @brief Server-sent-event open, record, and close views.
 *
 * Field bytes are the host length. Setters write through the host handle and
 * return false when the event is not mutable or the host rejects the write.
 * The C++ event only stores that pointer, so a const event can still edit it.
 */
#ifndef QCONTROL_SSE_HPP
#define QCONTROL_SSE_HPP

#include <qcontrol/sse.h>

#include "stream.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace qcontrol {

/** Borrowed start of one `text/event-stream` response. */
class SseOpenEvent {
public:
    explicit SseOpenEvent(qcontrol_sse_open_event_t* event) noexcept : event_(event) {}

    StreamContext ctx() const { return StreamContext(event_ == nullptr ? nullptr : &event_->ctx); }

    std::string_view content_type() const {
        return borrowed_text(event_ == nullptr ? nullptr : event_->content_type,
                             event_ == nullptr ? 0 : event_->content_type_len);
    }

private:
    qcontrol_sse_open_event_t* event_;
};

/**
 * One parsed SSE record.
 * Name, id, and data are empty views when the host omitted them. `retry` is
 * empty when the record has no retry field. Zero is a present retry.
 */
class SseEvent {
public:
    explicit SseEvent(qcontrol_sse_event_record_t* event) noexcept : event_(event) {}

    StreamContext ctx() const { return StreamContext(event_ == nullptr ? nullptr : &event_->ctx); }

    std::string_view event_name() const { return field(&qcontrol_sse_event_ops_t::event_name,
                                                       &qcontrol_sse_event_ops_t::event_name_len,
                                                       event_ == nullptr ? nullptr : event_->event_name,
                                                       event_ == nullptr ? 0 : event_->event_name_len); }

    std::optional<std::string_view> event_name_utf8() const { return borrowed_utf8(event_name()); }

    std::string_view id() const {
        return field(&qcontrol_sse_event_ops_t::id, &qcontrol_sse_event_ops_t::id_len,
                     event_ == nullptr ? nullptr : event_->id, event_ == nullptr ? 0 : event_->id_len);
    }

    std::optional<std::string_view> id_utf8() const { return borrowed_utf8(id()); }

    std::optional<std::uint64_t> retry() const {
        if (event_ == nullptr) {
            return std::nullopt;
        }
        const qcontrol_sse_event_ops_t* ops = mutable_ops();
        if (ops != nullptr && ops->retry_ms != nullptr && event_->event_handle != nullptr) {
            std::uint64_t value = 0;
            if (ops->retry_ms(event_->event_handle->context, &value) == 0) {
                return value;
            }
        }
        if (event_->has_retry_ms != 0) {
            return event_->retry_ms;
        }
        return std::nullopt;
    }

    std::string_view data() const {
        return field(&qcontrol_sse_event_ops_t::data, &qcontrol_sse_event_ops_t::data_len,
                     event_ == nullptr ? nullptr : event_->data, event_ == nullptr ? 0 : event_->data_len);
    }

    std::optional<std::string_view> data_utf8() const { return borrowed_utf8(data()); }

    /** True when the host offered an ops table for this record. */
    bool can_mutate() const { return mutable_ops() != nullptr; }

    /**
     * Replace the event name. False when the host did not offer a setter.
     * Non-const because the write changes the host record.
     */
    bool set_event_name(std::string_view value) { return write_text(&qcontrol_sse_event_ops_t::set_event_name, value); }

    bool set_event_name(std::span<const std::byte> value) { return set_event_name(as_text(value)); }

    /** Clear the event name. False when the host did not offer a setter. */
    bool clear_event_name() { return write_clear(&qcontrol_sse_event_ops_t::clear_event_name); }

    /** Replace the event id. False when the host did not offer a setter. */
    bool set_id(std::string_view value) { return write_text(&qcontrol_sse_event_ops_t::set_id, value); }

    bool set_id(std::span<const std::byte> value) { return set_id(as_text(value)); }

    /** Clear the event id. False when the host did not offer a setter. */
    bool clear_id() { return write_clear(&qcontrol_sse_event_ops_t::clear_id); }

    /** Replace the retry hint. False when the host did not offer a setter. */
    bool set_retry(std::uint64_t value) {
        const qcontrol_sse_event_ops_t* ops = mutable_ops();
        if (ops == nullptr || ops->set_retry_ms == nullptr || event_->event_handle == nullptr) {
            return false;
        }
        return ops->set_retry_ms(event_->event_handle->context, value) == 0;
    }

    /** Clear the retry hint. False when the host did not offer a setter. */
    bool clear_retry() { return write_clear(&qcontrol_sse_event_ops_t::clear_retry_ms); }

    /** Replace the event data. False when the host did not offer a setter. */
    bool set_data(std::string_view value) { return write_text(&qcontrol_sse_event_ops_t::set_data, value); }

    bool set_data(std::span<const std::byte> value) { return set_data(as_text(value)); }

    /** Clear the event data. False when the host did not offer a setter. */
    bool clear_data() { return write_clear(&qcontrol_sse_event_ops_t::clear_data); }

private:
    using TextFn = const char* (*qcontrol_sse_event_ops_t::*)(void*);
    using LenFn = std::size_t (*qcontrol_sse_event_ops_t::*)(void*);
    using SetFn = int (*qcontrol_sse_event_ops_t::*)(void*, const char*, std::size_t);
    using ClearFn = int (*qcontrol_sse_event_ops_t::*)(void*);

    const qcontrol_sse_event_ops_t* mutable_ops() const {
        if (event_ == nullptr || event_->event_handle == nullptr) {
            return nullptr;
        }
        return event_->event_handle->ops;
    }

    /**
     * Host field when the ops table has both readers, otherwise the snapshot.
     * The snapshot is what the host copied onto the event. The ops readers
     * see a value a setter in this callback already replaced.
     */
    std::string_view field(TextFn text, LenFn len, const char* snapshot, std::size_t snapshot_len) const {
        const qcontrol_sse_event_ops_t* ops = mutable_ops();
        if (ops != nullptr && ops->*text != nullptr && ops->*len != nullptr && event_->event_handle != nullptr) {
            return borrowed_text((ops->*text)(event_->event_handle->context),
                                 (ops->*len)(event_->event_handle->context));
        }
        return borrowed_text(snapshot, snapshot_len);
    }

    static std::optional<std::string_view> borrowed_utf8(std::string_view text) { return qcontrol::borrowed_utf8(text.data(), text.size()); }

    /** Call one host setter. False when the ops table or the setter is missing. */
    bool write_text(SetFn set, std::string_view value) {
        const qcontrol_sse_event_ops_t* ops = mutable_ops();
        if (ops == nullptr || ops->*set == nullptr || event_->event_handle == nullptr) {
            return false;
        }
        return (ops->*set)(event_->event_handle->context, value.data(), value.size()) == 0;
    }

    /** Call one host clear. False when the ops table or the clear is missing. */
    bool write_clear(ClearFn clear) {
        const qcontrol_sse_event_ops_t* ops = mutable_ops();
        if (ops == nullptr || ops->*clear == nullptr || event_->event_handle == nullptr) {
            return false;
        }
        return (ops->*clear)(event_->event_handle->context) == 0;
    }

    static std::string_view as_text(std::span<const std::byte> bytes) {
        if (bytes.empty()) {
            return {};
        }
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    qcontrol_sse_event_record_t* event_;
};

/** Stream end. The reason is the owning HTTP response's close reason. */
class SseCloseEvent {
public:
    explicit SseCloseEvent(qcontrol_sse_close_event_t* event) noexcept : event_(event) {}

    StreamContext ctx() const { return StreamContext(event_ == nullptr ? nullptr : &event_->ctx); }

    HttpCloseReason reason() const { return event_ == nullptr ? HttpCloseReason::complete : map_reason(event_->reason); }

private:
    static HttpCloseReason map_reason(qcontrol_http_close_reason_t reason) noexcept {
        if (reason == QCONTROL_HTTP_CLOSE_ABORTED) {
            return HttpCloseReason::aborted;
        }
        if (reason == QCONTROL_HTTP_CLOSE_PARSE_ERROR) {
            return HttpCloseReason::parse_error;
        }
        if (reason == QCONTROL_HTTP_CLOSE_CONNECTION_CLOSED) {
            return HttpCloseReason::connection_closed;
        }
        if (reason == QCONTROL_HTTP_CLOSE_UPGRADED) {
            return HttpCloseReason::upgraded;
        }
        return HttpCloseReason::complete;
    }

    qcontrol_sse_close_event_t* event_;
};

}  // namespace qcontrol

/**
 * Close entry used when the author did not register `on_sse_close`.
 * The host only frees stream state by calling that slot.
 */
extern "C" inline void qcontrol_cpp_sse_close_release(void* state, qcontrol_sse_close_event_t*) {
    qcontrol::detail::release_stream_owner(state);
}

#endif

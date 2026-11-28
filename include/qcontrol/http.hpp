/**
 * @file qcontrol/http.hpp
 * @brief HTTP events, header editors, and per-exchange actions.
 *
 * Events borrow the host record for one callback. A request action may store
 * one user object for that exchange. Later HTTP actions cannot replace it.
 * The SDK does not parse or serialize JSON.
 */
#ifndef QCONTROL_HTTP_HPP
#define QCONTROL_HTTP_HPP

#include <qcontrol/http.h>

#include "buffer.hpp"
#include "bytes.hpp"
#include "net.hpp"

extern "C" void qcontrol_cpp_http_close_release(void* state, qcontrol_http_exchange_close_event_t* event);

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace qcontrol {

class HttpContext;
class HeaderList;
class HeaderEditor;
class RequestHead;
class RequestHeadView;
class ResponseHead;
class ResponseHeadView;

/** Normalized protocol version. Any other host value is `unknown`. */
enum class HttpVersion { unknown, http10, http11, http2 };

/** Which message of the exchange an event describes. */
enum class HttpMessageKind { request, response };

/**
 * When the host should deliver the body.
 * `keep` is the host default. `stream` delivers chunks as they arrive.
 * `buffer` waits for the decoded logical body.
 */
enum class BodyMode { keep, stream, buffer };

/** Why the exchange ended. */
enum class HttpCloseReason { complete, aborted, parse_error, connection_closed, upgraded };

/** Logical WebSocket message kind. Text is the zero value. */
enum class WebSocketMessageKind { text, binary };

/** Completion bits on an exchange-close event. */
class HttpExchangeFlags {
public:
    explicit HttpExchangeFlags(std::uint32_t flags) noexcept : flags_(flags) {}

    bool request_done() const { return (flags_ & QCONTROL_HTTP_EXCHANGE_FLAG_REQUEST_DONE) != 0; }

    bool response_done() const { return (flags_ & QCONTROL_HTTP_EXCHANGE_FLAG_RESPONSE_DONE) != 0; }

private:
    std::uint32_t flags_;
};

/** Decode bits on one body chunk. */
class HttpBodyFlags {
public:
    explicit HttpBodyFlags(std::uint32_t flags) noexcept : flags_(flags) {}

    bool transfer_decoded() const { return (flags_ & QCONTROL_HTTP_BODY_FLAG_TRANSFER_DECODED) != 0; }

    bool content_decoded() const { return (flags_ & QCONTROL_HTTP_BODY_FLAG_CONTENT_DECODED) != 0; }

private:
    std::uint32_t flags_;
};

/** One header name and value, borrowed at the host lengths. */
class HeaderView {
public:
    explicit HeaderView(const qcontrol_http_header_t* header) noexcept : header_(header) {}

    std::string_view name() const {
        return borrowed_text(header_ == nullptr ? nullptr : header_->name, header_ == nullptr ? 0 : header_->name_len);
    }

    std::optional<std::string_view> name_utf8() const {
        if (header_ == nullptr) {
            return std::string_view{};
        }
        return borrowed_utf8(header_->name, header_->name_len);
    }

    std::string_view value() const {
        return borrowed_text(header_ == nullptr ? nullptr : header_->value,
                             header_ == nullptr ? 0 : header_->value_len);
    }

    std::optional<std::string_view> value_utf8() const {
        if (header_ == nullptr) {
            return std::string_view{};
        }
        return borrowed_utf8(header_->value, header_->value_len);
    }

private:
    const qcontrol_http_header_t* header_;
};

/**
 * Forward range of borrowed headers.
 * `get` scans this array. HTTP names match without regard to ASCII case.
 * The scan is the lookup the host's header block provides: there is no
 * separate lookup function in the C header. Iteration yields `HeaderView`
 * by value, so the cursor has nothing for `operator->` to point at.
 */
class HeaderList {
public:
    HeaderList() = default;

    HeaderList(const qcontrol_http_header_t* headers, std::size_t count) noexcept
        : headers_(headers), count_(count) {}

    std::size_t size() const { return headers_ == nullptr ? 0 : count_; }

    bool empty() const { return size() == 0; }

    /**
     * First value whose name matches `name`.
     * The span is the host bytes. A missing name is an empty optional.
     */
    std::optional<std::span<const std::byte>> get(std::string_view name) const {
        const std::size_t count = size();
        for (std::size_t i = 0; i < count; ++i) {
            const HeaderView header{&headers_[i]};
            if (!ascii_ieq(header.name(), name)) {
                continue;
            }
            const std::string_view value = header.value();
            if (value.empty()) {
                return std::span<const std::byte>{};
            }
            return std::span<const std::byte>{reinterpret_cast<const std::byte*>(value.data()), value.size()};
        }
        return std::nullopt;
    }

    class iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using iterator_concept = std::forward_iterator_tag;
        using value_type = HeaderView;
        using difference_type = std::ptrdiff_t;
        using pointer = void;
        using reference = HeaderView;

        HeaderView operator*() const { return HeaderView{cur_}; }

        iterator& operator++() {
            ++cur_;
            return *this;
        }

        iterator operator++(int) {
            iterator prior = *this;
            ++*this;
            return prior;
        }

        bool operator==(const iterator& other) const { return cur_ == other.cur_; }

        bool operator!=(const iterator& other) const { return cur_ != other.cur_; }

    private:
        friend class HeaderList;

        explicit iterator(const qcontrol_http_header_t* cur) noexcept : cur_(cur) {}

        const qcontrol_http_header_t* cur_ = nullptr;
    };

    iterator begin() const { return iterator{headers_}; }

    iterator end() const { return iterator{headers_ == nullptr ? nullptr : headers_ + size()}; }

private:
    /** ASCII case fold for one header-name comparison. Bytes outside A-Z are unchanged. */
    static bool ascii_ieq(std::string_view left, std::string_view right) {
        if (left.size() != right.size()) {
            return false;
        }
        for (std::size_t i = 0; i < left.size(); ++i) {
            unsigned char a = static_cast<unsigned char>(left[i]);
            unsigned char b = static_cast<unsigned char>(right[i]);
            if (a >= 'A' && a <= 'Z') {
                a = static_cast<unsigned char>(a - 'A' + 'a');
            }
            if (b >= 'A' && b <= 'Z') {
                b = static_cast<unsigned char>(b - 'A' + 'a');
            }
            if (a != b) {
                return false;
            }
        }
        return true;
    }

    const qcontrol_http_header_t* headers_ = nullptr;
    std::size_t count_ = 0;
};

/**
 * Mutable header block for the current callback.
 * `add` and `set` return false when the host rejects the write. `remove`
 * returns how many headers the host removed. The methods are non-const
 * because they change the host record. The handle is not usable after
 * the callback returns.
 */
class HeaderEditor {
public:
    explicit HeaderEditor(qcontrol_http_headers_t* headers) noexcept : headers_(headers) {}

    bool add(std::string_view name, std::string_view value) {
        return qcontrol_http_headers_add(headers_, name.data(), name.size(), value.data(), value.size()) == 0;
    }

    bool add(std::span<const std::byte> name, std::span<const std::byte> value) {
        return add(as_text(name), as_text(value));
    }

    bool set(std::string_view name, std::string_view value) {
        return qcontrol_http_headers_set(headers_, name.data(), name.size(), value.data(), value.size()) == 0;
    }

    bool set(std::span<const std::byte> name, std::span<const std::byte> value) {
        return set(as_text(name), as_text(value));
    }

    std::size_t remove(std::string_view name) {
        return qcontrol_http_headers_remove(headers_, name.data(), name.size());
    }

    std::size_t remove(std::span<const std::byte> name) { return remove(as_text(name)); }

private:
    static std::string_view as_text(std::span<const std::byte> bytes) {
        if (bytes.empty()) {
            return {};
        }
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    qcontrol_http_headers_t* headers_;
};

/**
 * Read-only request head.
 * Getters borrow the host bytes. Scheme and authority are empty optionals
 * when the host did not supply them.
 */
class RequestHeadView {
public:
    explicit RequestHeadView(qcontrol_http_request_head_t* head) noexcept : head_(head) {}

    std::string_view raw_target() const {
        return borrowed_text(qcontrol_http_request_raw_target(head_), qcontrol_http_request_raw_target_len(head_));
    }

    std::optional<std::string_view> raw_target_utf8() const {
        return borrowed_utf8(qcontrol_http_request_raw_target(head_), qcontrol_http_request_raw_target_len(head_));
    }

    std::string_view method() const {
        return borrowed_text(qcontrol_http_request_method(head_), qcontrol_http_request_method_len(head_));
    }

    std::optional<std::string_view> method_utf8() const {
        return borrowed_utf8(qcontrol_http_request_method(head_), qcontrol_http_request_method_len(head_));
    }

    std::optional<std::string_view> scheme() const { return optional_text(qcontrol_http_request_scheme(head_),
                                                                          qcontrol_http_request_scheme_len(head_)); }

    std::optional<std::string_view> scheme_utf8() const {
        const char* text = qcontrol_http_request_scheme(head_);
        if (text == nullptr) {
            return std::nullopt;
        }
        return borrowed_utf8(text, qcontrol_http_request_scheme_len(head_));
    }

    std::optional<std::string_view> authority() const {
        return optional_text(qcontrol_http_request_authority(head_), qcontrol_http_request_authority_len(head_));
    }

    std::optional<std::string_view> authority_utf8() const {
        const char* text = qcontrol_http_request_authority(head_);
        if (text == nullptr) {
            return std::nullopt;
        }
        return borrowed_utf8(text, qcontrol_http_request_authority_len(head_));
    }

    std::string_view path() const {
        return borrowed_text(qcontrol_http_request_path(head_), qcontrol_http_request_path_len(head_));
    }

    std::optional<std::string_view> path_utf8() const {
        return borrowed_utf8(qcontrol_http_request_path(head_), qcontrol_http_request_path_len(head_));
    }

    HeaderList headers() const {
        if (head_ == nullptr) {
            return {};
        }
        return HeaderList{qcontrol_http_headers_data(&head_->headers), qcontrol_http_headers_count(&head_->headers)};
    }

protected:
    /** Present text, or an empty optional when the host passed a null pointer. */
    static std::optional<std::string_view> optional_text(const char* text, std::size_t len) {
        if (text == nullptr) {
            return std::nullopt;
        }
        return borrowed_text(text, len);
    }

    qcontrol_http_request_head_t* head_;
};

/**
 * Mutable request head.
 * Setters return false when the host rejects the write. They are non-const
 * because a const head is read-only. The bytes are the caller's for the
 * call; the host copies what it accepts.
 */
class RequestHead : public RequestHeadView {
public:
    using RequestHeadView::RequestHeadView;

    bool set_method(std::string_view value) {
        return qcontrol_http_request_set_method(head_, value.data(), value.size()) == 0;
    }

    bool set_method(std::span<const std::byte> value) { return set_method(as_text(value)); }

    bool set_scheme(std::string_view value) {
        return qcontrol_http_request_set_scheme(head_, value.data(), value.size()) == 0;
    }

    bool set_scheme(std::span<const std::byte> value) { return set_scheme(as_text(value)); }

    bool set_authority(std::string_view value) {
        return qcontrol_http_request_set_authority(head_, value.data(), value.size()) == 0;
    }

    bool set_authority(std::span<const std::byte> value) { return set_authority(as_text(value)); }

    bool set_path(std::string_view value) {
        return qcontrol_http_request_set_path(head_, value.data(), value.size()) == 0;
    }

    bool set_path(std::span<const std::byte> value) { return set_path(as_text(value)); }

    /** Editor for this head, or empty when the host did not offer one. */
    std::optional<HeaderEditor> headers_mut() {
        if (head_ == nullptr) {
            return std::nullopt;
        }
        return HeaderEditor{&head_->headers};
    }

private:
    static std::string_view as_text(std::span<const std::byte> bytes) {
        if (bytes.empty()) {
            return {};
        }
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }
};

/** Read-only response head. */
class ResponseHeadView {
public:
    explicit ResponseHeadView(qcontrol_http_response_head_t* head) noexcept : head_(head) {}

    std::uint16_t status_code() const { return qcontrol_http_response_status_code(head_); }

    std::string_view reason() const {
        return borrowed_text(qcontrol_http_response_reason(head_), qcontrol_http_response_reason_len(head_));
    }

    std::optional<std::string_view> reason_utf8() const {
        return borrowed_utf8(qcontrol_http_response_reason(head_), qcontrol_http_response_reason_len(head_));
    }

    HeaderList headers() const {
        if (head_ == nullptr) {
            return {};
        }
        return HeaderList{qcontrol_http_headers_data(&head_->headers), qcontrol_http_headers_count(&head_->headers)};
    }

protected:
    qcontrol_http_response_head_t* head_;
};

/**
 * Mutable response head.
 * `set_status_code` returns false when the host did not offer a setter.
 * `set_reason` returns false when the host rejects the write. Both are
 * non-const because a const head is read-only.
 */
class ResponseHead : public ResponseHeadView {
public:
    using ResponseHeadView::ResponseHeadView;

    bool set_status_code(std::uint16_t code) {
        if (head_ == nullptr || head_->ops == nullptr || head_->ops->set_status_code == nullptr) {
            return false;
        }
        head_->ops->set_status_code(head_->context, code);
        return true;
    }

    bool set_reason(std::string_view value) {
        return qcontrol_http_response_set_reason(head_, value.data(), value.size()) == 0;
    }

    bool set_reason(std::span<const std::byte> value) { return set_reason(as_text(value)); }

    std::optional<HeaderEditor> headers_mut() {
        if (head_ == nullptr) {
            return std::nullopt;
        }
        return HeaderEditor{&head_->headers};
    }

private:
    static std::string_view as_text(std::span<const std::byte> bytes) {
        if (bytes.empty()) {
            return {};
        }
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }
};

/**
 * Exchange identity shared by every HTTP callback.
 * `stream_id` is set for HTTP/2. Other versions leave it empty, because the
 * host stores 0 there for HTTP/1.
 */
class HttpContext {
public:
    explicit HttpContext(const qcontrol_http_ctx_t* ctx) noexcept : ctx_(ctx) {}

    std::uint64_t exchange_id() const { return ctx_ == nullptr ? 0 : ctx_->exchange_id; }

    std::optional<std::uint32_t> stream_id() const {
        if (ctx_ == nullptr || version() != HttpVersion::http2) {
            return std::nullopt;
        }
        return ctx_->stream_id;
    }

    HttpVersion version() const { return ctx_ == nullptr ? HttpVersion::unknown : map_version(ctx_->version); }

    NetContext net() const { return NetContext(ctx_ == nullptr ? nullptr : &const_cast<qcontrol_net_ctx_t&>(ctx_->net)); }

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

    const qcontrol_http_ctx_t* ctx_;
};

/**
 * Borrowed request start.
 * Head editors are empty when the host did not offer a head. The editors
 * are non-const, so a const event can read the request and cannot change it.
 */
class HttpRequestEvent {
public:
    explicit HttpRequestEvent(qcontrol_http_request_event_t* event) noexcept : event_(event) {}

    HttpContext ctx() const { return HttpContext(event_ == nullptr ? nullptr : &event_->ctx); }

    std::string_view raw_target() const {
        return borrowed_text(event_ == nullptr ? nullptr : event_->raw_target,
                             event_ == nullptr ? 0 : event_->raw_target_len);
    }

    std::optional<std::string_view> raw_target_utf8() const {
        if (event_ == nullptr) {
            return std::string_view{};
        }
        return borrowed_utf8(event_->raw_target, event_->raw_target_len);
    }

    std::string_view method() const {
        return borrowed_text(event_ == nullptr ? nullptr : event_->method, event_ == nullptr ? 0 : event_->method_len);
    }

    std::optional<std::string_view> method_utf8() const {
        if (event_ == nullptr) {
            return std::string_view{};
        }
        return borrowed_utf8(event_->method, event_->method_len);
    }

    std::optional<std::string_view> scheme() const {
        if (event_ == nullptr || event_->scheme == nullptr) {
            return std::nullopt;
        }
        return borrowed_text(event_->scheme, event_->scheme_len);
    }

    std::optional<std::string_view> scheme_utf8() const {
        if (event_ == nullptr || event_->scheme == nullptr) {
            return std::nullopt;
        }
        return borrowed_utf8(event_->scheme, event_->scheme_len);
    }

    std::optional<std::string_view> authority() const {
        if (event_ == nullptr || event_->authority == nullptr) {
            return std::nullopt;
        }
        return borrowed_text(event_->authority, event_->authority_len);
    }

    std::optional<std::string_view> authority_utf8() const {
        if (event_ == nullptr || event_->authority == nullptr) {
            return std::nullopt;
        }
        return borrowed_utf8(event_->authority, event_->authority_len);
    }

    std::string_view path() const {
        return borrowed_text(event_ == nullptr ? nullptr : event_->path, event_ == nullptr ? 0 : event_->path_len);
    }

    std::optional<std::string_view> path_utf8() const {
        if (event_ == nullptr) {
            return std::string_view{};
        }
        return borrowed_utf8(event_->path, event_->path_len);
    }

    std::size_t header_count() const { return event_ == nullptr ? 0 : event_->header_count; }

    HeaderList headers() const {
        if (event_ == nullptr) {
            return {};
        }
        return HeaderList{event_->headers, event_->header_count};
    }

    /**
     * Headers from before plugin edits.
     * Empty when the host did not keep that copy.
     */
    HeaderList original_headers() const {
        if (event_ == nullptr || event_->head == nullptr || event_->head->ops == nullptr ||
            event_->head->ops->original_headers == nullptr) {
            return {};
        }
        std::size_t count = 0;
        const qcontrol_http_header_t* data = event_->head->ops->original_headers(event_->head->context, &count);
        if (data == nullptr || count == 0) {
            return {};
        }
        return HeaderList{data, count};
    }

    std::optional<std::span<const std::byte>> header(std::string_view name) const { return headers().get(name); }

    std::optional<RequestHeadView> head() const {
        if (event_ == nullptr || event_->head == nullptr) {
            return std::nullopt;
        }
        return RequestHeadView{event_->head};
    }

    /**
     * Mutable head, or empty when the host did not offer one.
     * Non-const because the returned head can change the host record.
     */
    std::optional<RequestHead> head_mut() {
        if (event_ == nullptr || event_->head == nullptr) {
            return std::nullopt;
        }
        return RequestHead{event_->head};
    }

    /** Mutable header block for this request, or empty when the host offered no head. */
    std::optional<HeaderEditor> headers_mut() {
        auto head = head_mut();
        if (!head.has_value()) {
            return std::nullopt;
        }
        return head->headers_mut();
    }

private:
    qcontrol_http_request_event_t* event_;
};

/**
 * Borrowed response start.
 * Editors are non-const, so a const event can read the response and cannot change it.
 */
class HttpResponseEvent {
public:
    explicit HttpResponseEvent(qcontrol_http_response_event_t* event) noexcept : event_(event) {}

    HttpContext ctx() const { return HttpContext(event_ == nullptr ? nullptr : &event_->ctx); }

    std::uint16_t status_code() const { return event_ == nullptr ? 0 : event_->status_code; }

    std::string_view reason() const {
        return borrowed_text(event_ == nullptr ? nullptr : event_->reason, event_ == nullptr ? 0 : event_->reason_len);
    }

    std::optional<std::string_view> reason_utf8() const {
        if (event_ == nullptr) {
            return std::string_view{};
        }
        return borrowed_utf8(event_->reason, event_->reason_len);
    }

    std::size_t header_count() const { return event_ == nullptr ? 0 : event_->header_count; }

    HeaderList headers() const {
        if (event_ == nullptr) {
            return {};
        }
        return HeaderList{event_->headers, event_->header_count};
    }

    std::optional<std::span<const std::byte>> header(std::string_view name) const { return headers().get(name); }

    std::optional<ResponseHeadView> head() const {
        if (event_ == nullptr || event_->head == nullptr) {
            return std::nullopt;
        }
        return ResponseHeadView{event_->head};
    }

    /** Mutable head, or empty when the host did not offer one. */
    std::optional<ResponseHead> head_mut() {
        if (event_ == nullptr || event_->head == nullptr) {
            return std::nullopt;
        }
        return ResponseHead{event_->head};
    }

    /** Mutable header block for this response, or empty when the host offered no head. */
    std::optional<HeaderEditor> headers_mut() {
        auto head = head_mut();
        if (!head.has_value()) {
            return std::nullopt;
        }
        return head->headers_mut();
    }

private:
    qcontrol_http_response_event_t* event_;
};

/**
 * One decoded body chunk.
 * `bytes` is the host length. `body` and `body_mut` are empty when this chunk
 * is not mutable. `body_mut` is non-const because the buffer writes the host.
 * There is no JSON conversion.
 */
class HttpBodyEvent {
public:
    explicit HttpBodyEvent(qcontrol_http_body_event_t* event) noexcept : event_(event) {}

    HttpContext ctx() const { return HttpContext(event_ == nullptr ? nullptr : &event_->ctx); }

    HttpMessageKind kind() const {
        if (event_ != nullptr && event_->kind == QCONTROL_HTTP_MESSAGE_RESPONSE) {
            return HttpMessageKind::response;
        }
        return HttpMessageKind::request;
    }

    std::span<const std::byte> bytes() const {
        if (event_ == nullptr || event_->bytes == nullptr || event_->bytes_len == 0) {
            return {};
        }
        return {reinterpret_cast<const std::byte*>(event_->bytes), event_->bytes_len};
    }

    std::optional<std::string_view> text_utf8() const {
        if (event_ == nullptr) {
            return std::string_view{};
        }
        return borrowed_utf8(event_->bytes, event_->bytes_len);
    }

    std::optional<BufferView> body() const {
        if (event_ == nullptr || event_->body == nullptr) {
            return std::nullopt;
        }
        return BufferView{event_->body};
    }

    std::optional<Buffer> body_mut() {
        if (event_ == nullptr || event_->body == nullptr) {
            return std::nullopt;
        }
        return Buffer{event_->body};
    }

    std::uint64_t offset() const { return event_ == nullptr ? 0 : event_->offset; }

    HttpBodyFlags flags() const { return HttpBodyFlags{event_ == nullptr ? 0 : event_->flags}; }

    bool end_of_stream() const { return event_ != nullptr && event_->end_of_stream != 0; }

private:
    qcontrol_http_body_event_t* event_;
};

/**
 * Trailer block.
 * `headers_mut` is empty when the host did not offer edits, and it is
 * non-const because the editor writes the host record.
 */
class HttpTrailersEvent {
public:
    explicit HttpTrailersEvent(qcontrol_http_trailers_event_t* event) noexcept : event_(event) {}

    HttpContext ctx() const { return HttpContext(event_ == nullptr ? nullptr : &event_->ctx); }

    HttpMessageKind kind() const {
        if (event_ != nullptr && event_->kind == QCONTROL_HTTP_MESSAGE_RESPONSE) {
            return HttpMessageKind::response;
        }
        return HttpMessageKind::request;
    }

    std::size_t header_count() const { return event_ == nullptr ? 0 : event_->header_count; }

    HeaderList headers() const {
        if (event_ == nullptr) {
            return {};
        }
        return HeaderList{event_->headers, event_->header_count};
    }

    std::optional<HeaderEditor> headers_mut() {
        if (event_ == nullptr || event_->header_block == nullptr) {
            return std::nullopt;
        }
        return HeaderEditor{event_->header_block};
    }

private:
    qcontrol_http_trailers_event_t* event_;
};

/** Message completion. This event does not edit the exchange. */
class HttpMessageDoneEvent {
public:
    explicit HttpMessageDoneEvent(qcontrol_http_message_done_event_t* event) noexcept : event_(event) {}

    HttpContext ctx() const { return HttpContext(event_ == nullptr ? nullptr : &event_->ctx); }

    HttpMessageKind kind() const {
        if (event_ != nullptr && event_->kind == QCONTROL_HTTP_MESSAGE_RESPONSE) {
            return HttpMessageKind::response;
        }
        return HttpMessageKind::request;
    }

    std::uint64_t body_bytes() const { return event_ == nullptr ? 0 : event_->body_bytes; }

private:
    qcontrol_http_message_done_event_t* event_;
};

/** Exchange end. This event does not edit the exchange. */
class HttpExchangeCloseEvent {
public:
    explicit HttpExchangeCloseEvent(qcontrol_http_exchange_close_event_t* event) noexcept : event_(event) {}

    HttpContext ctx() const { return HttpContext(event_ == nullptr ? nullptr : &event_->ctx); }

    HttpCloseReason reason() const { return event_ == nullptr ? HttpCloseReason::complete : map_reason(event_->reason); }

    HttpExchangeFlags flags() const { return HttpExchangeFlags{event_ == nullptr ? 0 : event_->flags}; }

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

    qcontrol_http_exchange_close_event_t* event_;
};

namespace detail {

/**
 * One HTTP exchange the host is tracking.
 * The host holds this address and passes it back. The user object lives here
 * until exchange close.
 */
struct http_owner {
    void* user = nullptr;
    void (*destroy_user)(void* user) noexcept = nullptr;
};

/**
 * Calls `observer` with 1, then 2, then 3, as an HTTP exchange is torn down.
 * 1 is the user object. HTTP stores no pattern bytes, so 2 frees nothing and
 * still reports the same order as the other families. 3 is the wrapper.
 */
inline thread_local void (*http_release_observer)(int) noexcept = nullptr;

inline void notify_http_release(int step) noexcept {
    if (http_release_observer != nullptr) {
        http_release_observer(step);
    }
}

template <class T>
void destroy_http_user(void* user) noexcept {
    delete static_cast<T*>(user);
}

inline void release_http_owner(void* state) noexcept {
    if (state == nullptr) {
        return;
    }
    auto* owner = static_cast<http_owner*>(state);
    notify_http_release(1);
    if (owner->user != nullptr && owner->destroy_user != nullptr) {
        void* user = owner->user;
        auto destroy_user = owner->destroy_user;
        owner->user = nullptr;
        owner->destroy_user = nullptr;
        destroy_user(user);
    }
    notify_http_release(2);
    notify_http_release(3);
    delete owner;
}

template <class T>
http_owner* track_http(T value) {
    auto* owner = new http_owner;
    try {
        owner->user = new T(std::move(value));
    } catch (...) {
        delete owner;
        throw;
    }
    owner->destroy_user = &destroy_http_user<T>;
    return owner;
}

inline qcontrol_http_body_mode_t body_mode_native(BodyMode mode) noexcept {
    if (mode == BodyMode::stream) {
        return QCONTROL_HTTP_BODY_MODE_STREAM;
    }
    if (mode == BodyMode::buffer) {
        return QCONTROL_HTTP_BODY_MODE_BUFFER;
    }
    return QCONTROL_HTTP_BODY_MODE_DEFAULT;
}

}  // namespace detail

/**
 * Result of `on_http_request`.
 * This is the only HTTP action that can store a user object. `with_body_mode`
 * on block stays block. The mode otherwise applies to the request body.
 */
class HttpRequestAction {
public:
    static HttpRequestAction pass() {
        return HttpRequestAction{QCONTROL_HTTP_ACTION_PASS, nullptr, QCONTROL_HTTP_BODY_MODE_DEFAULT};
    }

    static HttpRequestAction block() {
        return HttpRequestAction{QCONTROL_HTTP_ACTION_BLOCK, nullptr, QCONTROL_HTTP_BODY_MODE_DEFAULT};
    }

    /** Store `value` for later callbacks on this exchange. */
    template <class T>
    static HttpRequestAction track(T value) {
        return HttpRequestAction{QCONTROL_HTTP_ACTION_STATE, detail::track_http(std::move(value)),
                                 QCONTROL_HTTP_BODY_MODE_DEFAULT};
    }

    /**
     * Request a body mode and return the action.
     * Block is unchanged. The argument is an rvalue because a tracked action
     * owns its wrapper and cannot be copied.
     */
    HttpRequestAction with_body_mode(BodyMode mode) && {
        if (type_ == QCONTROL_HTTP_ACTION_BLOCK) {
            published_ = true;
            return HttpRequestAction::block();
        }
        HttpRequestAction out{type_, owner_, detail::body_mode_native(mode)};
        owner_ = nullptr;
        published_ = true;
        return out;
    }

    HttpRequestAction(HttpRequestAction&& other) noexcept
        : type_(other.type_), owner_(other.owner_), mode_(other.mode_), published_(other.published_) {
        other.owner_ = nullptr;
        other.published_ = true;
    }

    HttpRequestAction& operator=(HttpRequestAction&& other) noexcept {
        if (this != &other) {
            drop();
            type_ = other.type_;
            owner_ = other.owner_;
            mode_ = other.mode_;
            published_ = other.published_;
            other.owner_ = nullptr;
            other.published_ = true;
        }
        return *this;
    }

    HttpRequestAction(const HttpRequestAction&) = delete;
    HttpRequestAction& operator=(const HttpRequestAction&) = delete;

    ~HttpRequestAction() { drop(); }

    /**
     * C result the host reads after the request callback.
     * The first call publishes a tracked object: this action no longer frees it.
     */
    qcontrol_http_action_t native() const {
        published_ = true;
        qcontrol_http_action_t out{};
        out.type = type_;
        out.body_mode = mode_;
        if (type_ == QCONTROL_HTTP_ACTION_STATE) {
            out.state = owner_;
        }
        return out;
    }

private:
    HttpRequestAction(qcontrol_http_action_type_t type, detail::http_owner* owner,
                      qcontrol_http_body_mode_t mode) noexcept
        : type_(type), owner_(owner), mode_(mode) {}

    void drop() noexcept {
        if (!published_ && owner_ != nullptr) {
            detail::release_http_owner(owner_);
        }
        owner_ = nullptr;
        published_ = true;
    }

    qcontrol_http_action_type_t type_ = QCONTROL_HTTP_ACTION_PASS;
    detail::http_owner* owner_ = nullptr;
    qcontrol_http_body_mode_t mode_ = QCONTROL_HTTP_BODY_MODE_DEFAULT;
    mutable bool published_ = false;
};

/**
 * Result of an HTTP callback after the request.
 * It cannot store a user object. `with_body_mode` on block stays block.
 * On a response head, the mode applies to the response body.
 */
class HttpAction {
public:
    static HttpAction pass() { return HttpAction{QCONTROL_HTTP_ACTION_PASS, QCONTROL_HTTP_BODY_MODE_DEFAULT}; }

    static HttpAction block() { return HttpAction{QCONTROL_HTTP_ACTION_BLOCK, QCONTROL_HTTP_BODY_MODE_DEFAULT}; }

    /** Request a body mode. Block ignores the request and stays block. */
    HttpAction with_body_mode(BodyMode mode) const {
        if (type_ == QCONTROL_HTTP_ACTION_BLOCK) {
            return *this;
        }
        return HttpAction{type_, detail::body_mode_native(mode)};
    }

    qcontrol_http_action_t native() const {
        qcontrol_http_action_t out{};
        out.type = type_;
        out.body_mode = mode_;
        return out;
    }

private:
    explicit HttpAction(qcontrol_http_action_type_t type, qcontrol_http_body_mode_t mode) noexcept
        : type_(type), mode_(mode) {}

    qcontrol_http_action_type_t type_;
    qcontrol_http_body_mode_t mode_;
};

}  // namespace qcontrol

/**
 * Close entry used when the author did not register `on_http_exchange_close`.
 * The host only frees exchange state by calling that slot.
 */
extern "C" inline void qcontrol_cpp_http_close_release(void* state, qcontrol_http_exchange_close_event_t*) {
    qcontrol::detail::release_http_owner(state);
}

#endif

/**
 * @file qcontrol/net.hpp
 * @brief Network events, actions, and per-connection sessions for the C++ plugin SDK.
 *
 * Events borrow the host record for one callback. Actions are values the
 * callback returns; the trampoline copies them into the C result. A session
 * stores the user object and the owned address and transform bytes until
 * the connection closes.
 */
#ifndef QCONTROL_NET_HPP
#define QCONTROL_NET_HPP

#include <qcontrol/net.h>

#include "buffer.hpp"
#include "bytes.hpp"
#include "file.hpp"
#include "process.hpp"

extern "C" qcontrol_net_action_t qcontrol_cpp_net_send_transform(void* state, qcontrol_net_ctx_t* ctx,
                                                                qcontrol_buffer_t* buf);
extern "C" qcontrol_net_action_t qcontrol_cpp_net_recv_transform(void* state, qcontrol_net_ctx_t* ctx,
                                                                qcontrol_buffer_t* buf);
extern "C" void qcontrol_cpp_net_close_release(void* state, qcontrol_net_close_event_t* event);

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace qcontrol {

class NetContext;
class NetRwConfig;
class NetSession;
class ConnectResult;
class AcceptResult;

/** Which way the tracked connection was opened. */
enum class NetDirection { outbound, inbound };

/**
 * How the host should treat one tracked connection.
 * `keep` leaves the host default. `tunnel` prefers raw bytes. `intercept`
 * prefers an active decode when the host can do one.
 */
enum class InspectionMode { keep, tunnel, intercept };

/** Borrowed view of one outbound connect. Addresses use the host length. */
class ConnectEvent {
public:
    explicit ConnectEvent(qcontrol_net_connect_event_t* event) noexcept : event_(event) {}

    int fd() const { return event_ == nullptr ? -1 : event_->fd; }

    std::string_view dst_addr() const { return text(event_ == nullptr ? nullptr : event_->dst_addr,
                                                     event_ == nullptr ? 0 : event_->dst_addr_len); }

    std::uint16_t dst_port() const { return event_ == nullptr ? 0 : event_->dst_port; }

    std::string_view src_addr() const { return text(event_ == nullptr ? nullptr : event_->src_addr,
                                                     event_ == nullptr ? 0 : event_->src_addr_len); }

    std::uint16_t src_port() const { return event_ == nullptr ? 0 : event_->src_port; }

    /** 0 on success, `-errno` on failure. */
    int result() const { return event_ == nullptr ? -1 : event_->result; }

    /** True only when the host reported 0. */
    bool succeeded() const { return event_ != nullptr && event_->result == 0; }

    /** Process the host attributed to this connect. A missing record reads as empty. */
    ProcessIdentity process() const {
        return ProcessIdentity(event_ == nullptr ? nullptr : &event_->process);
    }

private:
    static std::string_view text(const char* data, std::size_t len) { return borrowed_text(data, len); }

    qcontrol_net_connect_event_t* event_;
};

/** Borrowed view of one accepted connection. Addresses use the host length. */
class AcceptEvent {
public:
    explicit AcceptEvent(qcontrol_net_accept_event_t* event) noexcept : event_(event) {}

    int fd() const { return event_ == nullptr ? -1 : event_->fd; }

    int listen_fd() const { return event_ == nullptr ? -1 : event_->listen_fd; }

    std::string_view src_addr() const { return borrowed_text(event_ == nullptr ? nullptr : event_->src_addr,
                                                             event_ == nullptr ? 0 : event_->src_addr_len); }

    std::uint16_t src_port() const { return event_ == nullptr ? 0 : event_->src_port; }

    std::string_view dst_addr() const { return borrowed_text(event_ == nullptr ? nullptr : event_->dst_addr,
                                                             event_ == nullptr ? 0 : event_->dst_addr_len); }

    std::uint16_t dst_port() const { return event_ == nullptr ? 0 : event_->dst_port; }

    /** The accepted fd on success, or `-errno` on failure. */
    int result() const { return event_ == nullptr ? -1 : event_->result; }

    /** True when the host reported a non-negative result. fd 0 is success. */
    bool succeeded() const { return event_ != nullptr && event_->result >= 0; }

private:
    qcontrol_net_accept_event_t* event_;
};

/** TLS identity learned for a connection the host is already tracking. */
class TlsEvent {
public:
    explicit TlsEvent(qcontrol_net_tls_event_t* event) noexcept : event_(event) {}

    int fd() const { return event_ == nullptr ? -1 : event_->fd; }

    std::string_view version() const {
        return borrowed_text(event_ == nullptr ? nullptr : event_->version,
                             event_ == nullptr ? 0 : event_->version_len);
    }

    /** Cipher suite. Empty when the host did not supply one. */
    std::string_view cipher() const {
        return borrowed_text(event_ == nullptr ? nullptr : event_->cipher,
                             event_ == nullptr ? 0 : event_->cipher_len);
    }

private:
    qcontrol_net_tls_event_t* event_;
};

/** Domain name learned for a tracked connection. */
class DomainEvent {
public:
    explicit DomainEvent(qcontrol_net_domain_event_t* event) noexcept : event_(event) {}

    int fd() const { return event_ == nullptr ? -1 : event_->fd; }

    std::string_view domain() const {
        return borrowed_text(event_ == nullptr ? nullptr : event_->domain,
                             event_ == nullptr ? 0 : event_->domain_len);
    }

private:
    qcontrol_net_domain_event_t* event_;
};

/** Application protocol learned for a tracked connection. */
class ProtocolEvent {
public:
    explicit ProtocolEvent(qcontrol_net_protocol_event_t* event) noexcept : event_(event) {}

    int fd() const { return event_ == nullptr ? -1 : event_->fd; }

    std::string_view protocol() const {
        return borrowed_text(event_ == nullptr ? nullptr : event_->protocol,
                             event_ == nullptr ? 0 : event_->protocol_len);
    }

private:
    qcontrol_net_protocol_event_t* event_;
};

/** Bytes about to be sent. The view is `count` bytes, not a decoded string. */
class SendEvent {
public:
    explicit SendEvent(qcontrol_net_send_event_t* event) noexcept : event_(event) {}

    int fd() const { return event_ == nullptr ? -1 : event_->fd; }

    std::size_t count() const { return event_ == nullptr ? 0 : event_->count; }

    std::span<const std::byte> data() const {
        if (event_ == nullptr || event_->buf == nullptr || event_->count == 0) {
            return {};
        }
        return {static_cast<const std::byte*>(event_->buf), event_->count};
    }

private:
    qcontrol_net_send_event_t* event_;
};

/**
 * Bytes received on a tracked connection.
 * `data` is empty when the receive failed. On success it is the bytes the
 * host says were received, clamped to `count`.
 */
class RecvEvent {
public:
    explicit RecvEvent(qcontrol_net_recv_event_t* event) noexcept : event_(event) {}

    int fd() const { return event_ == nullptr ? -1 : event_->fd; }

    std::size_t count() const { return event_ == nullptr ? 0 : event_->count; }

    /** Byte count on success, or `-errno` on failure. */
    ssize_t result() const { return event_ == nullptr ? -1 : event_->result; }

    std::span<const std::byte> data() const {
        if (event_ == nullptr || event_->buf == nullptr || event_->result <= 0) {
            return {};
        }
        std::size_t count = static_cast<std::size_t>(event_->result);
        if (count > event_->count) {
            count = event_->count;
        }
        return {static_cast<const std::byte*>(event_->buf), count};
    }

private:
    qcontrol_net_recv_event_t* event_;
};

/** Connection close. Success is a zero result. */
class CloseEvent {
public:
    explicit CloseEvent(qcontrol_net_close_event_t* event) noexcept : event_(event) {}

    int fd() const { return event_ == nullptr ? -1 : event_->fd; }

    int result() const { return event_ == nullptr ? -1 : event_->result; }

    bool succeeded() const { return event_ != nullptr && event_->result == 0; }

private:
    qcontrol_net_close_event_t* event_;
};

/**
 * Borrowed identity passed into a send or receive transform.
 * Unknown strings are empty. `direction` is outbound unless the host said inbound.
 */
class NetContext {
public:
    explicit NetContext(qcontrol_net_ctx_t* ctx) noexcept : ctx_(ctx) {}

    int fd() const { return ctx_ == nullptr ? -1 : ctx_->fd; }

    NetDirection direction() const {
        if (ctx_ != nullptr && ctx_->direction == QCONTROL_NET_INBOUND) {
            return NetDirection::inbound;
        }
        return NetDirection::outbound;
    }

    std::string_view src_addr() const {
        return borrowed_text(ctx_ == nullptr ? nullptr : ctx_->src_addr, ctx_ == nullptr ? 0 : ctx_->src_addr_len);
    }

    std::uint16_t src_port() const { return ctx_ == nullptr ? 0 : ctx_->src_port; }

    std::string_view dst_addr() const {
        return borrowed_text(ctx_ == nullptr ? nullptr : ctx_->dst_addr, ctx_ == nullptr ? 0 : ctx_->dst_addr_len);
    }

    std::uint16_t dst_port() const { return ctx_ == nullptr ? 0 : ctx_->dst_port; }

    /** True when the host has marked this connection as TLS. */
    bool tls() const { return ctx_ != nullptr && ctx_->is_tls != 0; }

    std::string_view tls_version() const {
        return borrowed_text(ctx_ == nullptr ? nullptr : ctx_->tls_version,
                             ctx_ == nullptr ? 0 : ctx_->tls_version_len);
    }

    std::string_view tls_cipher() const {
        return borrowed_text(ctx_ == nullptr ? nullptr : ctx_->tls_cipher,
                             ctx_ == nullptr ? 0 : ctx_->tls_cipher_len);
    }

    std::string_view domain() const {
        return borrowed_text(ctx_ == nullptr ? nullptr : ctx_->domain, ctx_ == nullptr ? 0 : ctx_->domain_len);
    }

    std::string_view protocol() const {
        return borrowed_text(ctx_ == nullptr ? nullptr : ctx_->protocol, ctx_ == nullptr ? 0 : ctx_->protocol_len);
    }

    ProcessIdentity process() const { return ProcessIdentity(ctx_ == nullptr ? nullptr : &ctx_->process); }

private:
    qcontrol_net_ctx_t* ctx_;
};

/** Result of a send or receive callback. It cannot attach state. */
class NetAction {
public:
    static NetAction pass() { return NetAction{QCONTROL_NET_ACTION_PASS, 0}; }

    /** Block with the host's default denial, EACCES. */
    static NetAction block() { return NetAction{QCONTROL_NET_ACTION_BLOCK, EACCES}; }

    static NetAction block_errno(int err) { return NetAction{QCONTROL_NET_ACTION_BLOCK_ERRNO, err}; }

    qcontrol_net_action_t native() const {
        qcontrol_net_action_t out{};
        out.type = type_;
        if (type_ == QCONTROL_NET_ACTION_BLOCK || type_ == QCONTROL_NET_ACTION_BLOCK_ERRNO) {
            out.errno_val = errno_;
        }
        return out;
    }

private:
    explicit NetAction(qcontrol_net_action_type_t type, int err) noexcept : type_(type), errno_(err) {}

    qcontrol_net_action_type_t type_;
    int errno_;
};

/**
 * Result of a TLS, domain, or protocol callback.
 * Block drops a connection the host is already tracking. It cannot attach state.
 */
class NetPhaseAction {
public:
    static NetPhaseAction pass() { return NetPhaseAction{QCONTROL_NET_PHASE_ACTION_PASS, 0}; }

    /** Drop the tracked connection with the host's default denial, EACCES. */
    static NetPhaseAction block() { return NetPhaseAction{QCONTROL_NET_PHASE_ACTION_BLOCK, EACCES}; }

    static NetPhaseAction block_errno(int err) {
        return NetPhaseAction{QCONTROL_NET_PHASE_ACTION_BLOCK_ERRNO, err};
    }

    qcontrol_net_phase_action_t native() const {
        qcontrol_net_phase_action_t out{};
        out.type = type_;
        if (type_ == QCONTROL_NET_PHASE_ACTION_BLOCK || type_ == QCONTROL_NET_PHASE_ACTION_BLOCK_ERRNO) {
            out.errno_val = errno_;
        }
        return out;
    }

private:
    explicit NetPhaseAction(qcontrol_net_phase_action_type_t type, int err) noexcept
        : type_(type), errno_(err) {}

    qcontrol_net_phase_action_type_t type_;
    int errno_;
};

namespace detail {

template <class T>
struct instance_slot;

template <class T>
instance_slot<T>& plugin_instance();

/**
 * One tracked connection.
 * The host holds this address and passes it back on later net callbacks and
 * transforms. The user object, address, and pattern bytes live here until close.
 */
struct net_owner;

/**
 * Calls `observer` with 1, 2, then 3 as a net session is torn down.
 * 1 is the user object, 2 is the stored address and patterns, 3 is the wrapper.
 */
inline thread_local void (*net_release_observer)(int) noexcept = nullptr;

inline void release_net_owner(void* state) noexcept;

struct net_bytes {
    std::unique_ptr<char[]> data;
    std::size_t len = 0;
};

struct net_transform {
    virtual ~net_transform() = default;
    virtual qcontrol_net_action_t call(void* user, qcontrol_net_ctx_t* ctx, qcontrol_buffer_t* buf) = 0;
};

/**
 * One send or receive pipeline.
 * The host walks prefix, then replacements, then `config.transform`, then suffix.
 */
struct net_rw {
    net_bytes prefix;
    net_bytes suffix;
    std::vector<net_bytes> owned;
    std::vector<qcontrol_net_pattern_t> patterns;
    std::unique_ptr<net_transform> transform;
    qcontrol_net_rw_config_t config{};
};

struct net_owner {
    void* user = nullptr;
    void (*destroy_user)(void* user) noexcept = nullptr;
    std::string addr;
    bool has_addr = false;
    std::uint16_t set_port = 0;
    qcontrol_net_inspection_mode_t inspection = QCONTROL_NET_INSPECTION_DEFAULT;
    std::unique_ptr<net_rw> send_rw;
    std::unique_ptr<net_rw> recv_rw;
    qcontrol_net_action_type_t kind = QCONTROL_NET_ACTION_STATE;
};

inline net_bytes copy_net_bytes(std::string_view text) {
    net_bytes out;
    if (text.empty()) {
        return out;
    }
    out.len = text.size();
    out.data = std::make_unique<char[]>(text.size());
    std::memcpy(out.data.get(), text.data(), text.size());
    return out;
}

inline void notify_net_release(int step) noexcept {
    if (net_release_observer != nullptr) {
        net_release_observer(step);
    }
}

template <class T>
void destroy_net_user(void* user) noexcept {
    delete static_cast<T*>(user);
}

inline void release_net_owner(void* state) noexcept {
    if (state == nullptr) {
        return;
    }
    auto* owner = static_cast<net_owner*>(state);

    // The user destructor can still read the address and pattern bytes.
    notify_net_release(1);
    if (owner->user != nullptr) {
        void* user = owner->user;
        auto destroy_user = owner->destroy_user;
        owner->user = nullptr;
        owner->destroy_user = nullptr;
        if (destroy_user != nullptr) {
            destroy_user(user);
        }
    }

    notify_net_release(2);
    owner->addr.clear();
    owner->has_addr = false;
    owner->send_rw.reset();
    owner->recv_rw.reset();

    notify_net_release(3);
    delete owner;
}

/**
 * True for the two net-transform signatures.
 * The parameter comma stays inside a type alias so `is_same` can name the
 * signature. A two-argument member omits user state.
 */
template <class Method>
constexpr bool net_transform_matches() {
    constexpr std::size_t arity = member_arity<Method>::value;
    if constexpr (arity == 2) {
        using Class = typename method_class<Method>::type;
        using Sig = NetAction (Class::*)(const NetContext&, ::qcontrol::Buffer&);
        using SigConst = NetAction (Class::*)(const NetContext&, ::qcontrol::Buffer&) const;
        return std::is_same_v<Method, Sig> || std::is_same_v<Method, SigConst>;
    } else if constexpr (arity == 3) {
        using Class = typename method_class<Method>::type;
        using State = std::remove_reference_t<typename method_state<Method>::type>;
        using Sig = NetAction (Class::*)(State&, const NetContext&, ::qcontrol::Buffer&);
        using SigConst = NetAction (Class::*)(State&, const NetContext&, ::qcontrol::Buffer&) const;
        return std::is_same_v<Method, Sig> || std::is_same_v<Method, SigConst>;
    } else {
        return false;
    }
}

template <class Method>
inline constexpr bool is_net_transform = net_transform_matches<Method>();

template <class Plugin, class Method>
struct net_transform_impl : net_transform {
    Method method;

    explicit net_transform_impl(Method method) : method(method) {}

    /**
     * Call the author's transform member.
     * A stateful member with no stored user object is skipped. The state
     * argument is omitted when the member does not take one.
     */
    qcontrol_net_action_t call(void* user, qcontrol_net_ctx_t* ctx, qcontrol_buffer_t* buf) override {
        NetContext view(ctx);
        Buffer buffer(buf);
        Plugin& self = plugin_instance<Plugin>().get();
        if constexpr (member_arity<Method>::value == 2) {
            return (self.*method)(view, buffer).native();
        } else {
            if (user == nullptr) {
                return NetAction::pass().native();
            }
            using State = std::remove_reference_t<typename method_state<Method>::type>;
            return (self.*method)(*static_cast<State*>(user), view, buffer).native();
        }
    }
};

/**
 * Run the member transform for one direction.
 * `sending` selects the send pipeline. A throw is pass.
 */
inline qcontrol_net_action_t run_net_transform(void* state, qcontrol_net_ctx_t* ctx, qcontrol_buffer_t* buf,
                                               bool sending) {
    qcontrol_net_action_t pass{};
    pass.type = QCONTROL_NET_ACTION_PASS;
    if (state == nullptr) {
        return pass;
    }
    auto* owner = static_cast<net_owner*>(state);
    net_rw* rw = sending ? owner->send_rw.get() : owner->recv_rw.get();
    if (rw == nullptr || rw->transform == nullptr) {
        return pass;
    }
    try {
        return rw->transform->call(owner->user, ctx, buf);
    } catch (...) {
        return pass;
    }
}

/** C inspection value for one `InspectionMode`. `keep` is the host default. */
inline qcontrol_net_inspection_mode_t inspection_native(InspectionMode mode) noexcept {
    if (mode == InspectionMode::tunnel) {
        return QCONTROL_NET_INSPECTION_TUNNEL;
    }
    if (mode == InspectionMode::intercept) {
        return QCONTROL_NET_INSPECTION_INTERCEPT;
    }
    return QCONTROL_NET_INSPECTION_DEFAULT;
}

/**
 * Fill the C action the host reads from connect or accept.
 * State and session both hand the host the wrapper. Pass and block store nothing.
 */
inline void publish_net_action(qcontrol_net_action_t& out, qcontrol_net_action_type_t type, int err,
                               net_owner* owner) {
    out = {};
    out.type = type;
    if (type == QCONTROL_NET_ACTION_BLOCK || type == QCONTROL_NET_ACTION_BLOCK_ERRNO) {
        out.errno_val = err;
    } else if (type == QCONTROL_NET_ACTION_STATE) {
        out.state = owner;
    } else if (type == QCONTROL_NET_ACTION_SESSION && owner != nullptr) {
        out.session.state = owner;
        out.session.set_addr = owner->has_addr ? owner->addr.c_str() : nullptr;
        out.session.set_port = owner->set_port;
        out.session.inspection_mode = owner->inspection;
        out.session.send_config = owner->send_rw == nullptr ? nullptr : &owner->send_rw->config;
        out.session.recv_config = owner->recv_rw == nullptr ? nullptr : &owner->recv_rw->config;
    }
}

template <class T>
net_owner* track_net(T value) {
    auto* owner = new net_owner;
    try {
        owner->user = new T(std::move(value));
    } catch (...) {
        delete owner;
        throw;
    }
    owner->destroy_user = &destroy_net_user<T>;
    owner->kind = QCONTROL_NET_ACTION_STATE;
    return owner;
}

}  // namespace detail

/**
 * Declarative send or receive pipeline for one connection.
 * The host applies prefix, then replacements, then the member transform,
 * then suffix. The bytes are owned here until a session copies them.
 */
class NetRwConfig {
public:
    NetRwConfig() = default;
    NetRwConfig(NetRwConfig&&) noexcept = default;
    NetRwConfig& operator=(NetRwConfig&&) noexcept = default;
    NetRwConfig(const NetRwConfig&) = delete;
    NetRwConfig& operator=(const NetRwConfig&) = delete;

    /**
     * Bytes prepended before replacements.
     * A named config stays in place. A temporary comes back as an rvalue so
     * the chain can move into a session.
     */
    NetRwConfig& prefix(std::string_view bytes) & {
        prefix_ = std::string(bytes);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    NetRwConfig&& prefix(std::string_view bytes) && {
        return detail::fluent_temporary(static_cast<NetRwConfig&>(*this).prefix(bytes));
    }

    /** Byte form of `prefix`. The span is copied into the config. */
    NetRwConfig& prefix(std::span<const std::byte> bytes) & { return prefix(view_bytes(bytes)); }

    /** Same edit on a temporary, so the chain can move into a session. */
    NetRwConfig&& prefix(std::span<const std::byte> bytes) && {
        return detail::fluent_temporary(static_cast<NetRwConfig&>(*this).prefix(bytes));
    }

    /** Bytes appended after the member transform. */
    NetRwConfig& suffix(std::string_view bytes) & {
        suffix_ = std::string(bytes);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    NetRwConfig&& suffix(std::string_view bytes) && {
        return detail::fluent_temporary(static_cast<NetRwConfig&>(*this).suffix(bytes));
    }

    /** Byte form of `suffix`. The span is copied into the config. */
    NetRwConfig& suffix(std::span<const std::byte> bytes) & { return suffix(view_bytes(bytes)); }

    /** Same edit on a temporary, so the chain can move into a session. */
    NetRwConfig&& suffix(std::span<const std::byte> bytes) && {
        return detail::fluent_temporary(static_cast<NetRwConfig&>(*this).suffix(bytes));
    }

    /** Append one replacement. The needle and replacement are copied. */
    NetRwConfig& replace(std::string_view needle, std::string_view replacement) & {
        patterns_.emplace_back(needle, replacement);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    NetRwConfig&& replace(std::string_view needle, std::string_view replacement) && {
        return detail::fluent_temporary(static_cast<NetRwConfig&>(*this).replace(needle, replacement));
    }

    /** Byte form of `replace`. Both spans are copied. */
    NetRwConfig& replace(std::span<const std::byte> needle, std::span<const std::byte> replacement) & {
        patterns_.emplace_back(needle, replacement);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    NetRwConfig&& replace(std::span<const std::byte> needle, std::span<const std::byte> replacement) && {
        return detail::fluent_temporary(static_cast<NetRwConfig&>(*this).replace(needle, replacement));
    }

    /** Append a list of replacements. */
    NetRwConfig& patterns(std::span<const Pattern> patterns) & {
        patterns_.insert(patterns_.end(), patterns.begin(), patterns.end());
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    NetRwConfig&& patterns(std::span<const Pattern> patterns) && {
        return detail::fluent_temporary(static_cast<NetRwConfig&>(*this).patterns(patterns));
    }

    /**
     * Member called between replacements and the suffix.
     * The member returns `NetAction` and receives `NetContext` and `Buffer`.
     * It takes the user state only when the session has one.
     */
    template <class Method>
    NetRwConfig& transform(Method method) & {
        static_assert(detail::is_net_transform<Method>,
                      "a net transform is NetAction(const NetContext&, Buffer&) or "
                      "NetAction(State&, const NetContext&, Buffer&)");
        using Plugin = typename detail::method_class<Method>::type;
        transform_ = std::make_unique<detail::net_transform_impl<Plugin, Method>>(method);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a session. */
    template <class Method>
    NetRwConfig&& transform(Method method) && {
        return detail::fluent_temporary(static_cast<NetRwConfig&>(*this).transform(method));
    }

private:
    friend class NetSession;

    static std::string_view view_bytes(std::span<const std::byte> bytes) {
        if (bytes.empty()) {
            return {};
        }
        return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    }

    bool engaged() const {
        return !prefix_.empty() || !suffix_.empty() || !patterns_.empty() || transform_ != nullptr;
    }

    std::string prefix_;
    std::string suffix_;
    std::vector<Pattern> patterns_;
    std::unique_ptr<detail::net_transform> transform_;
};

/**
 * Changes applied to one connection, plus the user object for later callbacks.
 * `build` starts an empty session. A named session's methods return an
 * lvalue and leave that object in place. A temporary's methods return an
 * rvalue so the chain can move into a connect or accept result. The address
 * is copied and kept until close.
 */
class NetSession {
public:
    NetSession(NetSession&& other) noexcept : owner_(other.owner_) { other.owner_ = nullptr; }

    NetSession& operator=(NetSession&& other) noexcept {
        if (this != &other) {
            reset();
            owner_ = other.owner_;
            other.owner_ = nullptr;
        }
        return *this;
    }

    NetSession(const NetSession&) = delete;
    NetSession& operator=(const NetSession&) = delete;

    ~NetSession() { reset(); }

    /**
     * Start a session that changes nothing and stores nothing.
     * The wrapper exists so address and stream config can be attached later.
     */
    static NetSession build() {
        NetSession session;
        session.owner_ = new detail::net_owner;
        session.owner_->kind = QCONTROL_NET_ACTION_SESSION;
        return session;
    }

    /**
     * Move `value` into the session as the user object.
     * A later call replaces the previous object. Later callbacks receive it.
     */
    template <class T>
    NetSession& state(T value) & {
        T* created = new T(std::move(value));
        if (owner_->user != nullptr && owner_->destroy_user != nullptr) {
            owner_->destroy_user(owner_->user);
        }
        owner_->user = created;
        owner_->destroy_user = &detail::destroy_net_user<T>;
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a connect result. */
    template <class T>
    NetSession&& state(T value) && {
        return detail::fluent_temporary(static_cast<NetSession&>(*this).state(std::move(value)));
    }

    /**
     * Replace the destination address.
     * An interior NUL is rejected because the host reads the address as a C string.
     * The session keeps a NUL-terminated copy until close.
     */
    NetSession& set_addr(std::string_view addr) & {
        if (addr.find('\0') != std::string_view::npos) {
            throw std::invalid_argument("net address contains an interior NUL");
        }
        owner_->addr.assign(addr);
        owner_->has_addr = true;
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a connect result. */
    NetSession&& set_addr(std::string_view addr) && {
        return detail::fluent_temporary(static_cast<NetSession&>(*this).set_addr(addr));
    }

    /**
     * Replace the destination port.
     * The host treats 0 as "leave the port alone", so an unset port stays 0.
     */
    NetSession& set_port(std::uint16_t port) & {
        owner_->set_port = port;
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a connect result. */
    NetSession&& set_port(std::uint16_t port) && {
        return detail::fluent_temporary(static_cast<NetSession&>(*this).set_port(port));
    }

    /** Choose tunnel, intercept, or the host default for this connection. */
    NetSession& inspection(InspectionMode mode) & {
        owner_->inspection = detail::inspection_native(mode);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a connect result. */
    NetSession&& inspection(InspectionMode mode) && {
        return detail::fluent_temporary(static_cast<NetSession&>(*this).inspection(mode));
    }

    /**
     * Move `config` into the send pipeline.
     * The argument is an rvalue because the config owns its pattern bytes.
     */
    NetSession& send(NetRwConfig&& config) & {
        adopt(owner_->send_rw, std::move(config), true);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a connect result. */
    NetSession&& send(NetRwConfig&& config) && {
        return detail::fluent_temporary(static_cast<NetSession&>(*this).send(std::move(config)));
    }

    /** Move `config` into the receive pipeline. */
    NetSession& recv(NetRwConfig&& config) & {
        adopt(owner_->recv_rw, std::move(config), false);
        return *this;
    }

    /** Same edit on a temporary, so the chain can move into a connect result. */
    NetSession&& recv(NetRwConfig&& config) && {
        return detail::fluent_temporary(static_cast<NetSession&>(*this).recv(std::move(config)));
    }

private:
    friend class ConnectResult;
    friend class AcceptResult;

    NetSession() = default;

    void reset() noexcept {
        if (owner_ != nullptr) {
            detail::release_net_owner(owner_);
            owner_ = nullptr;
        }
    }

    /**
     * Hand the wrapper to a connect or accept result.
     * The session destructor must not free it after this.
     */
    detail::net_owner* release() noexcept {
        detail::net_owner* owner = owner_;
        owner_ = nullptr;
        return owner;
    }

    /**
     * Copy one pipeline into the session.
     * `sending` selects the C transform entry the host will call. An empty
     * config clears that direction.
     */
    static void adopt(std::unique_ptr<detail::net_rw>& dest, NetRwConfig config, bool sending) {
        if (!config.engaged()) {
            dest.reset();
            return;
        }
        auto rw = std::make_unique<detail::net_rw>();
        rw->prefix = detail::copy_net_bytes(config.prefix_);
        rw->suffix = detail::copy_net_bytes(config.suffix_);
        rw->patterns.reserve(config.patterns_.size());
        rw->owned.reserve(config.patterns_.size() * 2);
        for (const Pattern& pattern : config.patterns_) {
            detail::net_bytes needle = detail::copy_net_bytes(pattern.needle());
            detail::net_bytes replacement = detail::copy_net_bytes(pattern.replacement());
            qcontrol_net_pattern_t c_pattern{};
            c_pattern.needle = needle.data.get();
            c_pattern.needle_len = needle.len;
            c_pattern.replacement = replacement.data.get();
            c_pattern.replacement_len = replacement.len;
            rw->owned.push_back(std::move(needle));
            rw->owned.push_back(std::move(replacement));
            rw->patterns.push_back(c_pattern);
        }
        rw->transform = std::move(config.transform_);
        rw->config.prefix = rw->prefix.data.get();
        rw->config.prefix_len = rw->prefix.len;
        rw->config.suffix = rw->suffix.data.get();
        rw->config.suffix_len = rw->suffix.len;
        rw->config.prefix_fn = nullptr;
        rw->config.suffix_fn = nullptr;
        rw->config.replace = rw->patterns.empty() ? nullptr : rw->patterns.data();
        rw->config.replace_count = rw->patterns.size();
        rw->config.transform = rw->transform == nullptr ? nullptr
                               : sending                ? qcontrol_cpp_net_send_transform
                                                        : qcontrol_cpp_net_recv_transform;
        dest = std::move(rw);
    }

    detail::net_owner* owner_ = nullptr;
};

/**
 * Result of `on_net_connect`.
 * Pass and block decide the connect and store nothing. `track` stores a user
 * object with no rewrites. `session` stores a full `NetSession`.
 */
class ConnectResult {
public:
    static ConnectResult pass() { return ConnectResult{QCONTROL_NET_ACTION_PASS, 0, nullptr}; }

    /** Block with the host's default denial, EACCES. */
    static ConnectResult block() { return ConnectResult{QCONTROL_NET_ACTION_BLOCK, EACCES, nullptr}; }

    static ConnectResult block_errno(int err) {
        return ConnectResult{QCONTROL_NET_ACTION_BLOCK_ERRNO, err, nullptr};
    }

    /**
     * Store `value` and select the C state action.
     * Later net callbacks on this connection receive that object.
     */
    template <class T>
    static ConnectResult track(T value) {
        return ConnectResult{QCONTROL_NET_ACTION_STATE, 0, detail::track_net(std::move(value))};
    }

    /**
     * Select the C session action and take ownership of `session`.
     * The argument is an rvalue because a session owns its wrapper.
     */
    static ConnectResult session(NetSession&& session) {
        return ConnectResult{QCONTROL_NET_ACTION_SESSION, 0, session.release()};
    }

    ConnectResult(ConnectResult&& other) noexcept
        : type_(other.type_), errno_(other.errno_), owner_(other.owner_), published_(other.published_) {
        other.owner_ = nullptr;
        other.published_ = true;
    }

    ConnectResult& operator=(ConnectResult&& other) noexcept {
        if (this != &other) {
            drop();
            type_ = other.type_;
            errno_ = other.errno_;
            owner_ = other.owner_;
            published_ = other.published_;
            other.owner_ = nullptr;
            other.published_ = true;
        }
        return *this;
    }

    ConnectResult(const ConnectResult&) = delete;
    ConnectResult& operator=(const ConnectResult&) = delete;

    ~ConnectResult() { drop(); }

    /**
     * C result the host reads after `on_net_connect` returns.
     * The first call publishes the session: this object no longer frees it,
     * because the host now owns the pointer until close.
     */
    qcontrol_net_action_t native() const {
        published_ = true;
        qcontrol_net_action_t out{};
        detail::publish_net_action(out, type_, errno_, owner_);
        return out;
    }

private:
    ConnectResult(qcontrol_net_action_type_t type, int err, detail::net_owner* owner) noexcept
        : type_(type), errno_(err), owner_(owner) {}

    void drop() noexcept {
        if (!published_ && owner_ != nullptr) {
            detail::release_net_owner(owner_);
        }
        owner_ = nullptr;
        published_ = true;
    }

    qcontrol_net_action_type_t type_ = QCONTROL_NET_ACTION_PASS;
    int errno_ = 0;
    detail::net_owner* owner_ = nullptr;
    mutable bool published_ = false;
};

/**
 * Result of `on_net_accept`.
 * Same choices as `ConnectResult`. Connect and accept share one net state type.
 */
class AcceptResult {
public:
    static AcceptResult pass() { return AcceptResult{QCONTROL_NET_ACTION_PASS, 0, nullptr}; }

    /** Block with the host's default denial, EACCES. */
    static AcceptResult block() { return AcceptResult{QCONTROL_NET_ACTION_BLOCK, EACCES, nullptr}; }

    static AcceptResult block_errno(int err) {
        return AcceptResult{QCONTROL_NET_ACTION_BLOCK_ERRNO, err, nullptr};
    }

    /** Store `value` and select the C state action. Later callbacks receive that object. */
    template <class T>
    static AcceptResult track(T value) {
        return AcceptResult{QCONTROL_NET_ACTION_STATE, 0, detail::track_net(std::move(value))};
    }

    /** Select the C session action and take ownership of `session`. */
    static AcceptResult session(NetSession&& session) {
        return AcceptResult{QCONTROL_NET_ACTION_SESSION, 0, session.release()};
    }

    AcceptResult(AcceptResult&& other) noexcept
        : type_(other.type_), errno_(other.errno_), owner_(other.owner_), published_(other.published_) {
        other.owner_ = nullptr;
        other.published_ = true;
    }

    AcceptResult& operator=(AcceptResult&& other) noexcept {
        if (this != &other) {
            drop();
            type_ = other.type_;
            errno_ = other.errno_;
            owner_ = other.owner_;
            published_ = other.published_;
            other.owner_ = nullptr;
            other.published_ = true;
        }
        return *this;
    }

    AcceptResult(const AcceptResult&) = delete;
    AcceptResult& operator=(const AcceptResult&) = delete;

    ~AcceptResult() { drop(); }

    /**
     * C result the host reads after `on_net_accept` returns.
     * The first call publishes the session, same as `ConnectResult`.
     */
    qcontrol_net_action_t native() const {
        published_ = true;
        qcontrol_net_action_t out{};
        detail::publish_net_action(out, type_, errno_, owner_);
        return out;
    }

private:
    AcceptResult(qcontrol_net_action_type_t type, int err, detail::net_owner* owner) noexcept
        : type_(type), errno_(err), owner_(owner) {}

    void drop() noexcept {
        if (!published_ && owner_ != nullptr) {
            detail::release_net_owner(owner_);
        }
        owner_ = nullptr;
        published_ = true;
    }

    qcontrol_net_action_type_t type_ = QCONTROL_NET_ACTION_PASS;
    int errno_ = 0;
    detail::net_owner* owner_ = nullptr;
    mutable bool published_ = false;
};

}  // namespace qcontrol

/** Host entry for a send transform. The session wrapper is the state pointer. */
extern "C" inline qcontrol_net_action_t qcontrol_cpp_net_send_transform(void* state, qcontrol_net_ctx_t* ctx,
                                                                       qcontrol_buffer_t* buf) {
    return qcontrol::detail::run_net_transform(state, ctx, buf, true);
}

/** Host entry for a receive transform. Same wrapper rule as send. */
extern "C" inline qcontrol_net_action_t qcontrol_cpp_net_recv_transform(void* state, qcontrol_net_ctx_t* ctx,
                                                                       qcontrol_buffer_t* buf) {
    return qcontrol::detail::run_net_transform(state, ctx, buf, false);
}

/**
 * Close entry used when the author did not register `on_net_close`.
 * The host only frees session memory by calling the close slot, so a connect
 * or accept that can return state still needs a function there.
 */
extern "C" inline void qcontrol_cpp_net_close_release(void* state, qcontrol_net_close_event_t*) {
    qcontrol::detail::release_net_owner(state);
}

#endif
